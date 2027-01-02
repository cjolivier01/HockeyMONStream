"""The exported job's cases on a stand-in program and finalizer, with the real exporter: no GPU and no game.

    AmdJobCaseTest.py --exporter=PATH

AmdJobCases.py is what says, on real hardware, that the script `hstream-job` exports is played by the one
application as the managed run its line is read as, and what each program answers where a job is refused or
stopped. This holds the cases themselves: to a program that does each as each of the two does
(AmdJobStandIn.py), which every case has to accept in both roles, and to the same program, or its finalizer,
doing one thing wrong, which the case named beside each fault has to refuse, for the reason named.

`--exporter=PATH` is `hstream-job`, the exporter itself: every script a case runs here is one it wrote, for the
stand-in as its runner and its finalizer.
"""

import contextlib
from decimal import Decimal
from fractions import Fraction
import importlib.util
import io
import json
import os
from pathlib import Path
import shlex
import shutil
import sys
import tempfile

RATE = Fraction(60000, 1001)
# The stand-in's recording, and its clock: a pair every 2 ms.
RECORDING = {"rate": [RATE.numerator, RATE.denominator], "phase_ns": 2020838, "pairs": 2400, "pace": 0.002}
START = "3"
# What the stand-in's pictures measure at the worst one, in dB, where two of its archives differ in the panel of
# the rink map alone: the two readings of the real pair (MAP_FLOOR of AmdJobCases.py). Panels at one place whose
# last lines say other words; and a panel that one archive has and the other has not, or has elsewhere.
PANELS_WORDS_DB, PANEL_DB = 41.2, 24.2


def cases():
    spec = importlib.util.spec_from_file_location("job_cases", Path(__file__).with_name("AmdJobCases.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def program(directory, name, application, fault=None, mode=None):
    """A launcher for the stand-in in one role, with one fault or none; `mode` makes it the finalizer."""
    told = dict(RECORDING, application=application, fault=fault)
    path = directory / name
    path.write_text("#!/bin/sh\nJOB_STAND_IN={} exec {} -B {} {}\"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdJobStandIn.py"))), (mode + " ") if mode else ""))
    path.chmod(0o755)
    return str(path)


def archive(path, frames):
    """The stand-in's archive is a text: how many pictures it holds, and that it is whole."""
    told = json.loads(Path(path).read_text())
    assert told["frames"] == frames and not told["partial"], ("the archive's pictures", str(path), told, frames)


def compare(one, other, kinds, floor=None):
    """Why the stand-in's archives in two directories are not the same, or nothing: each directory holds one
    of each kind that is named and no other, a text of what it holds. With `floor`, in dB, two archives that
    differ in the panel of the rink map alone are measured instead, and differ where the measure is under it;
    whatever else two archives differ in is a difference with a floor as without one."""
    names = {"program": "program_8k_output", "program-4k": "program_4k_output",
             "program-mobile": "program_mobile_output", "stitched": "stitched_output"}
    differences = []
    for kind in kinds.split(","):
        texts = []
        for directory in (one, other):
            found = sorted(Path(directory).glob("*.mp4"))
            assert len(found) == len(kinds.split(",")), (
                "the archives to compare", [path.name for path in found], kinds)
            named = [path for path in found if names[kind] in path.name]
            assert len(named) == 1, ("the archives to compare", [path.name for path in found], kind)
            texts.append(json.loads(named[0].read_text()))
        keys = [key for key in sorted(set(texts[0]) | set(texts[1])) if texts[0].get(key) != texts[1].get(key)]
        if floor is not None and keys == ["rink_map"]:
            panels = [told["rink_map"] for told in texts]
            measure = PANELS_WORDS_DB if all(panels) and panels[0]["place"] == panels[1]["place"] else PANEL_DB
            if measure < floor:
                differences.append("%s's pictures measure %.1f dB at the worst one, under the %s dB asked"
                                   % (kind, measure, floor))
        else:
            differences += [kind + "'s " + key for key in keys]
    if not differences:
        return None
    return "the stand-in's archives differ: " + ", ".join(differences)


