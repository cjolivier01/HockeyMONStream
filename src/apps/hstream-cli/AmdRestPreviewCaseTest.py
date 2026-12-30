"""The recording cases beside a preview on a stand-in program: no GPU and no recording of a game.

AmdRestPreviewCases.py is what says, on real hardware, what a Program launch with the render sink does with a
recording, for the AMD launcher and for the one application in its own role. This holds those cases
themselves, as AmdRestCaseTest.py holds the recording cases and with its `main`: to the stand-in
(AmdRestStandIn.py), which shows a preview's records and takes what a run is told from its input, and which
every case has to accept in both roles; and to the same program doing one thing wrong, which the case named
beside each fault has to refuse, for the reason named.
"""

import importlib.util
from pathlib import Path
import sys


def beside(name):
    spec = importlib.util.spec_from_file_location(name, Path(__file__).with_name(name + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


twin = beside("AmdRestCaseTest")
# The launch that is told things while it plays under three windows is given a slower clock, so that its
# steps fit its pairs.
twin.PACES["replay_preview_tracks"] = 0.01
HOLDS = "every expectation of the cases beside a preview holds against the stand-in"


def cases():
    return beside("AmdRestPreviewCases")


def rows(module, accepted, refused, expect):
    """The cases beside a preview: each accepted in both roles, the ones that hold the one application to the
    launcher accepted with the launcher beside it, and each fault refused by the case named beside it."""
    for case in module.CASES:
        accepted(case, False, "the launcher's role")
        accepted(case, True, "the one application's role")
    expect(len(module.CASES) == 17, "seventeen cases beside a preview")
    for case in ("replay_preview_tracks", "replay_preview_detections", "replay_preview_paced", "look_ahead_preview",
                 "archives_preview_managed", "replay_managed_preview", "look_ahead_managed_preview"):
        accepted(case, True, "the one application held to the launcher", launcher=True)

    last = "the last record"
    both = (False, True)
    ready = "the preview's first pictures"
    replayed = "the replay is not its recording's first samples"
    for fault, case, roles, named in (
            # A recording the launch makes beside a preview.
            ("status", "telemetry_preview", both, ("the status",)),
            ("no_recording", "telemetry_preview", both, ("the recording it announced",)),
            ("incomplete", "telemetry_preview", both, ("telemetry_preview",)),
            ("fewer_samples", "telemetry_preview", both, ("telemetry_preview",)),
            ("claim_left", "telemetry_preview", both, ("claimed",)),
            ("preview_never_ready", "telemetry_preview", both, (ready,)),
            ("preview_other_request", "telemetry_preview", both, (ready,)),
            ("preview_ready_twice", "telemetry_preview", both, (ready,)),
            ("preview_draws_nothing", "telemetry_preview", both, ("a channel that was shown drew nothing",)),
            ("preview_no_draws", "telemetry_preview", both, ("the windows' draws",)),
            # A replay beside a preview.
            ("replay_no_record", "replay_preview_tracks", both, ("the replay's record",)),
            ("replay_other_track", "replay_preview_tracks", both, (replayed, "tracks")),
            ("preview_never_ready", "replay_preview_tracks", both, ("the preview stopped answering at step",)),
            ("replay_other_detection", "replay_preview_detections", both, (replayed, "detections")),
            ("replay_asks_cache", "replay_preview_detections", both, ("a replay asked the model cache",)),
            ("preview_no_draws", "replay_preview_detections", both, ("the windows' draws",)),
            ("paced_takes_no_time", "replay_preview_paced", both, ("the run played ahead of the source by",)),
            # A replay that is told to stop.
            ("stop_ignored", "replay_preview_stop", both, ("the run played on to its limit",)),
            ("stop_loses_pairs", "replay_preview_stop", both, ("the samples are not the pairs reported",)),
            ("stop_open", "replay_preview_stop", both, ("the recording is not closed complete",)),
            ("replay_other_track", "replay_preview_stop", both, (replayed,)),
            ("no_complete", "replay_preview_stop", both, (last,)),
            ("claim_left", "replay_preview_stop", both, ("claimed",)),
            # A replay that is paused: the application's key, which the launcher refuses.
            ("pause_leaks", "replay_preview_pause", (True,), ("a pair was reported while the run waited",)),
            ("pause_ignored", "replay_preview_pause", (True,), ("the run ended before its steps were taken",)),
            ("pause_drops_pair", "replay_preview_pause", (True,), (
                "a pair is not one period after the one before it",)),
            ("pause_doubles_pair", "replay_preview_pause", (True,), (
                "a pair is not one period after the one before it",)),
            ("key_not_refused", "replay_preview_pause", (False,), ("the run ended before its steps were taken",)),
            ("replay_other_track", "replay_preview_pause", both, (replayed,)),
            # A planned camera beside a preview: the launcher refuses, the application plans.
            ("launcher_plans", "look_ahead_preview", (False,), ("the admission's refusal",)),
            ("plan_no_record", "look_ahead_preview", (True,), ("the plan's record",)),
            ("plan_off", "look_ahead_preview", (True,), ("the recorded frames are not the plan's",)),
            ("preview_never_ready", "look_ahead_preview", (True,), (ready,)),
            # A recording that ends before the cameras do.
            ("early_plays", "recording_ends_early", both, ("the status of a replay that ends early",)),
            ("early_status", "recording_ends_early", both, ("the status of a replay that ends early",)),
            ("early_claim_left", "recording_ends_early", both, ("what a refused replay left",)),
            ("early_recording_open", "recording_ends_early", both, ("the recording a refused replay left",)),
            ("early_other_words", "recording_ends_early", both, ("the reader's words",)),
            ("early_draws", "recording_ends_early", both, ("a refused replay drew pictures",)),
            ("early_no_recording", "recording_ends_early", both, ("the recording a refused replay announced",)),
            ("replay_no_record", "recording_ends_early", both, ("the replay's record",)),
            # A desktop's launch whose recording is switched off.
            ("off_records", "recording_off_preview", both, ("a launch that records nothing said a recording",)),
            ("off_makes_directory", "recording_off_preview", both, ("the directory was made",)),
            ("off_silent", "recording_off_preview", (True,), ("what the launch says of its recording",)),
            ("off_says", "recording_off_preview", (False,), ("what the launch says of its recording",)),
            ("preview_never_ready", "recording_off_preview", both, (ready,)),
            # The managed runs beside a preview.
            ("registers_nothing", "telemetry_only_preview_managed", both, ("what was published",)),
            ("incomplete", "telemetry_only_preview_managed", both, (
                "the published recording is not closed complete",)),
            ("claim_left", "telemetry_only_preview_managed", both, ("claimed",)),
            ("preview_never_ready", "telemetry_only_preview_managed", both, (ready,)),
            ("registers_no_archive", "archives_preview_managed", both, ("what was published",)),
            ("archive_short", "archives_preview_managed", both, ("the archive's pictures",)),
            ("preview_other_request", "archives_preview_managed", both, (ready,)),
            ("replay_no_record", "replay_managed_preview", both, ("the replay's record",)),
            ("replay_other_track", "replay_managed_preview", both, (replayed,)),
            ("preview_never_ready", "replay_managed_preview", both, (ready,)),
            ("launcher_plans", "look_ahead_managed_preview", (False,), ("the admission's refusal",)),
            ("plan_unmarked", "look_ahead_managed_preview", (True,), ("the receipt's mark of a planned camera",)),
            ("preview_never_ready", "look_ahead_managed_preview", (True,), (ready,)),
            # A recording beside a preview and the sink that discards: the launcher plays, the application
            # refuses the line at its start-up.
            ("discard_plays", "preview_discard", (True,), ("the status of a line the start-up refuses",)),
            ("discard_status", "preview_discard", (True,), ("the status of a line the start-up refuses",)),
            ("discard_other_words", "preview_discard", (True,), ("the refusal's line",)),
            ("discard_claims", "preview_discard", (True,), ("what a refused line left",)),
            ("discard_writes", "preview_discard", (True,), ("the game is not as it was",)),
            ("no_recording", "preview_discard", (False,), ("the recording it announced",)),
            ("replay_no_record", "preview_discard", (False,), ("the replay's record",)),
            ("registers_nothing", "preview_discard", (False,), ("what was published",)),
            # A seek sent into a run beside a preview that replays or records: each program's own refusal,
            # once, and the run plays on.
            ("seek_answered_ok", "replay_preview_seek", both, ("what the run says of the seek",)),
            ("seek_of_the_other_role", "replay_preview_seek", both, ("what the run says of the seek",)),
            ("seek_unanswered", "replay_preview_seek", both, ("the seek was not sent or not answered",)),
            ("seek_says_more", "replay_preview_seek", both, ("what the run says of the seek",)),
            ("seek_other_counts", "replay_preview_seek", both, ("the last record's counts",)),
            ("replay_other_track", "replay_preview_seek", both, (replayed,)),
            ("preview_never_ready", "replay_preview_seek", both, ("the seek was not sent or not answered",)),
            ("seek_answered_ok", "telemetry_preview_seek", both, ("what the run says of the seek",)),
            ("seek_of_the_other_role", "telemetry_preview_seek", both, ("what the run says of the seek",)),
            ("seek_unanswered", "telemetry_preview_seek", both, ("the seek was not sent or not answered",)),
            ("incomplete", "telemetry_preview_seek", both, ("the recording is not one complete run",)),
            ("fewer_samples", "telemetry_preview_seek", both, ("the recording is not one complete run",)),
            # Runs that are told to stop at the source's pace.
            ("stop_loses_pairs", "paced_stop", both, ("the samples are not the pairs reported",)),
            ("stop_open", "paced_stop", both, ("the recording is not closed complete",)),
            ("registers_nothing", "paced_stop", both, ("what was published",)),
            ("archive_short", "paced_stop", both, ("the archive's pictures",))):
        for application in roles:
            refused(fault, case, application, *named)
    # A launcher whose archive is not the application's, and one that does not take the bitrate it is given.
    refused(None, "archives_preview_managed", True, "the two programs' published archives are not the same",
            launcher=True, launcher_fault="other_picture")
    refused(None, "archives_preview_managed", True, "the launcher's run", launcher=True,
            launcher_fault="ignores_bitrate")
    # A launcher that plans, where its admission refuses, beside the one application.
    refused(None, "look_ahead_preview", True, "the launcher's refusal", launcher=True, launcher_fault="launcher_plans")


if __name__ == "__main__":
    sys.exit(twin.main([], sys.modules[__name__]))
