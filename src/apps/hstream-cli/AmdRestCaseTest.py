"""The recording cases on a stand-in program: no GPU and no recording of a game.

AmdRestCases.py is what says, on real hardware, that a Program launch records the play tracker's database,
replays a recording's detections or tracks and plans its camera over one, and, from unit 31b on, that it draws
the rink map on its archives, frames its camera by the map, passes frames by its detector and writes an archive
at the launcher's own bitrate key: for the AMD launcher, and for the one application in its own role. This
holds the cases themselves: to a program that does each as each of the two does (AmdRestStandIn.py), which
every case has to accept in both roles, and to the same program doing one thing wrong, which the case named
beside each fault has to refuse, for the reason named.

    AmdRestCaseTest.py [--settings]

A start holds one of the script's two sets of cases, as the script's own rules play one each: the recording
cases, or with `--settings` unit 31b's seven (amd_rest_case_test and amd_rest_settings_case_test).

AmdRestPreviewCaseTest.py holds the cases beside a preview with the same stand-in, by this file's `main`.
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
PACES = {}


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


# The archives' names in a directory that is compared, by kind (amd_sides/ArchivePairs.py).
NAMED = {"program": "program_8k_output", "program-4k": "program_4k_output", "program-mobile": "program_mobile_output",
         "stitched": "stitched_output"}


def compare(one, other, kinds):
    """Why the stand-in's archives in two directories are not the same, or nothing: each directory holds one
    of each kind that is named and no other, a text of its bitrate and of what its pictures showed."""
    differences = []
    for kind in kinds.split(","):
        texts = []
        for directory in (one, other):
            found = sorted(Path(directory).glob("*.mp4"))
            assert len(found) == len(kinds.split(",")), (
                "the archives to compare", [path.name for path in found], kinds)
            named = [path for path in found if NAMED[kind] in path.name]
            assert len(named) == 1, ("the archives to compare", [path.name for path in found], kind)
            texts.append(json.loads(named[0].read_text()))
        differences += [kind + "'s " + key for key in sorted(set(texts[0]) | set(texts[1]))
                        if texts[0].get(key) != texts[1].get(key)]
    if not differences:
        return None
    return "the stand-in's archives differ: " + ", ".join(differences)


def map_measures(mapped, plain, dimensions):
    """What the stand-in's archive with the rink map shows against the same launch's without it, in the
    measures the cases read of a real one: from the texts' own account of the map."""
    with_map, without = json.loads(Path(mapped).read_text()), json.loads(Path(plain).read_text())
    assert len(dimensions) == 3, ("the rink's dimensions", dimensions)
    drawn, before = with_map["map"], without["map"]
    outside = 0 if with_map["pictures"] == without["pictures"] and not drawn["spills"] else 99
    lines = 60 if drawn["lines"] else 0
    shares = [0.05 if players else 0.0 for players in drawn["players"][1:]]
    return dict(size=[3840, 2160], frames=with_map["frames"], outside=outside, white=0.9 if drawn["drawn"] else 0.0,
                before=0.9 if before["drawn"] else 0.0, centre=[lines, 0], blue=[0, lines], beside=[0, 0],
                players=[min(shares), max(shares)] if shares else [])


def header_bitrate(path):
    """The bit rate the stand-in's archive states, in kbit/s."""
    return json.loads(Path(path).read_text())["bitrate"]


def encoded_apart(one, other, kinds):
    """For each kind, whether the stand-in's archives in two directories are encoded differently: its texts'
    account of what each archive was encoded at."""
    told = {}
    for kind in kinds.split(","):
        texts = []
        for directory in (one, other):
            named = [path for path in sorted(Path(directory).glob("*.mp4")) if NAMED[kind] in path.name]
            assert len(named) == 1, ("the archives to compare", str(directory), kind)
            texts.append(json.loads(named[0].read_text()))
        told[kind] = texts[0]["encoded_at"] != texts[1]["encoded_at"]
    return told


