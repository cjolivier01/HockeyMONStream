"""The stop, clip and output cases of the lifecycle lists on a stand-in program: no GPU and no recording.

AmdListCases.py is what says, on real hardware, what a Program launch does when it is stopped, terminated,
clipped and told what to write: for the AMD launcher, and for the one application in its own role. This holds
the cases themselves: to a program that plays and answers as each of the two does (AmdListStandIn.py), which
every case has to accept in both roles, and to the same program doing one thing wrong, which the case named
beside each fault has to refuse, for the reason named.

The stand-in's run is a fraction of a second where a device's is seconds, so the launch whose commands follow
one another's answers is read in step (AmdPauseCommandCases.py, play): the stand-in stands behind each line
until its case has read it. Only a stand-in's launch is: the context this test makes says so, a program's does
not, and rows below hold what each is sent.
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
# The stand-in's recording, and its clocks: twenty-five seconds of pairs, a pair every 2 ms, three tenths of
# a second to finish a run's archives behind its last pair, and a playback record every 50 ms as a desktop's
# child in the application's role.
RECORDING = {"rate": [RATE.numerator, RATE.denominator], "phase_ns": 2020838, "pairs": 1500, "pace": 0.002,
             "drain": 0.3, "interval": 0.05}
START = "3"
# How late the operator of one row is with a launch's first command: more than twice what the stand-in's run of
# six tenths of a second of video lasts with the end of its archives (thirty-six pairs at RECORDING's pace and
# its three tenths of a second).
LATE = 1.0
# The stitched canvas of the stand-in's game, as its saved calibration's provenance names it.
CANVAS = (10000, 3000)


def cases():
    spec = importlib.util.spec_from_file_location("list_cases", Path(__file__).with_name("AmdListCases.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def program(directory, name, application, fault=None, finalizer=False, **more):
    """A launcher for the stand-in in one role, with one fault or none: the program, or the finalizer."""
    told = dict(RECORDING, application=application, fault=fault, **more)
    path = directory / name
    path.write_text("#!/bin/sh\nLIST_STAND_IN={} exec {} -B {}{} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdListStandIn.py"))), " --finalize" if finalizer else ""))
    path.chmod(0o755)
    return str(path)


def told_of(path):
    """The stand-in's archive is a text: what a whole one says of itself."""
    try:
        told = json.loads(Path(path).read_text())
    except ValueError:
        told = None
    assert isinstance(told, dict) and told.get("whole"), ("the archive is not whole", str(path))
    return told


def clip(path, frames, audio=True, published=False):
    told = told_of(path)
    assert told["frames"] == frames, ("the archive's pictures", str(path), told["frames"], frames)
    assert told["audio"] == audio, ("the archive's sound", str(path), told["audio"], audio)
    return dict(codec_name=told["codec"], width=told["width"], height=told["height"], pix_fmt=told["pix_fmt"],
                duration=repr(told["duration"]), avg_frame_rate="%d/%d" % (RATE.numerator, RATE.denominator))


def same(copy, original, frames):
    one, other = told_of(copy), told_of(original)
    assert one["pictures"][:frames] == other["pictures"][:frames], ("a copy shows another picture", str(copy))


def levels(path):
    told = told_of(path)
    return told["levels"][0], told["spread"]


