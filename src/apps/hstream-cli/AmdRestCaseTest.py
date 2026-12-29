"""The recording cases on a stand-in program: no GPU and no recording of a game.

    AmdRestCaseTest.py [preview]

AmdRestCases.py is what says, on real hardware, that a Program launch records the play tracker's database,
replays a recording's detections or tracks and plans its camera over one: for the AMD launcher, and for the
one application in its own role. This holds the cases themselves: to a program that records and replays as
each of the two does (AmdRestStandIn.py), which every case has to accept in both roles, and to the same
program doing one thing wrong, which the case named beside each fault has to refuse, for the reason named.
Without a word it holds the recording cases; with `preview`, the cases beside a preview.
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
# The stand-in's recording, and its clock: a pair every 2 ms.
RECORDING = {"rate": [RATE.numerator, RATE.denominator], "phase_ns": 2020838, "pairs": 2400, "pace": 0.002}
START = "3"
# A case whose launch is told things while it plays is given a slower clock, so that its steps fit its pairs.
PACES = {"replay_preview_tracks": 0.01}


def cases():
    spec = importlib.util.spec_from_file_location("rest_cases", Path(__file__).with_name("AmdRestCases.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def schema():
    """The telemetry database's schema, among this test's data."""
    here = Path(__file__).resolve()
    for root in [Path(os.environ.get("TEST_SRCDIR", "")) / os.environ.get("TEST_WORKSPACE", "_main"), *here.parents]:
        path = root / "src" / "libs" / "recording" / "schema.sql"
        if path.is_file():
            return str(path)
    raise AssertionError("the telemetry schema is not among the test's data")


def program(directory, name, application, structural, fault=None, mode=None, pace=None):
    """A launcher for the stand-in in one role, with one fault or none; `mode` makes it the finalizer or the
    plan's tool, and `pace` gives it another clock than the recording's."""
    told = dict(RECORDING, application=application, fault=fault, schema=schema(), structural=str(structural))
    if pace is not None:
        told["pace"] = pace
    path = directory / name
    path.write_text("#!/bin/sh\nREST_STAND_IN={} exec {} -B {} {}\"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdRestStandIn.py"))), (mode + " ") if mode else ""))
    path.chmod(0o755)
    return str(path)


def archive(path, frames, published=False):
    """The stand-in's archive is a text: how many pictures it holds."""
    told = json.loads(Path(path).read_text())
    assert told["frames"] == frames and not told.get("partial"), (
        "the archive's pictures", str(path), told, frames)


def compare(one, other, kind):
    """Why the stand-in's archives in two directories are not the same, or nothing: each holds one, a text of
    its bitrate and of what its pictures showed."""
    texts = []
    for directory in (one, other):
        found = sorted(Path(directory).glob("*.mp4"))
        assert len(found) == 1 and "program_4k_output" in found[0].name and kind == "program-4k", (
            "the archives to compare", [path.name for path in found], kind)
        texts.append(json.loads(found[0].read_text()))
    if texts[0] == texts[1]:
        return None
    return "the stand-in's archives differ: " + ", ".join(
        key for key in sorted(set(texts[0]) | set(texts[1])) if texts[0].get(key) != texts[1].get(key))


def beside_a_preview(module, accepted, refused, expect):
    """The cases beside a preview: each accepted in both roles, the ones that hold the one application to the
    launcher accepted with the launcher beside it, and each fault refused by the case named beside it."""
    for case in module.PREVIEW_CASES:
        accepted(case, False, "the launcher's role")
        accepted(case, True, "the one application's role")
    expect(len(module.PREVIEW_CASES) == 17, "seventeen cases beside a preview")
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
            ("early_recording_open", "recording_ends_early", (False,), ("the recording a refused replay left",)),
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


