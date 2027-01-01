"""The recording cases beside a preview on a stand-in program: no GPU and no recording of a game.

AmdRestPreviewCases.py is what says, on real hardware, what a Program launch with the render sink does with a
recording and with the settings' launches (the rink map on an archive, a camera framed by the rink map, a
detector that passes frames by, an archive at the launcher's own bitrate key), for the AMD launcher and for
the one application in its own role. This holds those cases themselves, as AmdRestCaseTest.py holds the
recording cases and with its `main`: to the stand-in (AmdRestStandIn.py), which shows a preview's records and
takes what a run is told from its input, and which every case has to accept in both roles; and to the same
program doing one thing wrong, which the case named beside each fault has to refuse, for the reason named.

    AmdRestPreviewCaseTest.py [--settings]

A start holds one of the script's two sets of cases, as the script's own rules play one each: the recordings'
cases beside a preview, or with `--settings` the settings' (amd_rest_preview_case_test and
amd_rest_preview_settings_case_test).
"""

import contextlib
import importlib.util
import io
import json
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
# The managed run whose preview is read from the program's own log, which goes with the publication: a slower
# clock, so that the log stands long enough to be read.
twin.PACES["rink_map_managed_preview"] = 0.02
HOLDS = "every expectation of the %s cases beside a preview holds against the stand-in" % (
    "settings'" if "--settings" in sys.argv[1:] else "recordings'")


def cases():
    return beside("AmdRestPreviewCases")