def main(arguments, beside=None):
    """Holds the recording cases or unit 31b's; or, with `beside`, the cases of another file that are built
    from them (AmdRestPreviewCaseTest.py): `beside.cases()` is that file's module and `beside.rows` plays them."""
    module = beside.cases() if beside else cases()
    failures = []
    # The set this start holds. Every row below names its case, and a row of the other set is passed by.
    selected = module.SETTINGS_CASES if "--settings" in arguments else module.CASES

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    def held_here(case):
        """Whether this start holds a row's case. A case of neither set is a mistake of this file."""
        expect(case in module.CASES or case in module.SETTINGS_CASES, "a row names a case of neither set: " + case)
        return case in selected

    with tempfile.TemporaryDirectory(prefix="rest-case-") as scratch:
        scratch = Path(scratch)
        # A saved game as far as the cases read it: settings, an inventory, the two journals, artifacts.
        state = scratch / "games" / "twin" / "_hockeymon"
        state.mkdir(parents=True)
        (state / "config.yaml").write_text(
            "game:\n  videos:\n    left: [a.mp4]\n    right: [b.mp4]\n"
            "hstream_ui:\n  stitching_calibration:\n    status: complete\n    rink_mask_status: complete\n")
        (state / "manifest.json").write_text("{}\n")
        # A reviewed rink map as far as the cases read it: the rink's dimensions and the calibration it is of.
        (state / "rink-map.yaml").write_text(
            "schema: hstream-rink-map-v1\ncalibration_revision: 16b32ce735d8\ndimensions_m: [60.96, 25.908, 7.62]\n")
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
                archive=archive, structural=structural, compare=compare, map_measures=map_measures,
                header_bitrate=header_bitrate, encoded_apart=encoded_apart, compiles=False,
                launcher=program(programs, tag + "-launcher", False, structural, launcher_fault,
                                 pace=pace) if launcher else None,
                finalizer=program(programs, tag + "-finalizer", application, structural, finalizer_fault, "--finalize"),
                plan=program(programs, tag + "-plan", application, structural, None, "--plan"))
            module.play_case(context, case)

        def accepted(case, application, what, **more):
            if not held_here(case):
                return
            try:
                play(case, application, **more)
            except AssertionError as refused:
                expect(False, "%s: %s is accepted: %s" % (what, case, str(refused)[:900]))

        def refused(fault, case, application, *named, **more):
            if not held_here(case):
                return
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

        if beside:
            beside.rows(module, accepted, refused, expect)
            print("%d cases played" % count[0], flush=True)
            if failures:
                print("%d FAILED" % len(failures), flush=True)
                return 1
            print(beside.HOLDS, flush=True)
            return 0

        # A program that records and replays as each of the two does is accepted by every case.
        for case in selected:
            accepted(case, False, "the launcher's role")
            accepted(case, True, "the one application's role")
        expect(len(module.CASES) == 8, "eight cases")
        expect(len(module.SETTINGS_CASES) == 7 and not set(module.SETTINGS_CASES) & set(module.CASES),
               "seven cases of the settings, none of them a recording case")
        # The one application beside the launcher it is held to: the launcher records, both replay; and, for
        # unit 31b's cases, both make the launch and their archives and recordings are compared.
        for case in ("replay_tracks", "replay_detections", "look_ahead", "replay_managed", "look_ahead_managed",
                     "rink_map", "rink_map_unavailable", "rink_map_managed", "rink_framing", "rink_framing_unmapped",
                     "detector_interval", "bitrate_key"):
            accepted(case, True, "the one application held to the launcher", launcher=True)

        last = "the last record"
        both = (False, True)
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
                ("plan_unmarked", "look_ahead_managed", (True,), ("the receipt's mark of a planned camera",)),
                # Unit 31b. The rink map on the archives of a launch.
                ("status", "rink_map", both, ("the status",)),
                ("claim_left", "rink_map", both, ("claimed",)),
                ("archive_short", "rink_map", both, ("the archive's pictures",)),
                ("says_unavailable", "rink_map", both, ("a map that could be drawn was said unavailable",)),
                ("map_not_drawn", "rink_map", both, ("the map's ground",)),
                ("no_map_lines", "rink_map", both, ("the map's lines",)),
                ("map_everywhere", "rink_map", both, ("the picture changed outside the map",)),
                ("no_players", "rink_map", both, ("no players on a later frame's map",)),
                ("stitched_players", "rink_map", both, ("players on the panorama's map",)),
                ("stranger", "rink_map", both, ("changed in the game",)),
                # A game whose map's file is gone: one line, and no map.
                ("unavailable_silent", "rink_map_unavailable", both, ("what is said of a map that cannot be loaded",)),
                ("unavailable_twice", "rink_map_unavailable", both, ("what is said of a map that cannot be loaded",)),
                ("unavailable_other_words", "rink_map_unavailable", both, (
                    "what is said of a map that cannot be loaded",)),
                ("unavailable_draws", "rink_map_unavailable", both, ("a map's ground where no map is drawn",)),
                # A managed run with the map on its archive.
                ("status", "rink_map_managed", both, ("the finalizer's status",)),
                ("map_not_drawn", "rink_map_managed", both, ("the map's ground",)),
                ("no_players", "rink_map_managed", both, ("no players on a later frame's map",)),
                ("says_unavailable", "rink_map_managed", both, ("the map was unavailable",)),
                ("registers_no_archive", "rink_map_managed", both, ("what was published",)),
                ("archive_short", "rink_map_managed", both, ("the archive's pictures",)),
                ("claim_left", "rink_map_managed", both, ("what the run left",)),
                # A camera framed by the rink map.
                ("framing_unchecked", "rink_framing", both, ("the status of a refused launch",)),
                ("refusal_status", "rink_framing", both, ("the status of a refused launch",)),
                ("refusal_claims", "rink_framing", (False,), ("what a refused launch left",)),
                ("refusal_makes", "rink_framing", both, ("a refused launch made",)),
                ("refusal_touches", "rink_framing", (True,), ("a launch refused before the claim changed the game",)),
                ("refusal_says_more", "rink_framing", (True,), ("the start-up's one line",)),
                ("framing_no_prepared", "rink_framing", both, ("what the play tracker said of the map",)),
                ("framing_no_ready", "rink_framing", both, ("what the play tracker said of the map",)),
                ("framing_no_native", "rink_framing", both, ("the framed and the native cameras",)),
                ("framing_settings", "rink_framing", both, ("the settings framed with",)),
                ("framing_directory", "rink_framing", both, ("the directory the map was read from",)),
                ("no_recording", "rink_framing", both, ("the recording it announced",)),
                ("archive_short", "rink_framing", both, ("the archive's pictures",)),
                ("incomplete", "rink_framing", both, ("rink_framing",)),
                # A framed launch of a game without a usable map.
                ("framing_unchecked", "rink_framing_unmapped", both, ("the status of a refused launch",)),
                ("refusal_status", "rink_framing_unmapped", both, ("the status of a refused launch",)),
                ("refusal_touches", "rink_framing_unmapped", (True,), (
                    "a launch refused before the claim changed the game",)),
                ("refusal_claims", "rink_framing_unmapped", (False,), ("what a refused launch left",)),
                # A detector that passes frames by.
                ("interval_unbounded", "detector_interval", both, ("the status of a refused launch",)),
                ("refusal_says_more", "detector_interval", (True,), ("the start-up's one line",)),
                ("interval_ignored", "detector_interval", both, ("the pairs passed by",)),
                ("interval_loses_tracks", "detector_interval", both, ("the tracks over the pairs passed by",)),
                ("no_recording", "detector_interval", both, ("the recording it announced",)),
                ("incomplete", "detector_interval", both, ("detector_interval",)),
                ("archive_short", "detector_interval", both, ("the archive's pictures",)),
                # An archive at the launcher's own bitrate key.
                ("key_ignored", "bitrate_key", both, ("both archives are opened at the key's number",)),
                ("copys_own_ignored", "bitrate_key", both, (
                    "the copy at its own bitrate and the Program archive at the key",)),
                ("header_flat", "bitrate_key", both, ("the archive's own header states no higher bit rate",)),
                ("encoded_flat", "bitrate_key", both, ("the archives at two keys are encoded the same",)),
                ("encoder_holds", "bitrate_key", both, ("the status of a launch whose key no encoder takes",)),
                ("encoder_status", "bitrate_key", both, ("the status of a launch whose key no encoder takes",)),
                ("encoder_other_words", "bitrate_key", both, ("the words for a key no encoder takes",)),
                ("encoder_leaves_archive", "bitrate_key", both, ("an archive at a key no encoder takes",)),
                ("encoder_claims", "bitrate_key", both, ("what a launch whose key no encoder takes left",)),
                ("container_written", "bitrate_key", both, ("the status of a refused launch",)),
                ("refusal_status", "bitrate_key", both, ("the status of a refused launch",)),
                ("refusal_touches", "bitrate_key", (True,), ("a launch refused before the claim changed the game",)),
                ("archive_short", "bitrate_key", both, ("the archive's pictures",))):
            for application in roles:
                refused(fault, case, application, *named)
        # A framed launch of a game whose map is of another calibration, each program's on a copy of the game
        # of its own: an application that leaves in the game a path the launcher's refusal does not, and one
        # that leaves a path less.
        for fault in ("stale_leaves_more", "stale_leaves_less"):
            refused(fault, "rink_framing_unmapped", True,
                    "the application's refusal left in the game other paths than the launcher's", launcher=True)
        # The launcher beside the one application, for unit 31b's cases: a launcher whose archive or recording
        # is not the application's, and an application whose is not the launcher's.
        for case, named in (("rink_map", "the two programs' archives are not the same"),
                            ("rink_map_managed", "the two programs' published archives are not the same"),
                            ("rink_framing", "the two programs' archives of a framed run are not the same"),
                            ("detector_interval", "the two programs' archives with an interval are not the same"),
                            ("bitrate_key", "the two programs' archives at the key are not the same")):
            refused(None, case, True, named, launcher=True, launcher_fault="other_picture")
        refused(None, "rink_framing", True, "the two programs' recordings of a framed run are not the same",
                launcher=True, launcher_fault="framed_differs")
        refused(None, "bitrate_key", True, "the launcher's archives at the key", launcher=True,
                launcher_fault="key_ignored")
        refused(None, "bitrate_key", True, "the launcher", "the archives at two keys are encoded the same",
                launcher=True, launcher_fault="encoded_flat")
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
    print("every expectation of the %s cases holds against the stand-in" % (
        "settings'" if selected is module.SETTINGS_CASES else "recording"), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