def main():
    module = cases()
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    with tempfile.TemporaryDirectory(prefix="rest-case-") as scratch:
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
        structural = scratch / "configs" / "ds_hockey_app_config.yaml"
        structural.parent.mkdir()
        structural.write_text("application: {}\n")
        programs = scratch / "programs"
        programs.mkdir()
        count = [0]

        def play(case, application, fault=None, launcher=False, finalizer_fault=None, launcher_fault=None):
            count[0] += 1
            role = "one" if application else "launcher"
            tag = "%s-%s-%d" % (role, fault or finalizer_fault or launcher_fault or "plays", count[0])
            pace = PACES.get(case)
            cli = program(programs, tag, application, structural, fault, pace=pace)
            context = module.Context(
                cli, application, "twin", START, scratch / ("run-%d" % count[0]), rate=RATE, patience=60,
                archive=archive, structural=structural, compare=compare, compiles=False,
                launcher=program(programs, tag + "-launcher", False, structural, launcher_fault,
                                 pace=pace) if launcher else None,
                finalizer=program(programs, tag + "-finalizer", application, structural, finalizer_fault, "--finalize"),
                plan=program(programs, tag + "-plan", application, structural, None, "--plan"))
            module.play_case(context, case)

        def accepted(case, application, what, **more):
            try:
                play(case, application, **more)
            except AssertionError as refused:
                expect(False, "%s: %s is accepted: %s" % (what, case, str(refused)[:900]))

        def refused(fault, case, application, *named, **more):
            role = "the one application" if application else "the launcher"
            try:
                # A refused run is printed whole by its case: not here, where it is expected.
                with contextlib.redirect_stderr(io.StringIO()):
                    play(case, application, fault, **more)
            except AssertionError as error:
                said = str(error)
                expect(all(word in said for word in named),
                       "%s in %s's role: %s refuses it for %s: %s" % (fault, role, case, named, said[:600]))
            else:
                expect(False, "%s in %s's role: %s refuses it" % (fault, role, case))

        last = "the last record"
        both = (False, True)
        if sys.argv[1:] == ["preview"]:
            beside_a_preview(module, accepted, refused, expect)
            print("%d cases played" % count[0], flush=True)
            if failures:
                print("%d FAILED" % len(failures), flush=True)
                return 1
            print("every expectation of the cases beside a preview holds against the stand-in", flush=True)
            return 0

        # A program that records and replays as each of the two does is accepted by every case.
        for case in module.CASES:
            accepted(case, False, "the launcher's role")
            accepted(case, True, "the one application's role")
        expect(len(module.CASES) == 8, "eight cases")
        # The one application beside the launcher it is held to: the launcher records, both replay.
        for case in ("replay_tracks", "replay_detections", "look_ahead", "replay_managed", "look_ahead_managed"):
            accepted(case, True, "the one application held to the launcher", launcher=True)

        for fault, case, roles, named in (
                # A recording.
                ("status", "telemetry", both, ("the status",)),
                ("gap", "telemetry", both, ("telemetry",)),
                ("no_complete", "telemetry", both, (last,)),
                ("one_more", "telemetry", both, ("telemetry",)),
                ("claim_left", "telemetry", both, ("claimed",)),
                ("leaves_a_process", "telemetry", both, ("a process is left",)),
                ("no_recording", "telemetry", both, ("the recording it announced",)),
                ("announces_twice", "telemetry", both, ("the recording it announced",)),
                ("incomplete", "telemetry", both, ("telemetry",)),
                ("outcome", "telemetry", both, ("failed",)),
                ("fewer_samples", "telemetry", both, ("telemetry",)),
                ("sample_time", "telemetry", both, ("telemetry",)),
                ("track", "telemetry", both, ("the tracks and the last record's",)),
                ("no_tracks", "telemetry", both, ("the tracks and the last record's",)),
                ("no_program", "telemetry", both, ("telemetry",)),
                ("settings_directory", "telemetry", both, ("/elsewhere",)),
                ("envelope_start", "telemetry", both, ("the start",)),
                ("envelope_of_the_other", "telemetry", (False,), ("the first sample",)),
                ("envelope_of_the_other", "telemetry", (True,), ("a first sample's time",)),
                ("no_source_files", "telemetry", both, ("the camera files",)),
                ("archive_short", "telemetry", both, ("the archive's pictures",)),
                ("artifact", "telemetry", both, ("an artifact of the calibration changed",)),
                ("stranger", "telemetry", both, ("changed in the game",)),
                # A termination, by each program's own answer.
                ("abort_status", "telemetry_abort", (False,), ("the status of a terminated run",)),
                ("abort_completes", "telemetry_abort", (False,), ("a last record",)),
                ("abort_leaves_archive", "telemetry_abort", (False,), ("the archive's file",)),
                ("abort_claim", "telemetry_abort", (False,), ("the game's claim",)),
                ("abort_outcome", "telemetry_abort", (False,), ("what the database says of a terminated run",)),
                ("application_cancels", "telemetry_abort", (True,), ("the status of a terminated run",)),
                ("abort_unclaims", "telemetry_abort", (True,), ("the status of a terminated run",)),
                ("no_recording", "telemetry_abort", both, ("the recording it announced",)),
                # A managed run for the telemetry alone.
                ("status", "telemetry_only_managed", both, ("the finalizer's status",)),
                ("claim_left", "telemetry_only_managed", both, ("claimed",)),
                ("registers_nothing", "telemetry_only_managed", both, ("what was published",)),
                ("incomplete", "telemetry_only_managed", both, ("telemetry_only_managed",)),
                ("one_more", "telemetry_only_managed", both, ("the samples",)),
                ("envelope_of_the_other", "telemetry_only_managed", both, ("telemetry_only_managed",)),
                # A replay.
                ("replay_no_record", "replay_tracks", both, ("the replay's record",)),
                ("replay_wrong_run", "replay_tracks", both, ("the replay's record",)),
                ("replay_other_mode", "replay_tracks", both, ("the replay's record",)),
                ("replay_asks_cache", "replay_tracks", both, ("a replay asked the model cache",)),
                ("same_run", "replay_tracks", both, ("replay_tracks",)),
                ("replay_other_track", "replay_tracks", both, ("the replay is not its recording's first samples",
                                                               "tracks")),
                ("replay_other_detection", "replay_detections", both, (
                    "the replay is not its recording's first samples", "detections")),
                ("replay_other_rectangle", "replay_detections", both, (
                    "the replay is not its recording's first samples", "program")),
                ("replay_no_record", "replay_detections", both, ("the replay's record",)),
                ("no_tracks", "replay_detections", both, ("replay_detections",)),
                ("one_more", "replay_tracks", both, ("replay_tracks",)),
                # A seek sent into a replay that records nothing: each program's own refusal, nothing more said
                # of a seek, and the counts of the replay that was sent none.
                ("seek_answered_ok", "replay_tracks", both, ("what the run says of the seek",)),
                ("seek_of_the_other_role", "replay_tracks", both, ("what the run says of the seek",)),
                ("seek_unanswered", "replay_tracks", both, ("what the run says of the seek",)),
                ("seek_says_more", "replay_tracks", both, ("what the run says of the seek",)),
                ("seek_other_counts", "replay_tracks", both, ("the last record's counts",)),
                # A planned camera: the launcher refuses, the application plans.
                ("launcher_plans", "look_ahead", (False,), ("the admission's refusal",)),
                ("refusal_status", "look_ahead", (False,), ("the admission's refusal",)),
                ("refusal_claims", "look_ahead", (False,), ("what a refused launch left",)),
                ("application_refuses_plan", "look_ahead", (True,), ("look_ahead",)),
                ("plan_no_record", "look_ahead", (True,), ("the plan's record",)),
                ("plan_wrong_run", "look_ahead", (True,), ("the plan's record",)),
                ("plan_twice", "look_ahead", (True,), ("the plan's record",)),
                ("plan_off", "look_ahead", (True,), ("the recorded frames are not the plan's",)),
                ("plan_is_follower", "look_ahead", (True,), ("look_ahead",)),
                ("plan_no_native", "look_ahead", (True,), ("the replay is not its recording's first samples",)),
                ("replay_other_track", "look_ahead", (True,), ("the replay is not its recording's first samples",)),
                # A managed run that replays a recording's tracks into the 4K copy.
                ("replay_no_record", "replay_managed", both, ("the replay's record",)),
                ("replay_wrong_run", "replay_managed", both, ("the replay's record",)),
                ("replay_asks_cache", "replay_managed", both, ("a replay asked the model cache",)),
                ("registers_nothing", "replay_managed", both, ("the receipt's kind",)),
                ("registers_no_archive", "replay_managed", both, ("what was published",)),
                ("replay_other_track", "replay_managed", both, ("the replay is not its recording's first samples",)),
                ("archive_short", "replay_managed", both, ("the archive's pictures",)),
                ("claim_left", "replay_managed", both, ("claimed",)),
                ("replay_other_detection", "replay_managed", both, (
                    "the replay is not its recording's first samples", "detections")),
                ("replay_other_mode", "replay_managed", both, ("the replay's record",)),
                # The same run with the planned camera: the launcher refuses, the application plans.
                ("launcher_plans", "look_ahead_managed", (False,), ("the admission's refusal",)),
                ("refusal_status", "look_ahead_managed", (False,), ("the admission's refusal",)),
                ("refusal_claims", "look_ahead_managed", (False,), ("what a refused run left",)),
                ("application_refuses_plan", "look_ahead_managed", (True,), ("the finalizer's status",)),
                ("plan_no_record", "look_ahead_managed", (True,), ("the plan's record",)),
                ("plan_wrong_run", "look_ahead_managed", (True,), ("the plan's record",)),
                ("plan_twice", "look_ahead_managed", (True,), ("the plan's record",)),
                ("plan_off", "look_ahead_managed", (True,), ("the recorded frames are not the plan's",)),
                ("plan_is_follower", "look_ahead_managed", (True,), ("look_ahead_managed",)),
                ("plan_no_native", "look_ahead_managed", (True,), (
                    "the replay is not its recording's first samples",)),
                ("plan_unmarked", "look_ahead_managed", (True,), ("the receipt's mark of a planned camera",))):
            for application in roles:
                refused(fault, case, application, *named)
        # What the finalizer does wrong.
        for fault, named in (("receipt_state", ("telemetry_only_managed",)),
                             ("work_left", ("telemetry_only_managed",)),
                             ("receipt_not_required", ("telemetry_only_managed",)),
                             ("receipt_not_alone", ("telemetry_only_managed",)),
                             ("publishes_a_video", ("what was published",)),
                             ("publishes_nothing", ("what was published",))):
            for application in both:
                refused(None, "telemetry_only_managed", application, *named, finalizer_fault=fault)
        # What the finalizer of a managed replay does wrong, with the planned camera and without.
        for fault, case, named in (("receipt_state", "replay_managed", ("replay_managed",)),
                                   ("receipt_not_alone", "replay_managed", ("for the telemetry alone",
                                                                            "the receipt's kind")),
                                   ("work_left", "replay_managed", ("replay_managed",)),
                                   ("receipt_not_required", "replay_managed", ("the receipt's kind",)),
                                   ("publishes_a_video", "replay_managed", ("what was published",)),
                                   ("no_sidecar", "replay_managed", ("what was published",)),
                                   ("sidecar_kind", "replay_managed", ("replay_managed",)),
                                   ("number_off", "replay_managed", ("the published names",)),
                                   ("label_planned", "replay_managed", ("the published names",)),
                                   ("label_missing", "look_ahead_managed", ("the published names",)),
                                   ("no_mark", "look_ahead_managed", ("the receipt's mark of a planned camera",))):
            for application in both:
                if case == "look_ahead_managed" and not application:
                    continue  # The launcher's run is refused: nothing is published.
                refused(None, case, application, *named, finalizer_fault=fault)
        # The launcher beside the one application: a launcher that plans, where its admission refuses.
        refused(None, "look_ahead", True, "the launcher's refusal", launcher=True, launcher_fault="launcher_plans")
        refused(None, "look_ahead_managed", True, "the admission's refusal", launcher=True,
                launcher_fault="launcher_plans")
        # A launcher whose archive is not the application's, and one that does not take the bitrate it is given.
        refused(None, "replay_managed", True, "the two programs' published archives are not the same",
                launcher=True, launcher_fault="other_picture")
        refused("other_picture", "replay_managed", True, "the two programs' published archives are not the same",
                launcher=True)
        refused(None, "replay_managed", True, "the launcher's run", launcher=True, launcher_fault="ignores_bitrate")
        try:
            module.play_case(module.Context("/no/such/program", False, "twin", START, scratch / "none", rate=RATE,
                                            structural=structural), "nothing")
        except AssertionError as error:
            expect("no such case" in str(error), "a case that is none is refused by name: " + str(error))
        else:
            expect(False, "a case that is none is refused")
        print("%d cases played" % count[0], flush=True)

    if failures:
        print("%d FAILED" % len(failures), flush=True)
        return 1
    print("every expectation of the recording cases holds against the stand-in", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