def recording(path):
    """The stand-in's recording is a text: the game, whether it is complete, how it ended, its samples."""
    told = json.loads(Path(path).read_text())
    return told["game"], told["completed"], told["outcome"], told["samples"]


def end(_context, _case):
    """Where the stand-in's recording ends, in seconds: at the end of its last pair."""
    period = Fraction(10**9) / RATE
    return (Decimal(int(RECORDING["phase_ns"] + RECORDING["pairs"] * period)) / 10**9).quantize(Decimal("0.000000001"))


def main(arguments):
    exporter = next((word[len("--exporter="):] for word in arguments if word.startswith("--exporter=")), None)
    if not exporter:
        print(__doc__, file=sys.stderr)
        return 2
    exporter = os.path.abspath(exporter)
    module = cases()
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    # Every program the cases start is given a proxy that is not there.
    for name in ("http_proxy", "https_proxy", "HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY"):
        os.environ[name] = "http://127.0.0.1:9"
    os.environ["no_proxy"] = "127.0.0.1,localhost"
    with tempfile.TemporaryDirectory(prefix="job-case-") as scratch:
        scratch = Path(scratch)
        # A saved game as far as the cases, the exporter and the stand-in read it: settings that save a
        # desktop's job, which each case writes over, the two journals, the locks a saved game has, and
        # artifacts.
        state = scratch / "games" / "twin" / "_hockeymon"
        state.mkdir(parents=True)
        (state / "config.yaml").write_text(
            "game:\n  videos:\n    left:\n      - a.mp4\n    right:\n      - b.mp4\n"
            "hstream_ui:\n  camera_controls:\n    Zoom_In_Aggressiveness: 100\n"
            "  job:\n    arguments:\n      - --enable-sinks=RENDER,ENCODE_PROGRAM_4K_FILE\n      - --show\n"
            "      - --start-time=00:00:01\n    capture_telemetry: true\n"
            "  stitching_calibration:\n    status: complete\n    rink_mask_status: complete\n"
            "    invalidation_id: the-twins-calibration\n"
            "rink:\n  mask_frame:\n    selection: -00:00:01\n  stitched_output_generation: unturned\n"
            "  scoreboard:\n    perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]\n"
            "playback:\n  start_seconds: 1\n")
        for name in (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1", ".manifest.lock",
                     ".hstream-config.lock", ".game-operation.lock", ".hstream-rink.lock", ".hstream-stitch.lock"):
            (state / name).write_bytes(b"")
        for name in ("hm_project.pto", "mapping_0000_x.tif", "seam_file.png", "stitching_canvas_provenance",
                     "stitching_generation_id", "rink_mask_0.png", "s.png"):
            (state / name).write_text(name + "\n")
        (scratch / "games" / "twin" / "a.mp4").write_bytes(b"")
        os.environ["HM_GAME_DIR"] = str(scratch / "games")
        for name in ("HSTREAM_AMD_TEST_MODEL_CACHE", "HSTREAM_AMD_TEST_LOGS", "HSTREAM_JOB_MANIFEST"):
            os.environ.pop(name, None)
        programs = scratch / "programs"
        programs.mkdir()
        count = [0]

        def play(case, application, fault=None, launcher=False, finalizer_fault=None, launcher_fault=None):
            count[0] += 1
            role = "one" if application else "launcher"
            tag = "%s-%s-%d" % (role, fault or finalizer_fault or launcher_fault or "plays", count[0])
            context = module.Context(
                program(programs, tag, application, fault), application, "twin", START, scratch / ("run-%d" % count[0]),
                exporter=exporter, rate=RATE, patience=60, archive=archive, compare=compare, recording=recording,
                end=end,
                launcher=program(programs, tag + "-launcher", False, launcher_fault) if launcher else None,
                finalizer=program(programs, tag + "-finalizer", application, finalizer_fault, "--finalize"))
            module.play_case(context, case)
            return context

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
                       "%s in %s's role: %s refuses it for %s: %s" % (
                           fault or more, role, case, named, said[:600]))
            else:
                expect(False, "%s in %s's role: %s refuses it" % (fault or more, role, case))

        # A program that plays a job as each of the two does is accepted by every case: the launcher, the one
        # application alone, and the one application beside the launcher it is held to.
        for case in module.CASES:
            accepted(case, False, "the launcher's role")
            accepted(case, True, "the one application's role")
            accepted(case, True, "the one application held to the launcher", launcher=True)
        expect(len(module.CASES) == 26, "twenty-six cases")

        both = (False, True)
        status, claim, process = ("the finalizer's status",), ("claimed",), ("a process is left",)
        for fault, case, roles, named in (
                # A job that publishes: what the program does.
                ("status", "second_run", both, status),
                ("claim_left", "capture_off", both, claim),
                ("leaves_a_process", "label", both, process),
                ("archive_short", "archives", both, ("the archive's pictures",)),
                ("no_recording", "moved", both, ("what was published",)),
                ("records_nothing", "label", both, ("the receipt's kind",)),
                ("records_anyway", "capture_off", both, ("the receipt's kind",)),
                ("incomplete_recording", "second_run", both, ("the published recording is not closed complete",)),
                ("fewer_samples", "archives", both, ("the samples",)),
                ("fewer_samples", "bare", both, ("the archive's pictures",)),
                ("stops_short", "bare", both, ("the pairs to the recording's end",)),
                ("artifact", "moved", both, ("an artifact of the calibration changed",)),
                ("stranger", "label", both, ("changed in the game",)),
                # The launcher's answer to the job's flag.
                ("launcher_plays_the_job", "bare", (False,), status),
                ("refusal_other_words", "archives", (False,), ("the program's words",)),
                ("refusal_status", "label", (False,), status),
                ("refusal_succeeds", "moved", (False,), ("the run's record",)),
                ("refusal_claims", "second_run", (False,), claim),
                ("refusal_plays", "capture_off", (False,), ("a refused job played",)),
                ("launcher_plays_the_job", "stitched_only", (False,), ("the program's words",)),
                ("refusal_other_words", "stitched_only", (False,), ("the program's words",)),
                ("refusal_claims", "stitched_only", (False,), claim),
                # The launcher's answer to an archive on the panorama's line, the stitched-only job's control.
                ("launcher_plays_the_panorama", "stitched_only", (False,), status),
                ("panorama_other_words", "stitched_only", (False,), ("the program's words",)),
                ("refusal_other_words", "direct", (False,), ("the launcher's words",)),
                ("refusal_status", "direct", (False,), ("the status of a refused job",)),
                ("refusal_claims", "watch", (False,), claim),
                ("refusal_plays", "prompts", (False,), ("a refused job played",)),
                # The one application's refusals of a job, each before the game is claimed.
                ("application_plays_everything", "direct", (True,), ("the start-up's one line",)),
                ("application_plays_everything", "watch", (True,), ("the start-up's one line",)),
                ("application_plays_everything", "prompts", (True,), ("the start-up's one line",)),
                ("refusal_two_lines", "watch", (True,), ("the start-up's one line",)),
                ("refusal_plays", "direct", (True,), ("the start-up's one line",)),
                ("refusal_status", "prompts", (True,), status),
                ("refusal_status", "direct", (True,), ("the status of a refused job",)),
                ("refusal_succeeds", "watch", (True,), status),
                ("refusal_claims", "direct", (True,), claim),
                ("refusal_writes", "prompts", (True,), ("a refused job changed the game",)),
                ("refusal_writes", "direct", (True,), ("a refused job changed the game",)),
                # A board that would have no corners behind the mask's passes or a turn: the one application
                # refuses the job, in the job's own sentence with nobody to ask and in the managed run's with an
                # operator. A program that plays on by its environment, or refuses in other words, is caught.
                ("plays_a_board_behind", "corners_behind", (True,), ("the start-up's one line",)),
                ("plays_a_board_behind", "board_turned", (True,), ("the start-up's one line",)),
                ("refusal_other_words", "corners_behind", (True,), ("the start-up's one line",)),
                ("refusal_other_words", "board_turned", (True,), ("the start-up's one line",)),
                ("refusal_status", "board_turned", (True,), status),
                ("refusal_writes", "corners_behind", (True,), ("a refused job changed the game",)),
                ("refusal_other_words", "corners_behind", (False,), ("the launcher's words",)),
                # The stitched-only job, which the one application publishes.
                ("refuses_the_stitched_job", "stitched_only", (True,), status),
                ("archive_short", "stitched_only", (True,), ("the archive's pictures",)),
                ("records_anyway", "stitched_only", (True,), ("the receipt's kind",)),
                ("claim_left", "stitched_only", (True,), claim),
                # The same job with the game's rink map on its archive: the launcher's two refusals, and a
                # map the application says it cannot load.
                ("launcher_plays_the_job", "stitched_map", (False,), ("the program's words",)),
                ("launcher_plays_the_panorama", "stitched_map", (False,), status),
                ("refuses_the_stitched_job", "stitched_map", (True,), status),
                ("map_unavailable", "stitched_map", (True,), ("the job says that its rink map is unavailable",)),
                # A game whose scoreboard is in use. Drawn at saved corners: the launcher's answer to the flag.
                # Read with a layout: the readings' timeline, which the application keeps and its run
                # publishes, and the launcher does not and says so.
                ("launcher_plays_the_job", "board_drawn", (False,), status),
                ("launcher_keeps_timeline", "board_read", (False,), ("what was published",)),
                ("launcher_silent_on_timeline", "board_read", (False,),
                 ("the launcher's words for the readings' timeline",)),
                ("no_timeline", "board_read", (True,), ("what was published",)),
                ("timeline_other_lines", "board_read", (True,),
                 ("the timeline's lines are not the run's reading records",)),
                ("timeline_no_first_line", "board_read", (True,), ("the timeline's first line",)),
                # A game whose scoreboard's corners nobody has chosen, answered by the environment a run has.
                # A detached run that opens a page, or saves; prompts disabled that save nothing, or open a
                # page; and with neither: a draft that is not empty, other corners than the operator saved, a
                # second page, and a run that asks nobody.
                ("asks_when_detached", "corners_detached", both, ("the selector's page was opened",)),
                ("saves_when_detached", "corners_detached", both, ("the corners the run left in the game",)),
                ("saves_nothing_unasked", "corners_unasked", both, ("the corners the run left in the game",)),
                ("asks_when_unasked", "corners_unasked", both, ("the selector's page was opened",)),
                ("page_draft_not_empty", "corners_page", both, ("the page's draft",)),
                ("page_saves_other_corners", "corners_page", both, ("the corners the run left in the game",)),
                ("asks_twice", "corners_page", both, ("not announced once",)),
                ("plays_without_asking", "corners_page", both, ("not announced once",)),
                ("silent_reload", "corners_unasked", both, ("what the cropper says of the corners it read back",)),
                ("silent_reload", "corners_page", both, ("what the cropper says of the corners it read back",)),
                ("launcher_plays_the_job", "corners_detached", (False,), status),
                ("refusal_other_words", "corners_unasked", (False,), ("the program's words",)),
                ("refusal_claims", "corners_page", (False,), claim),
                # A game short of its rink mask alone: the mask is made first, in passes of its own. A program
                # that plays without making it, one that also says a solve's stage, one that says the mask
                # complete twice, one that says its stage started again behind its completion, one that
                # says the stage and writes no mask, one that leaves the calibration pending or under
                # another owner, one that replaces a map, one that replaces the seam with the mask, and one
                # whose archive holds a pass's picture; the launcher's answer to the flag; and an
                # application that refuses the job as a game that would be calibrated first.
                ("makes_no_mask", "mask_passes", both, ("the stages the run says of its calibration",)),
                ("solves_too", "mask_passes", both, ("the stages the run says of its calibration",)),
                ("mask_twice", "mask_passes", both, ("the mask's stage is complete once",)),
                ("mask_started_again", "mask_passes", both, ("the mask's stage is complete once, at its end",)),
                ("mask_not_written", "mask_passes", both, ("the game has no rink mask",)),
                ("mask_replaces_the_seam", "mask_passes", both, ("an artifact of the calibration changed",)),
                ("leaves_the_mask_pending", "mask_passes", both, ("the calibration the run left",)),
                ("another_owner", "mask_passes", both, ("the calibration the run left",)),
                ("replaces_the_maps", "mask_passes", both, ("the run replaced the alignment's files",)),
                ("pass_in_the_archive", "mask_passes", both, ("the archive's pictures",)),
                ("launcher_plays_the_job", "mask_passes", (False,), status),
                ("refuses_the_mask_job", "mask_passes", (True,), status),
                # A job that turns the saved output. Program's: a program that does not turn, one that turns
                # and makes no mask, one that says the mask's stage and writes no mask, one that says the
                # mask complete twice or its stage started again behind its completion, one that turns and
                # leaves the settings naming the output they named, one that keeps the corners, one that
                # replaces a map, one that replaces the seam with the mask. The stitched-only job's: one
                # that does not turn, one that leaves the mask, one that leaves the corners, one that
                # leaves the output's name, one that says a stage of a calibration, one that replaces the
                # seam, and the launcher's two answers.
                ("does_not_turn", "turned_program", both, ("the stages the run says of its calibration",)),
                ("makes_no_mask", "turned_program", both, ("the stages the run says of its calibration",)),
                ("mask_not_written", "turned_program", both, ("the game has no rink mask",)),
                ("mask_twice", "turned_program", both, ("the mask's stage is complete once",)),
                ("mask_started_again", "turned_program", both, ("the mask's stage is complete once, at its end",)),
                ("turn_keeps_the_name", "turned_program", both, ("the run did not turn the saved output",)),
                ("turn_keeps_the_corners", "turned_program", both, ("the corners the turn left in the game",)),
                ("replaces_the_maps", "turned_program", both, ("the run replaced the alignment's files",)),
                ("mask_replaces_the_seam", "turned_program", both, ("an artifact of the calibration changed",)),
                ("launcher_plays_the_job", "turned_program", (False,), status),
                ("does_not_turn", "turned_stitched", (True,), ("what the stitched-only job that turns left",)),
                ("turn_keeps_the_mask", "turned_stitched", (True,), ("what the stitched-only job that turns left",)),
                ("turn_keeps_the_corners", "turned_stitched", (True,),
                 ("what the stitched-only job that turns left",)),
                ("turn_keeps_the_name", "turned_stitched", (True,), ("the job did not turn the saved output",)),
                ("panorama_turn_says_a_stage", "turned_stitched", (True,),
                 ("the stitched-only job that turns says a stage of a calibration",)),
                ("artifact", "turned_stitched", (True,), ("an artifact of the calibration changed",)),
                ("launcher_plays_the_job", "turned_stitched", (False,), ("the program's words",)),
                ("launcher_plays_the_panorama", "turned_stitched", (False,), status),
                # THE DESKTOP'S OWN JOBS (unit 30n): the recipe the main window saves, with the window's
                # settings on the job's line. Of a game short of its rink mask: what mask_passes is held to,
                # and an application that refuses the job for the first setting of the window's. At a turn,
                # by the rotation the game's settings name: what the stitched-only job that turns is held to.
                ("makes_no_mask", "desktop_mask_passes", both, ("the stages the run says of its calibration",)),
                ("solves_too", "desktop_mask_passes", both, ("the stages the run says of its calibration",)),
                ("another_owner", "desktop_mask_passes", both, ("the calibration the run left",)),
                ("replaces_the_maps", "desktop_mask_passes", both, ("the run replaced the alignment's files",)),
                ("pass_in_the_archive", "desktop_mask_passes", both, ("the archive's pictures",)),
                ("records_nothing", "desktop_mask_passes", (True,), ("the receipt's kind",)),
                ("refuses_the_desktops_recipe", "desktop_mask_passes", (True,), status),
                ("launcher_plays_the_job", "desktop_mask_passes", (False,), status),
                # The game of the desktop's job at a turn is as the window's Save leaves it: its mask, its still
                # and its corners are gone before the job, and a program that does not turn is known by the
                # record of the rotation the game then holds.
                ("does_not_turn", "desktop_turned", (True,), ("the job left no record of the rotation",)),
                ("turn_keeps_the_name", "desktop_turned", (True,), ("the job left no record of the rotation",)),
                ("panorama_turn_says_a_stage", "desktop_turned", (True,),
                 ("the stitched-only job that turns says a stage of a calibration",)),
                ("refuses_the_desktops_recipe", "desktop_turned", (True,), status),
                ("launcher_plays_the_panorama", "desktop_turned", (False,), status),
                # A job that is stopped: each program's own answer.
                ("launcher_completes", "terminated", (False,), ("the working archive",)),
                ("cancel_keeps_claim", "terminated", (False,), ("the game's claim",)),
                ("cancel_leaves_archive", "terminated", (False,), ("the working archive",)),
                ("application_cancels", "terminated", (True,), ("the game's claim",)),
                ("claim_left", "interrupted", both, ("the game's claim",)),
                ("leaves_a_process", "interrupted", both, process),
        ):
            for application in roles:
                refused(fault, case, application, *named)

        # What the finalizer does wrong.
        for fault, case, roles, named in (
                ("number_off", "second_run", both, ("the published names",)),
                ("label_missing", "label", both, ("the published names",)),
                ("no_sidecar", "archives", both, ("what was published",)),
                ("sidecar_kind", "capture_off", both, ("the sidecar's game and kind",)),
                ("publishes_nothing", "moved", both, ("what was published",)),
                ("receipt_state", "bare", both, ("the receipt's state",)),
                ("receipt_not_required", "label", both, ("the receipt's kind",)),
                ("work_left", "second_run", both, ("the working directory is left",)),
                ("receipt_not_admitted", "stitched_only", (False,), ("the receipt of a run that failed",)),
                ("number_off", "stitched_only", (True,), ("the published names",)),
                ("receipt_not_admitted", "interrupted", both, ("the receipt of a run that failed",)),
                ("records_no_status", "watch", both, ("the run's record",)),
                ("records_no_failure", "prompts", (True,), ("the run's record",)),
                ("records_no_failure", "terminated", (True,), ("the run's record",)),
                ("keeps_the_signal", "interrupted", both, ("the pairs of a run that was stopped",)),
                ("keeps_the_signal", "terminated", both, ("the pairs of a run that was stopped",)),
                ("takes_the_programs_status", "interrupted", both, status),
        ):
            for application in roles:
                refused(None, case, application, *named, finalizer_fault=fault)

        # The one application beside the launcher: what the comparison of the two holds.
        refused("other_pictures", "capture_off", True, "the job's archives are not the launcher's control's",
                launcher=True)
        refused("ignores_the_bitrate_key", "archives", True, "the job's archives are not the launcher's control's",
                launcher=True)
        refused(None, "label", True, "the job's archives are not the launcher's control's", launcher=True,
                launcher_fault="ignores_the_bitrate_key")
        refused("own_detector", "second_run", True, "the application's detector was not the launcher's compiled one",
                launcher=True)
        refused(None, "moved", True, "the finalizer's status", launcher=True, launcher_fault="status")
        refused(None, "bare", True, "claimed", launcher=True, launcher_fault="claim_left")
        refused("other_pictures", "stitched_only", True,
                "the job's archive is not the stitched archive of Program's line", launcher=True)
        refused(None, "stitched_only", True, "the archive's pictures", launcher=True, launcher_fault="archive_short")
        # The stitched-only job with the rink map on, whose pictures are held to a floor and not to being the
        # launcher's: a job that says its map is unavailable; an archive without the map's panel, whichever
        # of the two programs leaves it out, and one with the panel elsewhere, whose pictures are under the
        # floor; and what a floor of the pictures does not excuse, the time of a picture.
        within = ("the job's archive with the rink map is not within the floor of the stitched archive of Program's "
                  "line")
        refused("map_unavailable", "stitched_map", True, "the job says that its rink map is unavailable",
                launcher=True)
        refused("draws_no_map", "stitched_map", True, within, "24.2 dB", launcher=True)
        refused(None, "stitched_map", True, within, "24.2 dB", launcher=True, launcher_fault="draws_no_map")
        refused("map_elsewhere", "stitched_map", True, within, "24.2 dB", launcher=True)
        refused("other_pictures", "stitched_map", True, within, "first_ns", launcher=True)
        # A scoreboard in use, beside the launcher: an archive without the board, whichever program leaves it
        # out; readings that are not the launcher's; and a launcher that keeps a timeline.
        controls = "the job's archives are not the launcher's control's"
        refused("draws_no_board", "board_drawn", True, controls, "board", launcher=True)
        refused(None, "board_drawn", True, controls, "board", launcher=True, launcher_fault="draws_no_board")
        refused("draws_no_board", "board_read", True, controls, "board", launcher=True)
        refused("other_readings", "board_read", True, "the job's reading records are not the launcher's control's",
                launcher=True)
        refused(None, "board_read", True, "what was published", launcher=True,
                launcher_fault="launcher_keeps_timeline")
        refused(None, "board_read", True, "the launcher's words for the readings' timeline", launcher=True,
                launcher_fault="launcher_silent_on_timeline")
        # Corners nobody has chosen, beside the launcher: the control's own answer is held as the job's is,
        # whichever of the two programs does it wrong; and at the page an archive without the board the
        # operator's corners give it.
        left = "the corners the run left in the game"
        refused(None, "corners_detached", True, left, "the control, by the launcher", launcher=True,
                launcher_fault="saves_when_detached")
        refused("saves_when_detached", "corners_detached", True, left, "the job, by the one application",
                launcher=True)
        refused(None, "corners_unasked", True, left, "the control, by the launcher", launcher=True,
                launcher_fault="saves_nothing_unasked")
        refused("saves_nothing_unasked", "corners_unasked", True, left, "the job, by the one application",
                launcher=True)
        refused(None, "corners_page", True, "not announced once", "the control, by the launcher", launcher=True,
                launcher_fault="plays_without_asking")
        refused("plays_without_asking", "corners_page", True, "not announced once",
                "the job, by the one application", launcher=True)
        refused("draws_no_board", "corners_page", True, controls, "board", launcher=True)
        refused(None, "corners_page", True, controls, "board", launcher=True, launcher_fault="draws_no_board")
        # A game short of its rink mask, beside the launcher: the control's own mask is held as the job's
        # is, whichever of the two programs does it wrong.
        stages = "the stages the run says of its calibration"
        refused(None, "mask_passes", True, stages, "the control, by the launcher", launcher=True,
                launcher_fault="makes_no_mask")
        refused("makes_no_mask", "mask_passes", True, stages, "the job, by the one application", launcher=True)
        refused(None, "mask_passes", True, "the calibration the run left", "the control, by the launcher",
                launcher=True, launcher_fault="another_owner")
        refused("replaces_the_maps", "mask_passes", True, "the run replaced the alignment's files",
                "the job, by the one application", launcher=True)
        refused("own_mask", "mask_passes", True, "the job's rink mask is not the launcher's control's", launcher=True)
        refused(None, "mask_passes", True, "the job's rink mask is not the launcher's control's", launcher=True,
                launcher_fault="own_mask")
        # A job that turns, beside the launcher: a program that plays the saved output unturned, whichever of
        # the two; an archive of another rotation than the control's; a program that names another output
        # than the other at the same rotation, whichever of the two; and the launcher's Program line that
        # does not turn, which the stitched-only job's case holds before it puts the saved output back.
        refused(None, "turned_program", True, stages, "the control, by the launcher", launcher=True,
                launcher_fault="does_not_turn")
        refused("does_not_turn", "turned_program", True, stages, "the job, by the one application", launcher=True)
        refused("archive_unturned", "turned_program", True, controls, "rotation", launcher=True)
        other_names = "the runs name other outputs at one rotation"
        refused("names_another_output", "turned_program", True, other_names, launcher=True)
        refused(None, "turned_program", True, other_names, launcher=True, launcher_fault="names_another_output")
        refused(None, "turned_stitched", True, "Program's line by the launcher did not turn the saved output",
                launcher=True, launcher_fault="does_not_turn")
        refused("archive_unturned", "turned_stitched", True,
                "the job's archive is not the stitched archive of Program's line", "rotation", launcher=True)

        # The end of a run's log. The finalizer removes the run's working directory, with the log, when it has
        # published, so a case keeps the log under a second name from the moment it is named. Here the
        # finalizer gives the log what its program printed from its last pair's record on only when the
        # working directory is gone: a case that read the log by its own name would be without the reading
        # records and the launcher's words for the timeline, and would refuse the run.
        accepted("board_read", False, "the launcher's role, the log's end late", finalizer_fault="log_ends_late")
        accepted("board_read", True, "the one application's role, the log's end late",
                 finalizer_fault="log_ends_late")
        accepted("board_read", True, "the one application held to the launcher, the log's end late", launcher=True,
                 finalizer_fault="log_ends_late")

        try:
            module.play_case(module.Context("/no/such/program", False, "twin", START, scratch / "none", rate=RATE),
                             "nothing")
        except AssertionError as error:
            expect("no such case" in str(error), "a case that is none is refused by name: " + str(error))
        else:
            expect(False, "a case that is none is refused")
        # A game whose scoreboard is not switched off is none the cases play: a case says so by its own line,
        # before it exports anything.
        board = scratch / "games" / "board"
        shutil.copytree(scratch / "games" / "twin", board, symlinks=True)
        settings = board / "_hockeymon" / "config.yaml"
        settings.write_text(settings.read_text().replace(
            "[[0, 0], [0, 0], [0, 0], [0, 0]]", "[[10, 10], [90, 10], [90, 50], [10, 50]]"))
        try:
            module.play_case(
                module.Context(program(programs, "board", True), True, "board", START, scratch / "run-board",
                               exporter=exporter, rate=RATE, patience=60, archive=archive, compare=compare,
                               recording=recording, end=end,
                               finalizer=program(programs, "board-finalizer", True, None, "--finalize")),
                "bare")
        except AssertionError as error:
            expect("the cases' game switches its scoreboard off" in str(error),
                   "a game whose scoreboard is in use is refused by the case's own line: " + str(error)[:300])
        else:
            expect(False, "a game whose scoreboard is in use is refused by the cases")

        # A test that is killed leaves no run behind: a run is a session of its own, and ends with the test
        # that made it all the same (AmdProgramLifecycleTest.py, launched_apart). Under a finalizer the
        # program has a group of its own and ends with its finalizer, as hstream-finalize's program does; a
        # finalizer that gives its program no end leaves it.
        left = module.lifecycle().left_by_a_killed_test(
            Path(__file__).with_name("AmdJobCases.py"), "cases.run(args, env, 120)")
        expect(not left, f"a run whose test is killed ends with it: left {left}")

        def left_under(finalizer):
            call = "\n".join([
                "game = os.path.join(scratch, 'game')",
                "os.makedirs(os.path.join(game, '_hockeymon'))",
                "words = ['--game-dir', game, '--run-id', 'killed', '--']",
                "cases.run([%r] + words + args, dict(env, HM_OUTPUT_WORK_DIR=os.path.join(scratch, 'work')), 120)"
                % finalizer])
            return module.lifecycle().left_by_a_killed_test(Path(__file__).with_name("AmdJobCases.py"), call)

        left = left_under(program(programs, "killed-finalizer", False, None, "--finalize"))
        expect(not left, f"a job whose test is killed leaves no program under its finalizer: left {left}")
        left = left_under(program(programs, "killed-outlived", False, "program_outlives_finalizer", "--finalize"))
        expect(len(left) == 1, f"a finalizer that gives its program no end leaves it when its test is killed: {left}")
        print("%d cases played" % count[0], flush=True)

    if failures:
        print("%d FAILED" % len(failures), flush=True)
        return 1
    print("every expectation of the exported job's cases holds against the stand-in", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