def rows(module, accepted, refused, expect):
    """The cases beside a preview: each accepted in both roles, the ones that hold the one application to the
    launcher accepted with the launcher beside it, and each fault refused by the case named beside it. A row
    whose case is not of the set this start holds is passed by."""
    for case in module.CASES + module.SETTINGS_CASES:
        accepted(case, False, "the launcher's role")
        accepted(case, True, "the one application's role")
    expect(len(module.CASES) == 17, "seventeen cases beside a preview")
    expect(len(module.SETTINGS_CASES) == 10 and not set(module.SETTINGS_CASES) & set(module.CASES),
           "ten cases of the settings beside a preview, none of them a recordings' case")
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
            # A preview that stops drawing behind its first picture, and one that draws more than its pairs
            # and two.
            ("preview_draws_one", "telemetry_preview", both, ("a single window's draws are not its pairs",)),
            ("preview_draws_three_more", "telemetry_preview", both, ("a single window's draws are not its pairs",)),
            # A replay beside a preview.
            ("replay_no_record", "replay_preview_tracks", both, ("the replay's record",)),
            ("replay_other_track", "replay_preview_tracks", both, (replayed, "tracks")),
            ("preview_never_ready", "replay_preview_tracks", both, ("the preview stopped answering at step",)),
            ("replay_other_detection", "replay_preview_detections", both, (replayed, "detections")),
            ("replay_asks_cache", "replay_preview_detections", both, ("a replay asked the model cache",)),
            ("preview_no_draws", "replay_preview_detections", both, ("the windows' draws",)),
            ("preview_draws_one", "replay_preview_detections", both, ("a single window's draws are not its pairs",)),
            ("paced_takes_no_time", "replay_preview_paced", both, ("the run played ahead of the source by",)),
            # A replay that is told to stop.
            ("stop_ignored", "replay_preview_stop", both, ("the run played on to its limit",)),
            ("stop_loses_pairs", "replay_preview_stop", both, ("the samples are not the pairs reported",)),
            ("stop_open", "replay_preview_stop", both, ("the recording is not closed complete",)),
            ("replay_other_track", "replay_preview_stop", both, (replayed,)),
            ("replay_asks_cache", "replay_preview_stop", both, ("a replay asked the model cache",)),
            ("same_run", "replay_preview_stop", both, ("the replay's run is its recording's",)),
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
            # The window of a replay that is paused is held to its pairs at least, and to nothing over them;
            # the launcher's launch of that case, which is not paused, and the paced replay keep the pairs
            # and at most two more.
            ("preview_draws_one", "replay_preview_pause", (True,), (
                "a window that was paused drew fewer pictures than its pairs",)),
            ("preview_draws_three_more", "replay_preview_pause", (False,), (
                "a single window's draws are not its pairs and at most two more",)),
            ("preview_draws_three_more", "replay_preview_paced", both, (
                "a single window's draws are not its pairs and at most two more",)),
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
            ("envelope_of_the_other", "telemetry_only_preview_managed", (False,), ("the first sample",)),
            ("envelope_of_the_other", "telemetry_only_preview_managed", (True,), ("a first sample's time",)),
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
    # The application's paused window draws one picture more than its pairs, as the case's own account has
    # it, and three more on top of that are no failure of a window that was paused.
    said = io.StringIO()
    with contextlib.redirect_stdout(said):
        accepted("replay_preview_pause", True, "a window that was paused and drew its pairs and one more")
        accepted("replay_preview_pause", True, "a window that was paused and drew four pictures more than its pairs",
                 fault="preview_draws_three_more")
    told = []
    for line in said.getvalue().splitlines():
        if line.startswith("{"):
            told.append(json.loads(line))
        else:
            print(line, flush=True)
    paused = [(account["frames"], account["draws"]) for account in told
              if account.get("case") == "replay_preview_pause"]
    expect(not paused or [draws[0] - frames for frames, draws in paused] == [1, 4],
           "the stand-in's paused window draws one picture more than its pairs, and four with the fault: %s" % paused)
    # The two programs' recordings, which have to be the same to the bit. A launcher whose run that detects has
    # one detection that is not the application's is refused by the comparison of the published recordings.
    refused(None, "archives_preview_managed", True, "the two programs' published recordings are not the same",
            "detections", launcher=True, launcher_fault="other_detection")
    # Of the two programs' replays of one recording no difference in one program's recording reaches the
    # comparison: each replay is held to its recording's first samples, as many as it has, and the schema binds
    # every row of a recording to a sample, so what differs is refused there first (`replay_other_track`,
    # `replay_other_detection`). What the comparison holds besides is that the two are two runs: two programs
    # that name a replay's run after the recording it replays are refused by it.
    for case in ("replay_preview_tracks", "replay_preview_detections", "replay_preview_paced"):
        refused("replay_run_of_its_recording", case, True,
                "the two programs' replays of one recording are not the same", "hold one run",
                launcher=True, launcher_fault="replay_run_of_its_recording")
    # A launcher whose archive is not the application's, and one that does not take the bitrate it is given.
    refused(None, "archives_preview_managed", True, "the two programs' published archives are not the same",
            launcher=True, launcher_fault="other_picture")
    refused(None, "archives_preview_managed", True, "the launcher's run", launcher=True,
            launcher_fault="ignores_bitrate")
    # A launcher that plans, where its admission refuses, beside the one application.
    refused(None, "look_ahead_preview", True, "the launcher's refusal", launcher=True, launcher_fault="launcher_plans")

    # The settings' cases beside a preview. With the launcher beside the one application both make the launches,
    # and their archives and recordings are compared.
    for case in ("rink_map_preview", "rink_map_unavailable_preview", "rink_map_managed_preview",
                 "rink_framing_preview", "rink_framing_unmapped_preview", "detector_interval_preview",
                 "bitrate_key_preview", "rink_maps_preview", "settings_preview_alone"):
        accepted(case, True, "the one application held to the launcher", launcher=True)
    drew = "a channel that was shown drew nothing"
    windows = "the windows' draws"
    says = "what the run says of the preview's map"
    tracker = "what the play tracker said of the map"
    for fault, case, roles, named in (
            # The settings' own cases with a preview on every line: what the settings' file holds of a case
            # still fails it, and each launch of it that plays to its end is held to its preview.
            ("map_not_drawn", "rink_map_preview", both, ("the map's ground",)),
            ("no_players", "rink_map_preview", both, ("no players on a later frame's map",)),
            ("preview_never_ready", "rink_map_preview", both, (ready,)),
            ("preview_other_request", "rink_map_preview", both, (ready,)),
            ("preview_draws_nothing", "rink_map_preview", both, (drew,)),
            ("preview_no_draws", "rink_map_preview", both, (windows,)),
            ("preview_draws_one", "rink_map_preview", both, ("a single window's draws are not its pairs",)),
            ("unavailable_silent", "rink_map_unavailable_preview", both, (
                "what is said of a map that cannot be loaded",)),
            ("preview_never_ready", "rink_map_unavailable_preview", both, (ready,)),
            ("map_not_drawn", "rink_map_managed_preview", both, ("the map's ground",)),
            ("registers_no_archive", "rink_map_managed_preview", both, ("what was published",)),
            ("preview_never_ready", "rink_map_managed_preview", both, (ready,)),
            ("preview_other_request", "rink_map_managed_preview", both, (ready,)),
            ("framing_no_ready", "rink_framing_preview", both, (tracker,)),
            ("framing_no_native", "rink_framing_preview", both, ("the framed and the native cameras",)),
            ("refusal_says_more", "rink_framing_preview", (True,), ("the start-up's one line",)),
            ("preview_never_ready", "rink_framing_preview", both, (ready,)),
            ("preview_draws_nothing", "rink_framing_preview", both, (drew,)),
            ("refusal_status", "rink_framing_unmapped_preview", both, ("the status of a refused launch",)),
            ("refusal_touches", "rink_framing_unmapped_preview", (True,), (
                "a launch refused before the claim changed the game",)),
            ("interval_ignored", "detector_interval_preview", both, ("the pairs passed by",)),
            ("interval_unbounded", "detector_interval_preview", both, ("the status of a refused launch",)),
            ("preview_never_ready", "detector_interval_preview", both, (ready,)),
            ("preview_no_draws", "detector_interval_preview", both, (windows,)),
            ("key_ignored", "bitrate_key_preview", both, ("both archives are opened at the key's number",)),
            ("encoder_holds", "bitrate_key_preview", both, ("the status of a launch whose key no encoder takes",)),
            ("preview_never_ready", "bitrate_key_preview", both, (ready,)),
            ("preview_other_request", "bitrate_key_preview", both, (ready,)),
            # The rink map on a launch's archive and on its preview: how often the launch loads the map.
            ("tool_not_run", "rink_maps_preview", both, ("ran Hugin's tool not at all",)),
            ("preview_loads_its_own", "rink_maps_preview", both, (
                "a launch with both maps does not load the game's map once",)),
            ("map_never_ready", "rink_maps_preview", both, (says,)),
            ("map_frame_missing", "rink_maps_preview", both, (says,)),
            ("map_frame_twice", "rink_maps_preview", both, (says,)),
            ("preview_map_on_archive", "rink_maps_preview", both, ("a map's ground where no map is drawn",)),
            ("map_not_drawn", "rink_maps_preview", both, ("the map's ground",)),
            ("says_unavailable", "rink_maps_preview", both, ("a map could not be loaded",)),
            ("preview_never_ready", "rink_maps_preview", both, (ready,)),
            ("archive_short", "rink_maps_preview", both, ("the archive's pictures",)),
            # A preview that stands alone beside a recording, framed and with an interval.
            ("framing_no_prepared", "settings_preview_alone", both, (tracker,)),
            ("framing_no_native", "settings_preview_alone", both, ("the framed and the native cameras",)),
            ("framing_settings", "settings_preview_alone", both, ("the settings framed with",)),
            ("interval_ignored", "settings_preview_alone", both, ("the pairs passed by",)),
            ("interval_loses_tracks", "settings_preview_alone", both, ("the tracks over the pairs passed by",)),
            ("no_recording", "settings_preview_alone", both, ("the recording it announced",)),
            ("preview_never_ready", "settings_preview_alone", both, (ready,)),
            ("preview_draws_nothing", "settings_preview_alone", both, (drew,)),
            # The two beside a preview and the sink that discards: the launcher plays, the application
            # refuses the line at its start-up.
            ("discard_plays", "settings_preview_discard", (True,), ("the status of a line the start-up refuses",)),
            ("discard_status", "settings_preview_discard", (True,), ("the status of a line the start-up refuses",)),
            ("discard_other_words", "settings_preview_discard", (True,), ("the refusal's one line",)),
            ("discard_claims", "settings_preview_discard", (True,), ("what a refused line left",)),
            ("discard_writes", "settings_preview_discard", (True,), ("the game is not as it was",)),
            ("framing_no_ready", "settings_preview_discard", (False,), (tracker,)),
            ("preview_never_ready", "settings_preview_discard", (False,), (ready,))):
        for application in roles:
            refused(fault, case, application, *named)
    # The launcher beside the one application: a launcher whose archive or recording is not the application's,
    # and one that loads the game's map twice for a launch with both maps.
    refused(None, "rink_map_preview", True, "the two programs' archives are not the same", launcher=True,
            launcher_fault="other_picture")
    refused(None, "rink_maps_preview", True,
            "the two programs' archives of the launch with both maps are not the same", launcher=True,
            launcher_fault="other_picture")
    refused(None, "rink_maps_preview", True, "launcher", "a launch with both maps does not load the game's map once",
            launcher=True, launcher_fault="preview_loads_its_own")
    refused(None, "rink_framing_preview", True, "the two programs' recordings of a framed run are not the same",
            launcher=True, launcher_fault="framed_differs")
    refused(None, "settings_preview_alone", True,
            "the two programs' recordings beside a preview alone are not the same", launcher=True,
            launcher_fault="framed_differs")


if __name__ == "__main__":
    sys.exit(twin.main(sys.argv[1:], sys.modules[__name__]))
