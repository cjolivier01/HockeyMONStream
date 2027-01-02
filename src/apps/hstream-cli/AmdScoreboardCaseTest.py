"""The scoreboard's cases on a stand-in program: no GPU and no recording.

AmdScoreboardCases.py is what says, on real hardware, what a launch does with a scoreboard: for the AMD
launcher, and for the one application in its own role. This holds the cases themselves: to a program that
plays and answers as each of the two does (AmdScoreboardStandIn.py), which every case of a role has to
accept, and to the same program doing one thing wrong, which the case named beside each fault has to refuse,
for the reason named. The board's own camera's eight cases read what a recording shows, which no stand-in
makes: they are written for a device, none of them is played here, and they are held here to being listed for
both roles.
"""

import contextlib
from fractions import Fraction
import io
import json
import os
from pathlib import Path
import shlex
import sys
import tempfile

import AmdScoreboardCases as cases

RATE = Fraction(60000, 1001)
# The stand-in's recording: the first pair a little after the start, and a pair every 3 ms.
RECORDING = {"rate": [RATE.numerator, RATE.denominator], "phase_ns": 2020838, "pace": 0.003}
START = "3"
CANVAS = (1200, 400)
# The operator's long look is a third of a second here, and a run that has stopped answering is known in two.
PACE = cases.Pace(hold=0.3, look=0.05, settle=0.05, wait=0.3, patience=30, stands=0.6)
# The patience of a play that is to run out of it: several times what a program without a fault takes of
# the same case, so that a play is refused for its fault and not for a slow host.
STALLED = cases.Pace(hold=0.3, look=0.05, settle=0.05, wait=0.3, patience=8, stands=0.6)

GAME = """game:
  videos:
    left: [a.mp4]
    right: [b.mp4]
rink:
  scoreboard:
    perspective_polygon: ~
  mask_frame:
    selection: "-00:00:01"
  stitched_output_generation: "twin-output-v1\\nrotation:0\\noutput-size:1200x400\\n"
"""


def pictures(path):
    return json.loads(Path(path).read_text())["frames"]


def shown(path, references):
    """Which reference each picture of a stand-in's archive shows: the one that has the same board there."""
    known = {name: pictures(reference) for name, reference in references.items()}
    states = []
    for index, picture in enumerate(pictures(path)):
        same = [name for name, frames in known.items() if frames[index]["board"] == picture["board"]]
        states.append(same[0] if same else "?")
    return states


def squares(marked, plain):
    """The least difference of the board's squares and the greatest of the others, as a stand-in's archives
    say them: a board that is on every picture of one and on none of the other, and anything drawn elsewhere."""
    pairs = list(zip(pictures(marked), pictures(plain)))
    inside = 255 if all(one["board"] != other["board"] for one, other in pairs) else 0
    outside = 255 if any(one["stray"] or other["stray"] for one, other in pairs) else 0
    return inside, outside


def panel(path):
    drawn = all(picture["panel"] for picture in pictures(path))
    return (1.0, 0.05) if drawn else (0.0, 0.0)


def frame(directory):
    return json.loads((directory / "frame.json").read_text()), (directory / "frame.png").read_bytes()


def whole(path, count):
    assert len(pictures(path)) == count, ("the archive's pictures", str(path), len(pictures(path)), count)
    # A stand-in's archive is whole unless it says that it was not closed.
    assert json.loads(Path(path).read_text()).get("closed", True), ("the archive is not whole", str(path))


READS = cases.Reads(
    lambda path: len(pictures(path)),
    lambda path: (json.loads(Path(path).read_text())["width"], json.loads(Path(path).read_text())["height"]),
    whole, shown, squares, lambda one, other: 0 if pictures(one) == pictures(other) else 255, panel, frame)