def main():
    module = cases()
    harness = module.lifecycle()
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    # The cases' waits, short.
    pace = module.Pace(quiet=0.3, end_wait=2.0, patience=30)
    with tempfile.TemporaryDirectory(prefix="list-case-") as scratch:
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
        for name in ("hm_project.pto", "mapping_0000_x.tif", "seam_file.png", "stitching_generation_id",
                     "rink_mask_0.png", "s.png"):
            (state / name).write_text(name + "\n")
        (state / "stitching_canvas_provenance").write_text("canvas-width=%d\ncanvas-height=%d\n" % CANVAS)
        (scratch / "games" / "twin" / "a.mp4").write_bytes(b"")
        os.environ["HM_GAME_DIR"] = str(scratch / "games")
        os.environ.pop("HSTREAM_AMD_TEST_MODEL_CACHE", None)
        os.environ.pop("HSTREAM_AMD_TEST_LOGS", None)
        programs = scratch / "programs"
        programs.mkdir()
        count = [0]

        def play(case, application, fault=None, finalizer_fault=None, in_step=True, **more):
            count[0] += 1
            role = "one" if application else "launcher"
            tag = "%s-%s-%d" % (role, fault or finalizer_fault or "plays", count[0])
            canvas = tuple(more.get("canvas") or CANVAS)
            reads = module.Reads(clip=clip, same=same, levels=levels, canvas=lambda: canvas,
                                 pictures=lambda path: told_of(path)["frames"])
            context = module.Context(
                program(programs, tag, application, fault, **more), application, "twin", START,
                scratch / ("run-%d" % count[0]), rate=RATE, pace=pace, reads=reads,
                finalizer=program(programs, tag + "-finalizer", application, finalizer_fault, finalizer=True),
                # The launches a case allows it for are read in step; `in_step` False is a program's context.
                in_step=in_step)
            module.play_case(context, case)

        def accepted(case, application, what, fault=None, **more):
            try:
                play(case, application, fault, **more)
            except AssertionError as refused:
                expect(False, f"{what}: {case} is accepted: {str(refused)[:800]}")

        def refused(fault, case, application, *named, **more):
            role = "the one application" if application else "the launcher"
            wrong = fault or more.get("finalizer_fault") or sorted(more)
            try:
                # A refused run is printed whole by its case: not here, where it is expected.
                with contextlib.redirect_stderr(io.StringIO()):
                    play(case, application, fault, **more)
            except AssertionError as error:
                said = str(error)
                expect(all(word in said for word in named),
                       f"{wrong} in {role}'s role: {case} refuses it for {named}: {said[:500]}")
            else:
                expect(False, f"{wrong} in {role}'s role: {case} refuses it")

        # A program that plays and answers as each of the two does is accepted by every case.
        every = module.CASES + module.OUTPUT_CASES
        for case in every:
            accepted(case, False, "the launcher's role")
            accepted(case, True, "the one application's role")
        expect(len(module.CASES) == 13 and len(module.OUTPUT_CASES) == 9, "thirteen cases and nine")
        # An application that reads its input before its first pair, as one does where the graph does not
        # wait for its first picture: a stop that is in the input at the launch still ends it in order,
        # behind the pairs that were under way.
        accepted("clip_queued_quit", True, "an application that reads its input before its first pair",
                 plays_first=0)

        stopped = "the run stopped answering at step"
        terminated = "the status of a terminated run"
        signalled = "what a terminated run says of the signal"
        files = "the archives' files after a termination"
        claim = "the game's claim after a termination"
        destination = "what stands at the destination"
        records = "the playback records"
        miopen = "MIOpen could not keep its kernels"
        to_the_end = "the pairs to the recording's end"
        queued = "the words of a run whose stop was in its input at the launch"
        reason = "the clip's reason"
        size = "the stitched archive's size"
        for fault, case, application, named in (
                # What every launch that ends in order is held to.
                ("status", "limit_one", False, ("the status", "3")),
                ("error_line", "quit_one", True, ("an error",)),
                ("miopen_error", "sigint", True, (miopen,)),
                ("gap", "desktop_quit", False, ("the pairs do not count from nought",)),
                ("plays_nothing", "limit_one", False, ("no pair",)),
                ("no_complete", "limit_one", True, ("the last record",)),
                ("complete_wrong", "quit_one", False, ("the last record",)),
                # The application's word of a run that ended in order stands before its last record, once;
                # the launcher has none.
                ("word_last", "limit_one", True, ("the application's word and its last record",)),
                ("no_word", "quit_one", True, ("the application's word and its last record",)),
                ("launcher_word", "sigint", False, ("the launcher said the application's word",)),
                ("first_late", "limit_one", False, ("the first pair",)),
                ("pair_time_off", "desktop_quit", True, ("a pair is not one period after the one before it",)),
                ("one_more", "limit_one", True, ("the bounded run's pairs",)),
                ("claim_left", "quit_one", False, ("claimed",)),
                ("leaves_a_process", "desktop_quit", True, ("a process is left",)),
                ("telemetry_line", "sigint", False, ("recorded telemetry",)),
                ("stranger", "limit_one", True, ("changed in the game", "left-behind.txt")),
                ("artifact", "quit_one", False, ("an artifact of the calibration changed", "hm_project.pto")),
                # The playback records: one a pair is the launcher's, and none the application's.
                ("records_missing", "desktop_quit", False, (records,)),
                ("records_printed", "sigint", True, (records,)),
                ("record_field", "desktop_quit", False, ("a playback record's fields",)),
                ("record_instance", "sigint", False, ("a playback record", "instances")),
                # What a run writes, and what it leaves beside it and in its working output: the lock's
                # file is the application's.
                ("no_archive", "limit_one", False, ("no archive under its name",)),
                ("no_archive", "quit_one", True, ("no archive under its name",)),
                ("fewer_pictures", "limit_one", False, ("the archive's pictures",)),
                ("no_sound", "quit_one", True, ("the archive's sound",)),
                ("size_unsaid", "desktop_quit", False, ("an archive announced without its size",)),
                ("no_lock", "limit_one", True, (destination,)),
                ("launcher_lock", "sigint", False, (destination,)),
                ("work_file", "limit_one", False, ("what is left in the working output",)),
                ("work_file", "source_eos", True, ("what is left in the working output",)),
                # The stops.
                ("stop_ignored", "quit_one", False, ("the run did not end at its stop",)),
                ("stop_ignored", "desktop_quit", True, ("the run did not end at its stop",)),
                ("short_run", "desktop_quit", False, (stopped,)),
                ("sigint_fails", "sigint", False, ("the status", "130")),
                ("sigint_fails", "sigint", True, ("the status", "130")),
                # The input's end in a pause: the launcher cancels, in its words; the application does not end.
                ("no_acknowledgment", "paused_eof", False, (stopped,)),
                ("pair_after_pause", "paused_eof", False, ("a pair was reported while the run was paused",)),
                ("eof_ignored", "paused_eof", False, ("the run did not end at its input's end",)),
                ("eof_status", "paused_eof", False, ("the status of a paused run whose input ended",)),
                ("eof_silent", "paused_eof", False, ("the words of a paused run whose input ended",)),
                ("miopen_error", "paused_eof", False, (miopen,)),
                ("term_says_complete", "paused_eof", False, ("a last record",)),
                ("eof_keeps_claim", "paused_eof", False, ("claimed",)),
                ("leaves_a_process", "paused_eof", False, ("a process is left",)),
                ("records_missing", "paused_eof", False, (records,)),
                ("eof_leaves_file", "paused_eof", False, (destination,)),
                ("eof_ends", "paused_eof", True, ("the run ended at its input's end",)),
                ("eof_resumes", "paused_eof", True, ("a pair was reported while the run was paused",)),
                ("stop_ignored", "paused_eof", True, ("the run did not end at its interrupt",)),
                ("fewer_pictures", "paused_eof", True, ("the archive's pictures",)),
                # A termination, by each program's own answer: a launcher that dies by the signal or takes
                # it for a stop, says nothing, says its last record, leaves a file or its claim; an
                # application that handles the signal, says something, removes its file or its claim,
                # writes nothing, or leaves no lock; and one whose claim does not refuse the next launch.
                ("short_run", "sigterm", False, ("the run ended before it was terminated",)),
                ("term_dies", "sigterm", False, (terminated,)),
                ("term_completes", "sigterm", False, (terminated,)),
                ("miopen_error", "sigterm", False, (miopen,)),
                ("term_silent", "sigterm", False, (signalled,)),
                ("term_says_complete", "sigterm", False, ("a terminated run said its last record",)),
                ("leaves_a_process", "sigterm", False, ("a process is left",)),
                ("term_leaves_file", "sigterm", False, (files,)),
                ("launcher_lock", "sigterm", False, (destination,)),
                ("term_keeps_claim", "sigterm", False, (claim,)),
                ("records_missing", "sigterm", False, (records,)),
                ("term_handled", "sigterm", True, (terminated,)),
                ("term_words", "sigterm", True, (signalled,)),
                ("term_complete_then_dies", "sigterm", True, ("a terminated run said its last record",)),
                ("leaves_a_process", "sigterm", True, ("a process is left",)),
                ("term_removes_file", "sigterm", True, (files,)),
                ("term_empty_file", "sigterm", True, ("an archive of no bytes",)),
                ("no_lock", "sigterm", True, (destination,)),
                ("term_releases", "sigterm", True, (claim,)),
                ("ignores_claim", "sigterm", True, ("the status of the next launch of a terminated game",)),
                ("claim_words", "sigterm", True, ("the words of a launch of a game that is claimed",)),
                ("refused_after_playing", "sigterm", True, ("a launch of a game that is claimed played",)),
                ("refusal_leaves_a_process", "sigterm", True, ("a process is left",)),
                ("refusal_takes_claim", "sigterm", True, ("the claim after a launch it refused",)),
                # The launcher's game is free after a termination: its next launch is held as any launch is.
                ("status", "sigterm", False, ("the status", "3")),
                # An interrupt behind a termination does not make the run end in order.
                ("interrupt_downgrades", "abort_then_stop", False, (terminated,)),
                ("term_handled", "abort_then_stop", True, (terminated,)),
                ("term_releases", "abort_then_stop", True, (claim,)),
                # The clips.
                ("clip_reason", "clip_boundary", False, (reason,)),
                ("one_more", "clip_boundary", True, ("the bounded run's pairs",)),
                ("no_clip_result", "clip_settings_overlay", True, (reason,)),
                ("overlay_ignored", "clip_settings_overlay", False, ("the status", "78")),
                ("clip_reason", "clip_interrupted", True, (reason,)),
                ("stop_ignored", "clip_interrupted", False, (reason,)),
                ("short_run", "clip_interrupted", True, (stopped,)),
                ("ends_early", "clip_source_eos", False, (to_the_end,)),
                ("ends_early", "clip_source_eos", True, (to_the_end,)),
                ("clip_reason", "clip_source_eos", True, (reason,)),
                ("end_jump_refused", "clip_source_eos", False,
                 ("the jump in the launch's input was not carried out",)),
                ("end_jump_status", "clip_source_eos", False,
                 ("the status of a run its seek put at the recording's end",)),
                ("end_jump_plays", "clip_source_eos", False, ("a run at the recording's end played a pair",)),
                ("end_jump_no_record", "clip_source_eos", False, ("the last record of a run with no pair",)),
                ("pause_at_end_taken", "clip_source_eos", False, ("a run at the recording's end took a pause",)),
                ("end_jump_reason", "clip_source_eos", False, (reason,)),
                ("end_jump_claim", "clip_source_eos", False, ("what the run left",)),
                ("work_file", "clip_source_eos", False, ("what is left in the working output",)),
                ("queued_seek_ok", "clip_queued_quit", False,
                 ("the answer of a seek in a run that writes an archive",)),
                ("queued_seek_ok", "clip_queued_quit", True,
                 ("the answer of a seek in a run that writes an archive",)),
                ("clip_reason", "clip_queued_quit", False, (reason,)),
                ("clip_reason", "clip_queued_quit", True, (reason,)),
                ("queued_plays", "clip_queued_quit", False, (queued,)),
                ("queued_words", "clip_queued_quit", False, (queued,)),
                ("queued_cancels", "clip_queued_quit", True, (queued,)),
                ("no_word", "clip_queued_quit", True, (queued,)),
                ("queued_status", "clip_queued_quit", False,
                 ("the status of a run whose stop was in its input at the launch",)),
                ("status", "clip_queued_quit", True,
                 ("the status of a run whose stop was in its input at the launch", "3")),
                ("miopen_error", "clip_queued_quit", False, (miopen,)),
                ("queued_pair_then_cancel", "clip_queued_quit", False,
                 ("a run that was stopped before its first pair played",)),
                ("term_keeps_claim", "clip_queued_quit", False, ("claimed",)),
                ("leaves_a_process", "clip_queued_quit", False, ("a process is left",)),
                ("term_leaves_file", "clip_queued_quit", False, (destination,)),
                ("fewer_pictures", "clip_queued_quit", True, ("the archive's pictures",)),
                ("drain_publishes", "clip_drain_abort", False, (terminated,)),
                ("clip_reason", "clip_drain_abort", False, (reason,)),
                ("term_says_complete", "clip_drain_abort", False, ("a terminated run said its last record",)),
                ("term_keeps_claim", "clip_drain_abort", False, (claim,)),
                ("term_handled", "clip_drain_abort", True, (terminated,)),
                ("term_releases", "clip_drain_abort", True, (claim,)),
                # Three archives of named sizes and codecs.
                ("codec_swapped", "archive_codecs", False, ("the archive's codec",)),
                ("size_other", "archive_codecs", True, ("the archive's size",)),
                ("size_unnamed", "archive_codecs", False, ("the archives' sizes",)),
                ("size_said_wrong", "archive_codecs", True, ("the archives' sizes",)),
                ("copy_other_picture", "archive_codecs", False, ("a copy shows another picture",)),
                ("announced_twice", "archive_codecs", True, ("announced twice",)),
                ("not_announced", "archive_codecs", False, ("the archives the run announced",)),
                ("fewer_pictures", "archive_codecs", True, ("the archive's pictures",)),
                ("no_lock", "archive_codecs", True, (destination,)),
                ("term_leaves_file", "archives_abort", False, (files,)),
                ("term_removes_file", "archives_abort", True, (files,)),
                ("not_announced", "archives_abort", True, ("the archives the run announced",)),
                ("size_unnamed", "archives_abort", False, ("the archives' sizes",)),
                # The desktop's commands in an archive's run.
                ("seek_moves", "archive_controls", False, (stopped,)),
                ("seek_moves", "archive_controls", True, (stopped,)),
                ("channel_activated", "archive_controls", False, (stopped,)),
                ("channel_words", "archive_controls", False, (stopped,)),
                ("channel_words", "archive_controls", True, (stopped,)),
                ("overlays_applied", "archive_controls", True, (stopped,)),
                ("overlays_reason", "archive_controls", False, (stopped,)),
                ("overlays_reason", "archive_controls", True, (stopped,)),
                ("no_acknowledgment", "archive_controls", True, (stopped,)),
                ("reset_not_carried", "archive_controls", False, ("the playback records behind the reset",)),
                ("pause_drops", "archive_controls", True, ("the archive's pictures",)),
                ("pause_shortens", "archive_controls", False, ("the archive's length",)),
                ("one_more", "archive_controls", False, ("the bounded run's pairs",)),
                ("launcher_lock", "archive_controls", False, (destination,)),
                # A stand-in that takes no word of how far it is read, and plays on: its run is over before
                # the first of the commands is in.
                ("out_of_step", "archive_controls", False, (stopped,)),
                ("out_of_step", "archive_controls", True, (stopped,)),
                # The recording's end, and an archive without sound.
                ("ends_early", "source_eos", False, (to_the_end,)),
                ("ends_early", "source_eos", True, (to_the_end,)),
                ("no_archive", "source_eos", True, ("no archive under its name",)),
                ("fewer_pictures", "source_eos", False, ("the archive's pictures",)),
                ("no_sound", "source_eos", False, ("the archive's sound",)),
                ("no_lock", "source_eos", True, (destination,)),
                ("sound_kept", "video_only", False, ("the archive's sound",)),
                ("sound_kept", "video_only", True, ("the archive's sound",)),
                ("no_lock", "video_only", True, (destination,)),
                # The stitched archive: a sink with no filter, by each program's own answer; the panorama's
                # record, the launcher's; and the archive's depth, size, shape, picture and tone.
                ("unfiltered_plays", "stitched", False, ("the status of a stitched sink that names no filter",)),
                ("unfiltered_words", "stitched", False, ("the words of a stitched sink that names no filter",)),
                ("unfiltered_pair_then_refuses", "stitched", False, ("a refused launch played",)),
                ("unfiltered_claims", "stitched", False, ("what a refused launch left",)),
                ("unfiltered_writes", "stitched", False, ("a refused launch wrote an archive",)),
                ("unfiltered_refused", "stitched", True, ("the status", "1")),
                ("panorama_missing", "stitched", False, ("the panorama's record",)),
                ("panorama_said", "stitched", True, ("the panorama's record",)),
                ("panorama_size_wrong", "stitched", False, ("the panorama's size",)),
                ("panorama_encoded_wrong", "stitched_only", False, ("the size the panorama is encoded at",)),
                ("eight_bit", "stitched", False, ("the archive's depth",)),
                ("enlarged", "stitched_only", True, (size,)),
                ("too_tall", "stitched", False, (size,)),
                ("odd_size", "stitched_only", False, (size,)),
                ("copy_shape", "stitched", False, ("the stitched archive's shape",)),
                ("flat", "stitched_only", False, ("the stitched archive's first picture is flat",)),
                ("tone_twice", "stitched", True, ("the exposure",)),
                ("tone_missing", "stitched_only", False, ("the exposure",)),
                ("program_beside", "stitched_only", True, (destination,)),
                ("fewer_pictures", "stitched", False, ("the archive's pictures",)),
                ("term_leaves_file", "stitched_abort", False, (files,)),
                ("term_releases", "stitched_abort", True, (claim,)),
                ("not_announced", "stitched_abort", False, ("the archives the run announced",)),
                # A managed run whose program is interrupted: the launcher completes it, the application
                # completes it as failed, with its archive whole.
                ("short_run", "managed_sigint", False, ("the run ended before it was interrupted",)),
                ("miopen_error", "managed_sigint", True, (miopen,)),
                ("claim_left", "managed_sigint", False, ("claimed",)),
                ("leaves_a_process", "managed_sigint", True, ("a process is left",)),
                ("interrupt_fails_run", "managed_sigint", False, ("'program'", "the finalizer's status")),
                ("interrupt_completes", "managed_sigint", True, ("'program'", "the finalizer's status")),
                ("manifest_untouched", "managed_sigint", True, ("'program'", "the run's state", "running")),
                ("publishes_short", "managed_sigint", False, ("the published pictures",)),
                ("fewer_pictures", "managed_sigint", False, ("the published pictures",)),
                ("fewer_pictures", "managed_sigint", True, ("the archive's pictures",)),
                ("stop_ignored", "managed_sigint", False, ("the run did not end at its interrupt",)),
                ("stop_ignored", "managed_sigint", True, ("the run did not end at its interrupt",)),
                ("no_sound", "managed_sigint", False, ("the archive's sound",)),
                ("no_complete", "managed_sigint", False, ("the program's last record",)),
                ("no_complete", "managed_sigint", True, ("the program's last record",)),
                ("word_last", "managed_sigint", True, ("the application's word and its last record",)),
                ("launcher_word", "managed_sigint", False, ("the launcher said the application's word",)),
                ("not_announced", "managed_sigint", True, ("the archive the run announced",)),
                ("managed_elsewhere", "managed_sigint", True, ("the archive is not in the working directory",)),
                ("archive_not_whole", "managed_sigint", True, ("the archive is not whole",))):
            refused(fault, case, application, *named)

        # What the finalizer does wrong: one that neither hands an interrupt on nor marks its run for it,
        # one that marks its run and does not hand the interrupt on, so that its program plays to its limit,
        # one that leaves an interrupted run's state as its program wrote it, one that says nothing of a run
        # that was not completed, removes its working directory or publishes it all the same, and one that
        # publishes without a sidecar, with a file more, under a receipt that is not complete, or keeps a
        # published run's working directory.
        for fault, application, named in (
                ("interrupt_not_marked", False, ("'finalizer'", "the finalizer's status")),
                ("interrupt_not_marked", True, ("'finalizer'", "the finalizer's status")),
                ("interrupt_not_handed", False, ("'finalizer'", "the run did not end at its interrupt")),
                ("interrupt_not_handed", True, ("'finalizer'", "the run did not end at its interrupt")),
                ("interrupt_state_kept", False, ("'finalizer'", "the run's state")),
                ("finalizer_silent", True, ("the finalizer's words",)),
                ("work_removed", True, ("the working directory of a run that was not completed is gone",)),
                ("fails_but_publishes", True, ("a run that was not completed published",)),
                ("no_sidecar", False, ("what was published",)),
                ("publishes_more", False, ("what the game's directory gained",)),
                ("receipt_state", False, ("the run's receipt",)),
                ("work_left", False, ("the run's receipt",))):
            refused(None, "managed_sigint", application, *named, finalizer_fault=fault)

        # A game whose stitched canvas has Program's shape: its stitched archive is no wider for its height
        # than Program is, and the case says that it cannot tell the two apart.
        refused(None, "stitched", False, "the stitched archive has Program's shape", canvas=[7680, 4320])

        # Only a stand-in's launch is read in step, and only where its case allows it. What a launch found in
        # its environment and in its input, kept by the stand-in: a launch made with a program's context is
        # sent no word of how far it is read; a stand-in's is, each command behind the word for the line
        # before the one that asked for it; and a stand-in's launch of a case that does not allow it is played
        # as a program's. The case's verdict is not asked here: a run that is not read in step can be over
        # before its commands are in. A stand-in that kept nothing is a failed expectation of the row that
        # reads it.
        def heard(case, in_step):
            kept = scratch / ("heard-%d" % count[0])
            with contextlib.suppress(AssertionError), contextlib.redirect_stderr(io.StringIO()), \
                    contextlib.redirect_stdout(io.StringIO()):
                play(case, True, in_step=in_step, input=str(kept))
            return kept.read_text().splitlines() if kept.exists() else []

        def marks(lines):
            return [line for line in lines if line.startswith("#")]

        in_step = module.launches().IN_STEP
        plain = heard("archive_controls", False)
        expect(plain[:1] == [in_step + "="] and not marks(plain),
               f"a launch made with a program's context is sent no word of how far it is read: {plain[:6]}")
        # The launch's own account says which of its lines asked for its first command: what that line made
        # the case send stands in the launch's input behind the word that the line before it is read, and
        # before the word that the line itself is. A play that says a line is read before it sends what the
        # line asked for fails here: its stand-in is let go before the command is in.
        with harness.late_operator(module.launches()) as launches:
            marked = heard("archive_controls", True)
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
        other = heard("quit_one", True)
        expect(other[:1] == [in_step + "="] and not marks(other),
               f"a stand-in's launch of a case that does not allow it is not read in step: {other[:6]}")
        # A stand-in stands. The first of the desktop's commands is sent LATE seconds after the line that asked
        # for it, which is longer than the stand-in's whole run lasts with its archives' end: the case accepts
        # the run all the same, in both roles, because the run stood behind that line until the command was
        # in. A stand-in that does not stand has played to its end by then, and its case refuses it.
        with harness.late_operator(module.launches(), LATE):
            for application in (False, True):
                accepted("archive_controls", application,
                         "a command that comes later than the stand-in's run lasts finds the run at the line "
                         "that asked for it")

        # A fault leaves the cases it has no part in alone: the refusals above are the fault's.
        accepted("limit_one", False, "a clip's reason, in a run with no clip", "clip_reason")
        accepted("quit_one", True, "an application that ends at its input's end, in a run whose input stays",
                 "eof_ends")
        accepted("sigint", False, "a termination taken for a stop, in a run that is not terminated",
                 "term_completes")
        accepted("limit_one", True, "a claim removed at a termination, in a run that is not terminated",
                 "term_releases")
        accepted("video_only", False, "a panorama's record missing, in a run with no stitched archive",
                 "panorama_missing")
        accepted("stitched_only", True, "a game whose stitched canvas has Program's shape, with no Program archive",
                 canvas=[7680, 4320])
        # A case that is none.
        try:
            play("none", False)
        except AssertionError as error:
            expect("no such case" in str(error), f"none: refused as no case: {error}")
        else:
            expect(False, "none: refused as no case")

        # The reader of a managed run's log looks once more when the run has ended: what a program wrote just
        # before its end is read, whenever the reader last looked.
        first, last = "HSTREAM_AMD_FRAME sequence=0 time-ns=0", "HSTREAM_AMD_COMPLETE frames=1 track-observations=0"
        log = scratch / "last-look.log"
        watch = module.Interrupter(log, scratch / "no-claim.yaml", True)
        log.write_text(first + "\n" + last + "\n")
        watch.stop()
        expect(watch.lines() == [first, last], "a managed run's log is read once more when the run has ended")
        # It reads the log through one descriptor: what the program wrote behind a look is read to its end
        # where the file's name is gone by then, as a published run's working directory is.
        log = scratch / "name-gone.log"
        log.write_text(first + "\n")
        watch = module.Interrupter(log, scratch / "no-claim.yaml", True)
        watch.look()
        with open(log, "a") as more:
            more.write(last + "\n")
        log.unlink()
        watch.stop()
        expect(watch.lines() == [first, last], "a log whose name is gone is read to its end")
        # A process's children are read from the kernel's process table, which every kernel has: one that
        # runs is found, and one that has ended is not.
        sleeper = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"])
        expect(module.children_of(os.getpid()).count(sleeper.pid) == 1,
               "a process is found among its parent's children")
        sleeper.kill()
        sleeper.wait()
        expect(sleeper.pid not in module.children_of(os.getpid()), "a process that has ended is no child any more")

        # A test that is killed leaves no launch behind. A managed run's launch is the finalizer, whose group
        # ends with the test (AmdProgramLifecycleTest.py, launched_apart); the program under it has a group
        # of its own and ends with its finalizer, as hstream-finalize's program does. A finalizer that gives
        # its program no end leaves it.
        def left_under(finalizer):
            call = "\n".join([
                "game = os.path.join(scratch, 'game')",
                "os.makedirs(os.path.join(game, '_hockeymon'))",
                "words = ['--game-dir', game, '--run-id', 'killed', '--work-root', scratch, '--']",
                "cases.play([%r] + words + args, env, patience=120)" % finalizer])
            return module.lifecycle().left_by_a_killed_test(Path(__file__).with_name("AmdPauseCommandCases.py"), call)

        left = left_under(program(programs, "killed-finalizer", False, finalizer=True))
        expect(not left, f"a managed launch whose test is killed leaves no program: left {left}")
        left = left_under(program(programs, "killed-outlived", False, "program_outlives_finalizer", finalizer=True))
        expect(len(left) == 1, f"a finalizer that gives its program no end leaves it when its test is killed: {left}")

    print(f"{count[0]} cases played, {len(failures)} failed expectations")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