def program(directory, name, application, fault=None, proposes=False):
    """A launcher for the stand-in in one role, with one fault or none; its selector proposes corners for a
    game that has none where `proposes`."""
    told = dict(RECORDING, application=application, fault=fault, proposes=proposes)
    path = directory / name
    path.write_text("#!/bin/sh\nSCOREBOARD_STAND_IN={} exec {} -B {} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdScoreboardStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def finalizer(directory, name, fault=None):
    """A launcher for the finalizer's stand-in (AmdPromptStandIn.py --finalize), with one fault or none."""
    path = directory / name
    path.write_text("#!/bin/sh\nFINALIZER_FAULT={} exec {} -B {} --finalize \"$@\"\n".format(
        shlex.quote(fault or ""), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdPromptStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def main():
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    with tempfile.TemporaryDirectory(prefix="scoreboard-case-") as scratch:
        scratch = Path(scratch)
        # A saved game as far as the cases read it: settings with the scoreboard's corners and the stitched
        # output's name, the canvas, a snapshot of that size, an inventory, the two journals, artifacts.
        game = scratch / "games" / "twin"
        state = game / "_hockeymon"
        state.mkdir(parents=True)
        (state / "config.yaml").write_text(GAME)
        (state / "stitching_canvas_provenance").write_text("canvas-width=%d\ncanvas-height=%d\n" % CANVAS)
        (state / "s.png").write_bytes(cases.PNG + (13).to_bytes(4, "big") + b"IHDR" + CANVAS[0].to_bytes(4, "big") +
                                      CANVAS[1].to_bytes(4, "big") + b"twin")
        (state / "manifest.json").write_text("{}\n")
        for name in (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1"):
            (state / name).write_bytes(b"")
        for name in ("hm_project.pto", *cases.MAPPING_FILES, "seam_file.png", "stitching_generation_id",
                     "rink_mask_0.png"):
            (state / name).write_text(name + "\n")
        for name in ("a.mp4", "b.mp4"):
            (game / name).write_bytes(b"")
        os.environ["HM_GAME_DIR"] = str(scratch / "games")
        for name in ("HSTREAM_AMD_TEST_MODEL_CACHE", "HSTREAM_AMD_TEST_LOGS"):
            os.environ.pop(name, None)
        programs = scratch / "programs"
        programs.mkdir()
        count = [0]

        def play(case, application, fault=None, pace=PACE, launcher=False, proposes=False):
            count[0] += 1
            role = "one" if application else "launcher"
            # A fault named `finalizer:WHAT` is the finalizer's, and the program does nothing wrong.
            unpublished = fault.split(":", 1)[1] if fault and fault.startswith("finalizer:") else None
            if unpublished:
                fault = None
            cli = program(programs, "%s-%s-%d" % (role, fault or "plays", count[0]), application, fault, proposes)
            # A launcher beside the one application: the stand-in in the launcher's role, with no fault.
            beside = program(programs, "beside-%d" % count[0], False) if launcher else None
            context = cases.Context(cli, application, "twin", START, scratch / ("run-%d" % count[0]), rate=RATE,
                                    pace=pace, reads=READS, launcher=beside, stand_in=True,
                                    finalizer=finalizer(programs, "finalizer-%d" % count[0], unpublished))
            # What each launch of the play printed is kept (cases.Case.keep), for a case that fails below.
            kept = scratch / ("logs-%d" % count[0])
            kept.mkdir()
            os.environ["HSTREAM_AMD_TEST_LOGS"] = str(kept)
            with contextlib.redirect_stdout(io.StringIO()):
                return cases.play_case(context, case)

        def accepted(case, application, what, fault=None, **more):
            try:
                with contextlib.redirect_stderr(io.StringIO()) as printed:
                    return play(case, application, fault, **more)
            except AssertionError as refused:
                # The runs of the play, each launch's lines: what failed is told by them.
                runs = "".join("\n--- %s\n%s" % (path.name, path.read_text()[-6000:])
                               for path in sorted((scratch / ("logs-%d" % count[0])).glob("*.log")))
                expect(False, "%s: %s is accepted: %s\n%s%s" % (
                    what, case, str(refused)[:800], printed.getvalue()[-1500:], runs))
            return {}

        def refused(fault, case, application, *named, **more):
            """The case refuses the program that has the fault, for what is named."""
            role = "the one application" if application else "the launcher"
            try:
                with contextlib.redirect_stderr(io.StringIO()):
                    play(case, application, fault, **more)
            except AssertionError as error:
                said = str(error)
                expect(all(word in said for word in named),
                       "%s in %s's role: %s refuses it for %s: %s" % (fault, role, case, named, said[:500]))
            else:
                expect(False, "%s in %s's role: %s refuses it" % (fault, role, case))

        # A program that plays and answers as each of the two does is accepted by every case of its role.
        for case in cases.CASES:
            accepted(case, False, "the launcher's role")
        # The games of a new alignment over corners are the launcher's calibrations: the one application's
        # role plays that case with the launcher beside it.
        for case in cases.CASES:
            accepted(case, True, "the one application's role", launcher=case == "alignment_over_corners")
        expect(len(cases.CASES) == 50 and cases.CAMERA_CASES == [
            "camera_drawn", "camera_read", "camera_stop", "camera_pause", "camera_seek", "camera_refused",
            "camera_second", "camera_layout"], "fifty cases, and the camera's eight")
        expect(cases.cases_of(True) == cases.CASES + cases.CAMERA_CASES == cases.cases_of(False),
               "either program plays the camera's eight where no case is named")
        expect(cases.ANSWERS["launcher"]["camera_stop"] == "drains" and cases.ANSWERS["one"]["camera_stop"] == "unheld",
               "what each program does with the pairs under way at a Stop of a camera's run")
        # Beside the one application the launcher plays the same line, and the two are compared.
        found = accepted("forms_discard", True, "the one application with a launcher beside it", launcher=True)
        expect(found.get("control") is True, "forms_discard with a launcher beside it compares the two")
        found = accepted("graphic_archive", True, "the one application with a launcher beside it", launcher=True)
        expect(found.get("apart") == 0, "graphic_archive with a launcher beside it compares the two")
        # What each role's cases say they found, where a role's answer shows in it.
        expect(accepted("request_at_launch", False, "the launcher").get("pages") == 2 and
               accepted("request_at_launch", True, "the one application").get("pages") in (1, 2),
               "a request at the launch: the launcher's two pages, the stand-in application's one or two")
        # The application reads its input once its pipeline plays: a request is the selection that is open
        # while the first picture's page stands, and a second page behind that page's answer. Which of the two
        # a play is goes by when the reader has the input, so the row takes what the case takes, a late reader's
        # play too.
        expect(accepted("request_at_launch", True, "the one application whose reader has its input late",
                        fault="slow_reader").get("pages") in (1, 2),
               "a request at the launch that the stand-in application's reader has late: one page or two")
        # The launcher reads its input before its first picture, so its stand-in waits for an input its case
        # writes at the launch (cases.INPUT_AT_LAUNCH), however late its reader has it: two pages still.
        expect(accepted("request_at_launch", False, "the launcher whose reader has its input late",
                        fault="slow_reader").get("pages") == 2,
               "a request at the launch that the stand-in's reader has half a second late is the launcher's first")
        # The stitched archive alone behind a calibration, and the page in a managed run, by role.
        told = accepted("calibration_archive", False, "the launcher")
        expect(told.get("pages") == 3 and told.get("stitched") == "refused" and "managed" not in told,
               "calibration_archive by the launcher: three pages, the stitched archive alone refused, and no "
               "managed run: %s" % told)
        told = accepted("calibration_archive", True, "the one application")
        expect(told.get("pages") == 4 and "stitched" not in told and told.get("managed") == "refused" and
               told.get("managed_new") == "refused",
               "calibration_archive by the one application: four pages, and the two managed runs' lines refused: %s"
               % told)
        # The page behind a turn: two pages by either program, and a managed run's line refused by the
        # application where the launch writes an archive and has no preview.
        for case in ("turn_page", "turn_page_preview", "turn_page_preview_archive", "turn_page_archive"):
            archived = case == "turn_page_archive"
            told = accepted(case, False, "the launcher")
            expect(told.get("pages") == 2 and "managed" not in told and
                   told.get("frames") == {"turned": 15, "again": 15},
                   "%s by the launcher: two pages, 15 pairs a launch, and no managed run: %s" % (case, told))
            told = accepted(case, True, "the one application")
            expect(told.get("pages") == 2 and (told.get("managed") == "refused") == archived and
                   told.get("frames") == {"turned": 15, "again": 15} and told.get("proposed") == [False, False],
                   "%s by the one application: two pages, 15 pairs a launch, no suggestion, and a managed run's "
                   "line refused where it writes an archive and has no preview: %s" % (case, told))
            # A selector that has its model proposes corners on the turned picture: each page's draft is its
            # suggestion, and what is saved is the operator's.
            for application in (False, True):
                told = accepted(case, application, "a program whose selector proposes", proposes=True)
                expect(told.get("proposed") == [True, True],
                       "%s with a selector that proposes, by %s: both drafts are suggestions: %s" % (
                           case, "the one application" if application else "the launcher", told))
        # The page behind a turn in a managed run under a preview beside an archive, through the finalizer:
        # played by either program, one page, and the archive published with a picture for each pair; and with
        # a selector that proposes, the page's draft is its suggestion.
        for application in (False, True):
            role = "the one application" if application else "the launcher"
            told = accepted("turn_page_managed", application, "a turn's page in a managed run")
            expect(told.get("managed") == "played" and told.get("pages") == 1 and told.get("frames") == 15 and
                   told.get("proposed") == [False] and
                   told.get("published") == ["twin-program_8k_output-with-audio-1.mp4",
                                             "twin-program_8k_output-with-audio-1.mp4.hstream-archive.json"],
                   "turn_page_managed by %s: one page, 15 pairs, no suggestion, the archive and its sidecar "
                   "published: %s" % (role, told))
            told = accepted("turn_page_managed", application, "a managed run whose selector proposes", proposes=True)
            expect(told.get("proposed") == [True],
                   "turn_page_managed with a selector that proposes, by %s: the draft is a suggestion: %s" % (
                       role, told))
        # A new alignment over four real corners: five launches that ask by the launcher; by the one
        # application four that ask and the one its start-up refuses, of a game with none of its mapping files
        # left whose alignment the line's own graph would make. Its games are the launcher's calibrations.
        told = accepted("alignment_over_corners", False, "the launcher")
        expect(told.get("pages") == 5 and told.get("none_left") == "asks" and told.get("frames") == dict.fromkeys(
            ("passes", "one_map", "forced", "pending", "none_left"), 15),
            "alignment_over_corners by the launcher: five pages, 15 pairs a launch: %s" % told)
        told = accepted("alignment_over_corners", True, "the one application with the launcher beside it",
                        launcher=True)
        expect(told.get("pages") == 4 and told.get("none_left") == "refused" and told.get("frames") == dict.fromkeys(
            ("passes", "one_map", "forced", "pending"), 15),
            "alignment_over_corners by the one application: four pages, 15 pairs a launch, and the launch over "
            "corners its cropper would be handed refused: %s" % told)
        try:
            play("alignment_over_corners", True)
        except AssertionError as error:
            expect("needs the launcher beside it" in str(error),
                   "alignment_over_corners by the one application alone says what it needs: %s" % error)
        else:
            expect(False, "alignment_over_corners by the one application alone is refused")
        # The launcher's first pair may stand ahead of its restart's record; the application's may not.
        accepted("layout_turned", False, "the launcher whose first pair stands ahead of its restart's record",
                 fault="pair_before_restart")
        # A turned panorama's pause under its monitor: a description alone by either role, in the shared
        # library's words for corners that are not the frame's output's.
        for application, who in ((False, "the launcher"), (True, "the one application")):
            told = accepted("layout_turned", application, who).get("monitor", {})
            expect(told.get("kept") == ["frame.json"] and told.get("error") == cases.OTHER_OUTPUT,
                   "layout_turned by %s: a turned panorama's pause keeps a description alone: %s" % (who, told))
        refusal = accepted("reselect_setting", False, "the launcher").get("answer", "")
        taken = accepted("reselect_setting", True, "the one application").get("answer", "")
        expect(refusal.startswith("runtime command failed") and taken.startswith("runtime property"),
               "a setting while the page is open: refused by the launcher, taken by the application once the page "
               "is answered")

        stopped = "the run stopped answering at step"
        for fault, case, application, named in (
                # A scoreboard in use on a line.
                ("no_board", "saved_archive", False, ("the board's squares and the others",)),
                ("no_board", "saved_archive", True, ("the board's squares and the others",)),
                ("board_elsewhere", "saved_archive", True, ("the board's squares and the others",)),
                ("stale_played", "saved_archive", False, ("the status",)),
                ("zeros_other_way", "saved_archive", False, ("an overlay's zeros draw a board",)),
                ("zeros_other_way", "saved_archive", True, ("an overlay's zeros over the game's corners",)),
                ("scale_other_way", "hidden_scale", False, ("the status",)),
                ("scale_other_way", "hidden_scale", True, ("the status",)),
                ("scale_unsaid", "hidden_scale", True, ("the words",)),
                ("scale_writes", "hidden_scale", True, ("the settings were written",)),
                ("claim_left", "hidden_scale", True, ("claimed",)),
                ("no_readings", "forms_discard", False, ("the readings of half a second",)),
                ("no_readings", "forms_discard", True, ("the readings of half a second",)),
                ("timeline_other_way", "forms_discard", True, ("the timeline's line",)),
                ("timeline_other_way", "forms_discard", False, ("a timeline",)),
                ("timeline_short", "forms_discard", True, ("the timeline is not the run's readings",)),
                ("no_readings", "forms_preview", True, ("no reading beside a preview",)),
                ("no_board", "forms_preview", False, ("the board beside a preview",)),
                ("no_board", "forms_preview", True, ("the board beside a preview",)),
                ("no_panel", "graphic_archive", False, ("the graphic's panel and its lettering",)),
                ("no_panel", "graphic_archive", True, ("the graphic's panel and its lettering",)),
                ("no_board", "graphic_archive", True, ("the graphic's panel and its lettering",)),
                ("panorama_reads", "panorama_layout", False, ("a stitched playback said a reading",)),
                ("panorama_reads", "panorama_layout", True, ("a stitched playback said a reading",)),
                # The selector at the first picture and on request.
                ("unattended_saves_nothing", "select_unattended", False, ("the zeros were not saved",)),
                ("unattended_saves_nothing", "select_unattended", True, ("the zeros were not saved",)),
                ("cancel_saves", "select_request", False, ("a cancelled selection saved",)),
                ("cancel_saves", "select_request", True, ("a cancelled selection saved",)),
                ("no_commit_record", "select_request", True, (stopped,)),
                ("commit_other_output", "select_request", False, ("the committed record does not name",)),
                ("commit_other_output", "select_request", True, ("the committed record does not name",)),
                ("no_board", "select_request", True, ("the boards the archive shows",)),
                ("pairs_before_page", "select_first", False, ("pairs were completed before the operator",)),
                ("pairs_before_page", "select_first", True, ("pairs were completed before the operator",)),
                ("no_snapshot", "select_first", True, ("the page's picture",)),
                ("draft_outside", "select_first", False, ("the page's proposal",)),
                ("end_runs_out", "select_first", True, ("the status",)),
                ("capture_other_pair", "reselect_capture", False, ("the capture is not of the last pair",)),
                ("capture_other_pair", "reselect_capture", True, ("the capture is not of the last pair",)),
                ("pairs_while_open", "reselect_capture", True, ("a pair was completed while the page stood open",)),
                ("pairs_while_open", "reselect_open", False, ("a pair was completed while the page stood",)),
                ("pairs_while_open", "reselect_open", True, ("a pair was completed while the page stood",)),
                ("setting_other_way", "reselect_setting", True, ("answered while the page stood open",)),
                ("setting_taken_open", "reselect_setting", True, ("answered while the page stood open",)),
                ("position_ignored", "reselect_replace", False, ("the boards the archive shows",)),
                ("position_ignored", "reselect_replace", True, ("the boards the archive shows",)),
                ("no_commit_record", "reselect_replace", False, (stopped,)),
                ("commit_other_output", "reselect_replace", True, ("the committed record does not name",)),
                ("request_twice_answered", "second_request", False, ("the two requests' answers",)),
                ("request_twice_answered", "second_request", True, ("the two requests' answers",)),
                ("stop_drops_pair", "stop_at_first", False, ("the pair that waited for the operator",)),
                ("stop_drops_pair", "stop_first_archive", False, ("the pair that waited for the operator",)),
                ("commands_behind_page", "stop_first_archive", True, ("reads its commands before the page",)),
                ("claim_left", "stop_first_archive", True, ("claimed",)),
                ("status", "stop_first_archive", False, ("the status",)),
                ("stop_drops_pair", "stop_page_archive", False, ("the pair that waited for the operator",)),
                ("stop_drops_pair", "stop_page_archive", True, ("the pair that waited for the operator",)),
                ("status", "stop_page_archive", True, ("the status",)),
                ("end_runs_out", "wait_at_end", False, ("the status",)),
                ("end_runs_out", "wait_at_end", True, ("the status",)),
                # A Save the selector refuses because the game changed under its page: a selection that was
                # not made. The run plays on; one whose cropper fails with the selector's sentence, as either
                # program's did before, ends with its status.
                ("save_taken_stale", "save_refused", False, ("the page took corners for a snapshot that changed",)),
                ("save_taken_stale", "save_refused", True, ("the page took corners for a snapshot that changed",)),
                ("save_taken_stale", "save_refused_archive", False,
                 ("the page took corners for a snapshot that changed",)),
                ("save_taken_stale", "save_refused_archive", True,
                 ("the page took corners for a snapshot that changed",)),
                ("refusal_ends_run", "save_refused", False, ("the status",)),
                ("refusal_ends_run", "save_refused", True, ("the status",)),
                ("refusal_ends_run", "save_refused_archive", False, ("the status",)),
                ("refusal_ends_run", "save_refused_archive", True, ("the status",)),
                ("refusal_unsaid", "save_refused", False, ("did not say once that the selection was not saved",)),
                ("refusal_unsaid", "save_refused", True, ("did not say once that the selection was not saved",)),
                ("refusal_unsaid", "save_refused_archive", False,
                 ("did not say once that the selection was not saved",)),
                ("refusal_unsaid", "save_refused_archive", True,
                 ("did not say once that the selection was not saved",)),
                # What else the run behind a refused Save is held to: it says that it keeps its selection
                # behind why, its cropper says no failure, nothing is read back as a selection, and the page
                # is not asked for again.
                ("refusal_cancel_first", "save_refused", False,
                 ("the cropper did not go on behind the refusal as behind a Cancel",)),
                ("refusal_cancel_first", "save_refused", True,
                 ("the cropper did not go on behind the refusal as behind a Cancel",)),
                ("refusal_says_failure", "save_refused", False, ("the cropper failed with the selector's sentence",)),
                ("refusal_says_failure", "save_refused", True, ("the cropper failed with the selector's sentence",)),
                ("refusal_reads_back", "save_refused", False, ("a refused Save was read back as a selection",)),
                ("refusal_reads_back", "save_refused", True, ("a refused Save was read back as a selection",)),
                ("refusal_asks_again", "save_refused", False,
                 ("a selection that was not saved was asked for again",)),
                ("refusal_asks_again", "save_refused", True,
                 ("a selection that was not saved was asked for again",)),
                # The archive such a run goes on writing: it is there, holds a picture for each pair, shows a
                # board on none of them, and is whole.
                ("refused_no_archive", "save_refused_archive", False,
                 ("no archive of a run that played on behind a refused Save",)),
                ("refused_no_archive", "save_refused_archive", True,
                 ("no archive of a run that played on behind a refused Save",)),
                ("refused_archive_short", "save_refused_archive", False,
                 ("the archive's pictures and the run's pairs",)),
                ("refused_archive_short", "save_refused_archive", True,
                 ("the archive's pictures and the run's pairs",)),
                ("refused_draws_board", "save_refused_archive", False, ("a board behind a Save that was refused",)),
                ("refused_draws_board", "save_refused_archive", True, ("a board behind a Save that was refused",)),
                ("refused_archive_open", "save_refused_archive", False, ("the archive is not whole",)),
                ("refused_archive_open", "save_refused_archive", True, ("the archive is not whole",)),
                ("claim_left", "save_refused_archive", True, ("claimed",)),
                ("request_twice_answered", "request_at_launch", True, ("the request's answer",)),
                ("late_input", "request_at_launch", False, ("a request before the first picture",)),
                ("first_picture_plays", "refused_first_picture", False, ("the status",)),
                ("first_picture_plays", "refused_first_picture", True, ("the status",)),
                ("refused_writes", "refused_first_picture", True, ("refused before the claim changed its game",)),
                # A first picture's page under a preview.
                ("pairs_before_page", "select_first_preview", False, ("pairs were completed before the operator",)),
                ("pairs_before_page", "select_first_preview", True, ("pairs were completed before the operator",)),
                ("ready_before_page", "select_first_preview", False, (stopped,)),
                ("ready_before_page", "select_first_preview", True, (stopped,)),
                ("commit_other_output", "select_first_preview", True, ("the committed record does not name",)),
                # The page behind a calibration.
                ("restart_late", "after_calibration", False, ("the restart was not acknowledged",)),
                ("restart_late", "after_calibration", True, ("the restart was not acknowledged",)),
                ("corners_kept_forced", "after_calibration", False, (stopped,)),
                ("corners_kept_forced", "after_calibration", True, (stopped,)),
                # The page where the line's own graph calibrates.
                ("restart_late", "own_graph", False, ("the restart was not acknowledged",)),
                ("restart_late", "own_graph", True, ("the restart was not acknowledged",)),
                ("page_twice", "own_graph", False, ("the pages announced",)),
                ("page_twice", "own_graph", True, ("the pages announced",)),
                ("page_in_retiring", "own_graph", True, ("the restart was not acknowledged",)),
                ("remade_other_way", "own_graph", False, ("the lines of a graph that is made again",)),
                ("remade_other_way", "own_graph", True, ("the lines of a graph that is made again",)),
                ("remade_backwards", "own_graph", True, ("the lines of a graph that is made again",)),
                ("completion_ignored", "own_graph", False, ("the restart was not acknowledged",)),
                ("completion_ignored", "own_graph", True, ("the restart was not acknowledged",)),
                ("completion_other_way", "own_graph", False, ("the stages",)),
                ("completion_other_way", "own_graph", True, ("the stages",)),
                # The page in a graph the application keeps.
                ("commit_other_output", "own_graph", False, ("the committed record does not name",)),
                ("no_commit_record", "own_graph", True, ("expected one committed record",)),
                ("pairs_before_page", "own_graph", False, ("a pair was completed before the page",)),
                ("remade_late", "own_graph", True, ("where the graph is made again",)),
                ("save_elsewhere", "own_graph", False, ("the corners saved",)),
                ("restart_other_way", "own_graph", False, ("the restart's records",)),
                ("restart_other_way", "own_graph", True, ("the restart's records",)),
                ("completion_new_output", "own_graph", False, ("a completion asked changed the stitched output",)),
                ("restart_late", "kept_graph", False, ("the restart was not acknowledged",)),
                ("save_elsewhere", "kept_graph", True, ("the corners saved",)),
                ("restart_late", "kept_graph", True, ("the restart was not acknowledged",)),
                ("page_twice", "kept_graph", True, ("the pages announced",)),
                ("kept_remade", "kept_graph", True, ("the lines of a graph that is made again",)),
                ("kept_other_way", "kept_graph", False, ("a record of a graph that is kept",)),
                ("kept_other_way", "kept_graph", True, ("the record of a graph that is kept",)),
                # The page behind a calibration under a preview, alone and beside an archive.
                ("ready_under_page", "calibration_preview", False,
                 ("a first picture was shown before the page was answered",)),
                ("ready_under_page", "calibration_preview", True,
                 ("a first picture was shown before the page was answered",)),
                ("ready_under_page", "calibration_preview_archive", True,
                 ("a first picture was shown before the page was answered",)),
                ("ready_under_page", "select_first_preview", False, (stopped,)),
                ("ready_under_page", "select_first_preview", True, (stopped,)),
                ("commit_other_output", "calibration_preview", True, ("the committed record does not name",)),
                ("pairs_before_page", "calibration_preview", True, ("a pair was completed before the page",)),
                ("completion_new_output", "calibration_preview", True,
                 ("a completion asked changed the stitched output",)),
                ("archive_twice", "calibration_preview_archive", False, ("the archives written",)),
                ("archive_twice", "calibration_preview_archive", True, ("the archives written",)),
                ("archive_twice", "calibration_archive", False, ("the archives written",)),
                ("archive_twice", "calibration_archive", True, ("the archives written",)),
                ("pairs_before_page", "calibration_archive", True, ("a pair was completed before the page",)),
                ("no_board", "calibration_archive", False, ("the board behind a calibration",)),
                ("no_board", "calibration_archive", True, ("the board behind a calibration",)),
                ("restart_late", "calibration_archive", True, ("the restart was not acknowledged",)),
                ("stitched_unwritten", "calibration_archive", True, ("the archives written",)),
                ("restart_late", "calibration_preview", False, ("the restart was not acknowledged",)),
                ("restart_late", "calibration_preview", True, ("the restart was not acknowledged",)),
                ("ready_before_page", "calibration_preview", False, ("a first picture was shown before the page",)),
                ("ready_before_page", "calibration_preview", True, ("a first picture was shown before the page",)),
                ("ready_before_page", "calibration_preview_paced", False,
                 ("a first picture was shown before the page",)),
                ("ready_before_page", "calibration_preview_paced", True,
                 ("a first picture was shown before the page",)),
                ("pairs_before_page", "calibration_preview_paced", True, ("a pair was completed before the page",)),
                ("retiring_shown", "calibration_preview", True, ("the channels that said a first picture",)),
                ("remade_other_way", "calibration_preview", False, ("the lines of a graph that is made again",)),
                ("remade_other_way", "calibration_preview", True, ("the lines of a graph that is made again",)),
                ("page_twice", "calibration_preview_archive", False, ("the pages announced",)),
                ("retiring_archived", "calibration_preview_archive", True,
                 ("the archive's pictures and the run's pairs",)),
                ("runner_unheard", "calibration_preview_archive", False, ("the board behind a calibration",)),
                ("no_board", "calibration_preview_archive", False, ("the board behind a calibration",)),
                ("no_board", "calibration_preview_archive", True, ("the board behind a calibration",)),
                ("completion_ignored", "calibration_preview_archive", True, ("the restart was not acknowledged",)),
                # The picture a paused run keeps.
                ("no_frame", "layout_discard", False, ("no picture was kept",)),
                ("no_frame", "layout_preview", True, ("no picture was kept",)),
                ("frame_short", "layout_archive", True, ("the picture's pixels",)),
                ("frame_short", "layout_preview_archive", False, ("the picture's pixels",)),
                ("layout_ignored", "layout_preview_discard", True, (stopped,)),
                ("tones_board", "layout_panorama", True, ("the board under an exposure",)),
                ("tones_board", "layout_panorama_preview", False, ("the board under an exposure",)),
                ("no_frame", "layout_panorama", True, ("no picture was kept",)),
                ("no_frame", "layout_panorama_preview", False, ("no picture was kept",)),
                ("tones_board", "panorama_layout", False, ("the board under an exposure",)),
                ("tones_board", "panorama_layout", True, ("the board under an exposure",)),
                # A pause on a line that calibrates.
                ("pause_solve_other_way", "layout_calibration", False, ("is prepared behind the calibration",)),
                ("pause_solve_other_way", "layout_calibration", True, ("is prepared at once",)),
                ("pause_words_other", "layout_calibration", False, ("what a pause during a solve keeps",)),
                ("pause_words_other", "layout_calibration", True, ("what a pause during a solve keeps",)),
                ("no_frame", "layout_calibration", False, ("no picture was kept",)),
                ("frame_short", "layout_calibration", True, ("the picture's pixels",)),
                ("remade_other_way", "layout_calibration", True, ("the lines of a graph that is made again",)),
                ("completion_other_way", "layout_calibration", False, ("the stages of a completion",)),
                # The layout's variable on a launch that turns the saved output.
                ("turn_keeps_corners", "layout_turned", False, ("what a pause behind a turn keeps",)),
                ("turn_keeps_corners", "layout_turned", True, ("what a pause behind a turn keeps",)),
                ("turn_refused", "layout_turned", True, ("the status",)),
                ("panorama_turn_other_way", "layout_turned", False,
                 ("the corners the panorama's line at a rotation left",)),
                ("panorama_turn_other_way", "layout_turned", True,
                 ("the corners the panorama's line at a rotation left",)),
                ("pause_words_other", "layout_turned", True, ("what a pause behind a turn keeps",)),
                ("pair_before_restart", "layout_turned", True, ("the pairs ahead of the restart's record",)),
                # A managed run's line of a new game: the application refuses it for the game's missing state.
                ("managed_new_played", "calibration_archive", True, ("the words",)),
                # A refusal is held by its status and its words, not by what then fails to come.
                ("managed_refused_otherwise", "calibration_archive", True, ("the words",)),
                ("managed_refused_otherwise", "calibration_preview_archive", True, ("the words",)),
                ("stitched_refused_otherwise", "calibration_archive", False, ("the status",)),
                # What a refused managed line leaves behind: the game as it was.
                ("managed_refusal_writes", "calibration_archive", True, ("a refused managed run changed the game",)),
                # A turn names another stitched output, and leaves the game no corners.
                ("turn_keeps_output", "layout_turned", True, ("the line did not turn the saved output",)),
                ("turn_keeps_output", "layout_turned", False, ("the line did not turn the saved output",)),
                ("turn_restores_corners", "layout_turned", True, ("the corners the turn left in the game",)),
                ("turn_restores_corners", "layout_turned", False, ("the corners the turn left in the game",)),
                # A page that is answered at a person's pace: the run waits, and no pair comes meanwhile.
                ("end_runs_out", "page_held_archive", True, ("the status",)),
                ("end_runs_out", "page_held_archive", False, ("the status",)),
                # Pairs that come while the page stands: the case refuses them, or the run they end.
                ("pairs_while_open", "page_held_archive", True, ("page_held_archive",)),
                # The variable on a turn under the stitched monitor: a description alone by either program,
                # in the shared library's words for corners that are not the frame's output's.
                ("monitor_keeps_picture", "layout_turned", True, ("what a pause of a turned panorama keeps",)),
                ("monitor_keeps_picture", "layout_turned", False, ("what a pause of a turned panorama keeps",)),
                ("monitor_says_cropper", "layout_turned", False,
                 ("the description of a turned panorama's pause",)),
                ("monitor_says_cropper", "layout_turned", True,
                 ("the description of a turned panorama's pause",)),
                # The page behind a turn of the saved output.
                ("turn_old_picture", "turn_page", False,
                 ("the page shows a picture of an output the game had before",)),
                ("turn_old_picture", "turn_page_preview", True,
                 ("the page shows a picture of an output the game had before",)),
                ("turn_page_refused", "turn_page_preview", True, ("the status",)),
                ("turn_page_refused", "turn_page_preview_archive", True, ("the status",)),
                ("turn_page_refused", "turn_page_archive", True, ("the words",)),
                # The page behind a turn in a managed run under a preview beside an archive, through the
                # finalizer: a program that refuses the line, in either role, a page on the output the game
                # had before, and a finalizer that does not publish the run as the case reads one.
                ("managed_turn_refused", "turn_page_managed", True, ("the status",)),
                ("managed_turn_refused", "turn_page_managed", False, ("the status",)),
                ("turn_old_picture", "turn_page_managed", True,
                 ("the page shows the picture of the output the game had before",)),
                ("turn_old_picture", "turn_page_managed", False,
                 ("the page shows the picture of the output the game had before",)),
                ("finalizer:receipt_open", "turn_page_managed", True, ("the run's receipt",)),
                ("finalizer:work_left", "turn_page_managed", False, ("the run's working directory is left",)),
                ("finalizer:publishes_nothing", "turn_page_managed", True, ("the archives published",)),
                ("finalizer:game_debris", "turn_page_managed", False, ("what the game's directory gained",)),
                ("remade_other_way", "turn_page", True, ("the lines of a graph that is made again",)),
                ("remade_other_way", "turn_page_archive", False, ("the lines of a graph that is made again",)),
                ("pairs_before_page", "turn_page_preview", True, ("a pair was completed before the page",)),
                ("no_board", "turn_page_archive", False, ("the board behind a turn",)),
                ("no_board", "turn_page_preview_archive", True, ("the board behind a turn",)),
                ("archive_twice", "turn_page_archive", True, ("the archives written",)),
                ("restart_late", "turn_page", True, ("the restart was not acknowledged",)),
                # A turn that keeps the corners of the output it left asks nobody: the case's operator is never
                # asked, and the run plays to its limit with its one step not taken.
                ("turn_keeps_corners", "turn_page", False, (stopped,)),
                ("draft_of_old_output", "turn_page", True, ("the draft holds the corners of the output the run left",)),
                ("draft_of_old_output", "turn_page_archive", False,
                 ("the draft holds the corners of the output the run left",)),
                # A turn with nobody to ask: the zeros behind prompts disabled, nothing behind a detached run.
                ("turn_keeps_corners", "turn_unattended", True, ("the corners the launch left",)),
                ("turn_keeps_corners", "turn_unattended", False, ("the corners the launch left",)),
                ("unattended_saves_nothing", "turn_unattended", False, ("the corners the launch left",)),
                ("turn_keeps_corners", "turn_page_archive", True, (stopped,)),
                # What every launch is held to.
                ("claim_left", "forms_discard", True, ("claimed",)),
                ("claim_left", "select_declined", False, ("claimed",)),
                ("leaves_a_process", "detached", False, ("a process is left",)),
                ("leaves_a_process", "second_request", True, ("a process is left",)),
                ("status", "panorama_layout", True, ("the status", "3")),
                ("status", "reselect_open", False, ("the status", "3")),
                ("miopen_error", "detached", True, ("MIOpen could not keep its kernels",)),
                ("error_line", "forms_discard", False, ("an error",)),
                ("gap", "second_request", False, ("the pairs do not count from nought",)),
                ("gap", "forms_preview", True, ("the pairs do not count from nought",)),
                ("wrong_last_record", "reselect_setting", False, ("the last record",)),
                ("wrong_last_record", "layout_discard", True, ("the last record",)),
                # A run that stands paused behind its page, once the pause is resumed and the page answered:
                # its limit's watch ends it short of its pairs.
                ("pause_page_stands", "layout_pause_page", False, ("a run that plays on behind its pause",)),
                ("pause_page_stands", "layout_pause_page", True, ("a run that plays on behind its pause",))):
            refused(fault, case, application, *named)
        # A new alignment over four real corners, the one application's role with the launcher beside it. An
        # application that plays the launch its start-up refuses (its cropper handed the corners of the output
        # it replaces, nobody asked), one that refuses it for another reason than its own, one that refuses
        # the three its configurator cleans for, and one that
        # writes the game before it refuses; a solve that keeps the corners or the output's name; a game that
        # lacks a mapping file, or whose calibration is pending, played as it stands; and a launcher that
        # refuses as the application does.
        for fault, application, named in (
                ("handed_played", True, ("the status",)),
                ("handed_other_reason", True, ("the refusal's reason for the solve",)),
                ("retiring_refused", True, ("the status",)),
                ("refused_writes", True, ("a refused launch changed the game",)),
                ("corners_kept_forced", True, (stopped,)),
                ("corners_kept_forced", False, (stopped,)),
                ("solve_keeps_output", True, ("the new alignment left the stitched output its name",)),
                ("solve_keeps_output", False, ("the new alignment left the stitched output its name",)),
                ("missing_map_played", True, (stopped,)),
                ("pending_played", True, (stopped,)),
                ("pending_played", False, (stopped,)),
                ("handed_other_way", False, ("the status",))):
            refused(fault, "alignment_over_corners", application, *named, launcher=application)
        # A selector that proposes corners and does not say so in the page's word for its draft: the case
        # holds the draft and that word together, behind a turn as at any page without saved corners.
        refused("suggestion_unsaid", "turn_page", True, "the draft and the page's word for it", proposes=True)
        refused("suggestion_unsaid", "turn_page_managed", False, "the draft and the page's word for it",
                proposes=True)
        # A program that has stopped answering, or that asks an operator nobody stands in for, does not end:
        # the case gives it its patience, here eight seconds, and refuses it.
        stalled = (
            ("unattended_asks", "select_unattended", False), ("unattended_asks", "select_unattended", True),
            ("declined_asks_again", "select_declined", True), ("capture_late", "reselect_capture", False),
            ("capture_late", "reselect_capture", True), ("seek_taken", "reselect_open", False),
            ("seek_taken", "reselect_open", True), ("setting_other_way", "reselect_setting", False),
            ("second_page", "second_request", False), ("second_page", "second_request", True),
            ("stop_ignored_at_page", "stop_at_first", False), ("stop_ignored_at_page", "stop_at_first", True),
            ("stop_ignored_at_page", "stop_first_archive", False),
            ("stop_ignored_at_page", "stop_first_archive", True),
            ("detached_asks", "detached", True), ("pause_page_fails", "layout_pause_page", False),
            ("pause_page_fails", "layout_pause_page", True),
            # The stitched archive alone behind a calibration is each program's own answer: a launcher that
            # plays the line the launcher refuses asks at its first picture, and nobody answers.
            ("stitched_admitted", "calibration_archive", False),
            # The page behind a calibration in a managed run, which the application refuses by name: one that
            # plays it asks, and nobody answers.
            ("managed_page_played", "calibration_archive", True),
            ("managed_page_played", "calibration_preview_archive", True),
            ("managed_page_played", "turn_page_archive", True))
        # A program without a fault ends well inside that patience, in each of those cases and roles.
        for case, application in sorted({(case, application) for _, case, application in stalled}):
            accepted(case, application, "a program without a fault, under the patience a stalled one runs out",
                     pace=STALLED)
        for fault, case, application in stalled:
            refused(fault, case, application, "no end", pace=STALLED)
        # Beside the one application: readings that are not the launcher's, and a picture that is not.
        refused("readings_differ", "forms_discard", True, "the two programs' readings", launcher=True)
        refused("board_elsewhere", "graphic_archive", True, "the two programs' pictures", launcher=True)

        # A Stop at a first picture's page into an archive: the one application's answer lets its run end
        # without the pair that waited. The case takes that run, and holds that a run that says no pair left
        # no archive.
        found = accepted("stop_first_archive", True, "the one application's run that says no pair", "stop_drops_pair")
        expect(found.get("frames") == 0, "stop_first_archive takes a run that says no pair and leaves no archive")

        # A fault leaves the cases it has no part in alone: the refusals above are the fault's.
        accepted("forms_discard", False, "a setting that waits, in a run with no page", "setting_other_way")
        accepted("select_request", True, "a timeline the launcher's way, in a run that reads nothing",
                 "timeline_other_way")
        accepted("reselect_open", True, "a capture that comes late, in a run with none", "capture_late")
        accepted("layout_discard", False, "a restart said late, in a run that calibrates nothing", "restart_late")
        # A case that is none.
        for none, application, words in (("select_none", False, "no such case"), ("none", True, "no such case")):
            try:
                play(none, application)
            except AssertionError as error:
                expect(words in str(error), "%s: refused as %s: %s" % (none, words, error))
            else:
                expect(False, "%s: refused as %s" % (none, words))

    # A test that is killed leaves no launch behind: a launch is a session of its own, and ends with the test
    # that made it all the same (AmdProgramLifecycleTest.py, launched_apart).
    left = cases.harness.left_by_a_killed_test(
        Path(__file__).with_name("AmdScoreboardCases.py"), "cases.play(args, env, patience=120)")
    expect(not left, "a launch whose test is killed ends with it: left %s" % left)

    print("%d cases played, %d failed expectations" % (count[0], len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
