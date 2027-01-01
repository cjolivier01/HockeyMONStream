"""The calibration's cases on a stand-in program: no GPU, no recording and no tool.

AmdCalibrationCases.py is what says, on real hardware, that a launch calibrates a game that is new, pending or
stale, and what it leaves there: for the AMD launcher, and for the one application in its own role. This holds
the cases themselves: to a program that calibrates and plays as each of the two does
(AmdCalibrationStandIn.py), which every case has to accept in both roles, and to the same program doing one
thing wrong, which the case named beside each fault has to refuse, for the reason named.
"""

import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import shlex
import sys
import tempfile

START = "60"


def cases():
    here = str(Path(__file__).parent)
    if here not in sys.path:
        sys.path.insert(0, here)
    spec = importlib.util.spec_from_file_location(
        "calibration_cases", Path(__file__).with_name("AmdCalibrationCases.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def stand_in():
    """The stand-in's own file, for the sizes it says: the test's baseline and its `ffprobe` are made of them."""
    spec = importlib.util.spec_from_file_location(
        "calibration_stand_in", Path(__file__).with_name("AmdCalibrationStandIn.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def program(directory, name, answers, application, fault=None):
    """A launcher for the stand-in in one role, with one fault or none."""
    told = dict(application=application, fault=fault, pace=0.01, answers=answers)
    path = directory / name
    path.write_text("#!/bin/sh\nCALIBRATION_STAND_IN={} exec {} -B {} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdCalibrationStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def main():
    module = cases()
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    with tempfile.TemporaryDirectory(prefix="calibration-case-") as scratch:
        scratch = Path(scratch)
        # A game as far as the cases read it: the settings' list of the two cameras' recordings, and the
        # recordings, which hold nothing.
        source = scratch / "games" / "twin"
        (source / "_hockeymon").mkdir(parents=True)
        (source / "_hockeymon" / "config.yaml").write_text("game:\n  videos:\n    left: [a.mp4]\n    right: [b.mp4]\n")
        for name in ("a.mp4", "b.mp4"):
            (source / name).write_bytes(b"")
        snapshot = scratch / "user-config.yaml"
        snapshot.write_text('schema: 1\nsource_path: ""\nvalues: {}\n')
        # What the launcher's own restart check reads beside the game: the detector's file it holds open, and
        # an `ffmpeg` that gives it another mask.
        configs = scratch / "configs"
        configs.mkdir()
        (configs / "config_infer_yolov8_hockey.yaml").write_text("property:\n  interval: 0\n")
        # And the structural file the dialog's lines name, found beside the baseline, which holds what the
        # cases read of it: the limits a preview's picture is fitted by and Program's size, as the stand-in
        # has them.
        sizes = stand_in()
        (configs / "ds_hockey_app_config.yaml").write_text("{}\n")
        (configs / "baseline.yaml").write_text(json.dumps(dict(
            desktop_preview=dict(max_width=sizes.SIDE, max_height=sizes.SIDE, max_gpu_bytes=sizes.ORDINARY,
                                 low_memory_max_gpu_bytes=sizes.BUDGET),
            runtime=dict(amd=dict(output_pool_frames=sizes.POOL,
                                  output=dict(width=sizes.PROGRAM[0], height=sizes.PROGRAM[1]))))) + "\n")
        tools = scratch / "tools"
        tools.mkdir()
        ffmpeg = tools / "ffmpeg"
        ffmpeg.write_text('#!/bin/sh\nfor last; do :; done\ntr "a-z" "A-Z" < "$4" > "$last"\n')
        ffmpeg.chmod(0o755)
        # And a program that makes an edited match set as far as the stand-in holds one: the set the source
        # game names as its snapshot, written again as an edited one under a name of its own, into the
        # source game and into the game that is solved from it.
        # Started through a shell's line, as the stand-in's launchers are: an interpreter's path that a test
        # of the build tool runs under is longer than the kernel reads of a script's first line.
        edits = tools / "editor.py"
        edits.write_text(
            "import hashlib, pathlib, sys, yaml\n"
            "source, destination = (pathlib.Path(game) / '_hockeymon' for game in sys.argv[1:3])\n"
            "saved = yaml.safe_load((source / 'config.yaml').read_text())\n"
            "snapshot = saved['hstream_ui']['stitching_calibration'].get('match_snapshot')\n"
            "held = source / 'calibration-matches' / 'sets' / str(snapshot)\n"
            "if not snapshot or not held.exists():\n"
            "    sys.exit('no snapshot of the matches')\n"
            "edited = hashlib.sha256(('edited ' + snapshot).encode()).hexdigest()\n"
            "for state in (source, destination):\n"
            "    (state / 'calibration-matches' / 'sets').mkdir(parents=True, exist_ok=True)\n"
            "    (state / 'calibration-matches' / 'sets' / edited).write_text(yaml.safe_dump(dict(manual=True)))\n"
            "print(edited)\n")
        editor = tools / "editor"
        editor.write_text("#!/bin/sh\nexec {} -B {} \"$@\"\n".format(
            shlex.quote(sys.executable), shlex.quote(str(edits))))
        editor.chmod(0o755)
        # And an `ffprobe` that reads how many pictures the stand-in's archive says it holds, where it is asked
        # to count them, and says the size of the stand-in's camera of any other file.
        ffprobe = tools / "ffprobe"
        ffprobe.write_text(
            '#!/bin/sh\nfor last; do :; done\n'
            'case " $* " in\n'
            '  *" -count_frames "*) sed -n "s/ pictures$//p" "$last" ;;\n'
            '  *) echo \'{"streams": [{"width": %d, "height": %d}]}\' ;;\n'
            'esac\n' % sizes.CAMERA)
        ffprobe.chmod(0o755)
        os.environ["HM_CONFIG_ROOT"] = str(configs)
        os.environ["PATH"] = str(tools) + os.pathsep + os.environ.get("PATH", "")
        for name in ("HSTREAM_AMD_TEST_MODEL_CACHE", "HSTREAM_AMD_TEST_LOGS"):
            os.environ.pop(name, None)
        programs = scratch / "programs"
        programs.mkdir()
        count = [0]

        # What the stand-in reads of a role's answers; its records of a restart are its role's.
        read = ("state", "stale", "pending_owner", "interrupted", "interrupted_own", "mask_only", "forced_owner",
                "completed",
                "reference_edit", "past_end", "choice_edit", "reference_count", "maps_gone", "reference_choice",
                "reference_width", "unmasked", "shown", "archives", "layers", "replay", "framed")

        def answers_of(role):
            return {key: module.ANSWERS[role][key] for key in read}

        def play(case, application, fault=None):
            count[0] += 1
            role = "one" if application else "launcher"
            cli = program(programs, "%s-%s-%d" % (role, fault or "plays", count[0]), answers_of(role), application,
                          fault)
            # The one application's cases that begin from a calibration saved under an owner are given the
            # launcher for that: the stand-in in the launcher's role, which does nothing wrong.
            launcher = program(programs, "premise-%d" % count[0], answers_of("launcher"), False) if application else None
            # And the program built to capture the configurator's document: the stand-in itself, which
            # captures where it is given the place for the document.
            # The case that sends a run commands waits as long as it has to here, which is not long.
            context = module.Context(cli, application, source, START, scratch / ("run-%d" % count[0]),
                                     str(snapshot), patience=60, launcher=launcher,
                                     capture=cli if application else None, editor=str(editor),
                                     pace=module.Pace(still=0.2, quiet=0.2, settle=0.2, key_quiet=0.3))
            with contextlib.redirect_stdout(io.StringIO()):
                module.play_case(context, case)

        def accepted(case, application, what, fault=None):
            try:
                play(case, application, fault)
            except AssertionError as refused:
                expect(False, "%s: %s is accepted: %s" % (what, case, str(refused)[:900]))

        def refused(fault, case, application, *named):
            role = "the one application" if application else "the launcher"
            try:
                play(case, application, fault)
            except AssertionError as error:
                said = str(error)
                expect(all(word in said for word in named),
                       "%s in %s's role: %s refuses it for %s: %s" % (fault, role, case, named, said[:600]))
            else:
                expect(False, "%s in %s's role: %s refuses it" % (fault, role, case))

        # A program that calibrates and plays as each of the two does is accepted by every case its role
        # plays. One case is not the application's: what it says of a game edited while its playback restarts
        # is not written. Four are not the launcher's, whose own runner takes no framed camera, writes no
        # stitched archive and shows no channel of Stitched's or of a camera's on Program's line. Each says
        # so for that role.
        for case in module.CASES:
            if case not in module.NOT_PLAYED["launcher"]:
                accepted(case, False, "the launcher's role")
            if case not in module.NOT_PLAYED["one"]:
                accepted(case, True, "the one application's role")
        expect({role: list(cases) for role, cases in module.NOT_PLAYED.items()} ==
               {"one": ["restart_edit"],
                "launcher": ["framed_refused", "kept_stitched", "kept_channels", "kept_camera"]},
               "the cases a role does not play")
        refused(None, "restart_edit", True, "not played by this program")
        for case in module.NOT_PLAYED["launcher"]:
            refused(None, case, False, "not played by this program")
        expect(len(module.CASES) == 49, "forty-nine cases")
        # The scoreboard's corners as the case of a paused kept graph writes them into a game's settings: that
        # key's value alone, in every shape a settings file holds the key in or lacks it.
        shapes = {
            "a value on the key's line": "rink:\n  scoreboard:\n    perspective_polygon: ~\n    flip: false\n  "
                                         "stitched_output_generation: g\nother: 2\n",
            "a value over the lines below": "rink:\n  scoreboard:\n    perspective_polygon:\n    - - 1\n      - 2\n"
                                            "    - - 3\n      - 4\n    flip: false\n  stitched_output_generation: g\n",
            "such a value, the last of its map": "rink:\n  scoreboard:\n    flip: false\n    perspective_polygon:\n"
                                                 "    - - 1\n      - 2\n  stitched_output_generation: g\nother: 2\n",
            "such a value, the last of the file": "rink:\n  stitched_output_generation: g\n  scoreboard:\n"
                                                  "    perspective_polygon:\n      - [1, 2]\n      - [3, 4]\n",
            "a board without the key": "rink:\n  scoreboard:\n    flip: false\n  stitched_output_generation: g\n",
            "no board": "rink:\n  mask_frame:\n    sources: [left, right]\n  stitched_output_generation: g\n",
            "an empty board": "rink:\n  scoreboard: {}\n  stitched_output_generation: g\n",
        }
        import yaml  # The cases' own dependency: a settings file is read as they read one.
        for shape, text in shapes.items():
            wanted = yaml.safe_load(text)
            wanted["rink"]["scoreboard"] = dict(wanted["rink"].get("scoreboard") or {},
                                                perspective_polygon=module.CORNERS)
            try:
                written = yaml.safe_load(module.with_corners(text, module.CORNERS))
            except Exception as error:  # A text that no longer reads is the failure this holds.
                written = "does not read: %s" % error
            expect(written == wanted, "the corners written into settings with %s: %s" % (shape, written))
        # The case that solves from an edited match set needs the program that makes one, and says so.
        count[0] += 1
        bare = module.Context(program(programs, "one-bare", answers_of("one"), True), True, source, START,
                              scratch / "run-bare", str(snapshot), patience=60)
        try:
            with contextlib.redirect_stdout(io.StringIO()):
                module.play_case(bare, "edited")
        except AssertionError as error:
            expect("--editor=PATH" in str(error), "a case without its editor says what it needs: %s" % error)
        else:
            expect(False, "a case that needs the editor fails without it")
        # A case that begins from a calibration saved under an owner needs the launcher in the application's
        # role, and says so by name where it is not given it.
        count[0] += 1
        alone = module.Context(program(programs, "one-alone", answers_of("one"), True), True, source, START,
                               scratch / "run-alone", str(snapshot), patience=60)
        try:
            with contextlib.redirect_stdout(io.StringIO()):
                module.play_case(alone, "pending")
        except AssertionError as error:
            expect("--launcher=PATH" in str(error), "a case without its launcher says what it needs: %s" % error)
        else:
            expect(False, "a case that needs the launcher fails without it")

        for fault, case, application, named in (
                # What every launch is held to.
                ("claim_left", "fresh", False, ("claimed",)),
                ("claim_left", "stopped", True, ("claimed",)),
                ("leaves_a_process", "fresh", True, ("a process is left",)),
                ("miopen_error", "mask_only", False, ("MIOpen could not keep its kernels",)),
                ("status", "fresh", False, ("the status", "3")),
                ("status", "retimed", True, ("the status", "3")),
                # A launch that calibrates and plays.
                ("fewer_pairs", "fresh", False, ("the pairs",)),
                ("restart_twice", "fresh", True, ("the restart's records",)),
                ("restart_twice", "restart", False, ("the restart's records",)),
                ("pass_says_pairs", "fresh", True, ("a pair was reported before the calibration was complete",)),
                ("pass_says_pairs", "restart", True, ("a pair was reported before the calibration was complete",)),
                # A program that says the other program's records of the restart is held to its own.
                ("others_restart", "fresh", False, ("the restart's records",)),
                ("others_restart", "mask_only", True, ("the restart's records",)),
                ("missing_stage", "fresh", False, ("the stages",)),
                ("missing_stage", "forced", True, ("the stages",)),
                # Nothing of a calibration is made twice in a launch, a graph made again or not.
                ("stage_twice", "fresh", False, ("a stage completed more than once", "features")),
                ("stage_twice", "restart", True, ("a stage completed more than once", "features")),
                ("mask_twice", "retimed", True, ("a stage completed more than once", "rink-mask")),
                ("mask_twice", "mask_only", False, ("a stage completed more than once", "rink-mask")),
                # A mask that makes the canvas again, in a launch that made it: the canvas twice.
                ("mask_solves", "fresh", False, ("a stage completed more than once", "canvas")),
                ("left_pending", "pending", False, ("the saved state",)),
                ("left_pending", "pending", True, ("the saved state",)),
                # A program that saves no state for a solve of its own, and one that saves it all the same.
                ("state_written", "fresh", True, ("a saved state",)),
                ("archive_written", "fresh", False, ("an archive was written",)),
                ("tracks_in_panorama", "with_mask", True, ("the track observations",)),
                # What a calibration keeps and what it replaces.
                ("maps_kept", "pending", False, ("the maps were not made again",)),
                ("maps_kept", "forced", True, ("the maps were not made again",)),
                ("maps_kept", "desk_pending", False, ("the maps were not made again",)),
                ("maps_kept", "stale", True, ("the maps were not made again",)),
                ("seam_missing", "missing_file", True, ("the seam is still missing",)),
                ("mask_replaces_maps", "mask_only", False, ("the launch replaced the maps",)),
                ("mask_replaces_maps", "retimed", True, ("the launch replaced the maps",)),
                ("mask_solves", "mask_only", True, ("the stages of a mask alone",)),
                ("owner_replaced", "mask_only", False, ("invalidation_id",)),
                ("retime_ignored", "retimed", False, ("-00:00:01",)),
                ("forced_keeps", "forced", False, ("the owner was kept",)),
                ("forced_owns", "forced", True, ("an owner",)),
                ("reference_ignored", "reference", False, ("the reference",)),
                ("reference_ignored", "reference", True, ("the reference",)),
                # A game marked as pending from the mask's stage, its mask's file still there: each program's
                # own answer, and the other program's is refused.
                ("mask_other", "mask_only", False, ("the restart's records",)),
                ("mask_other", "mask_only", True, ("a record",)),
                # A completion asked of a complete calibration: each program's own stages, nothing made.
                ("completed_other", "completed", False, ("the stages of a completion",)),
                ("completed_other", "completed", True, ("the stages of a completion",)),
                ("completion_masks", "completed", False, ("the launch replaced the mask",)),
                ("restart_twice", "completed", True, ("the restart's records",)),
                # A calibration in the graph that goes on playing is played by both programs.
                ("kept_refused", "kept", False, ("the status",)),
                ("kept_refused", "kept", True, ("the status",)),
                # The same with the baseline's four calibration pairs: played by both, its records counted
                # from nought with no number left out, and its last record said once.
                ("kept_refused", "kept_four", False, ("the status",)),
                ("kept_refused", "kept_four", True, ("the status",)),
                ("pair_skipped", "kept_four", False, ("the sequences",)),
                ("pair_skipped", "kept_four", True, ("the sequences",)),
                ("last_twice", "kept_four", True, ("the last record, once",)),
                # Which pair its records begin with is each program's own: the other's is refused.
                ("kept_from_first", "kept_four", True, ("the pair the records begin with",)),
                ("kept_from_last", "kept_four", False, ("the pair the records begin with",)),
                # And so is how many they are against the line's limit: the launcher the limit's pairs, the
                # application more.
                ("kept_at_limit", "kept_four", True, ("the pairs against the line's limit",)),
                ("kept_past_limit", "kept_four", False, ("the pairs against the line's limit",)),
                # The calibration takes the four pairs the line names, by the stitcher's own line of the
                # fourth, and each record is a period behind the one before.
                ("one_pair_taken", "kept_four", False, ("the stitcher's line of the fourth calibration pair",)),
                ("one_pair_taken", "kept_four", True, ("the stitcher's line of the fourth calibration pair",)),
                ("period_off", "kept_four", False, ("a period between two records",)),
                ("period_off", "kept_four", True, ("a period between two records",)),
                ("last_twice", "kept", False, ("the last record, once",)),
                # An archive or a preview on the line of a game that is calibrated in passes first.
                ("archive_missing", "archive", False, ("the archives written",)),
                ("archive_missing", "archive", True, ("the archives written",)),
                ("archive_short", "archive", False, ("the archive's pictures",)),
                ("archive_short", "archive", True, ("the archive's pictures",)),
                ("preview_archives", "preview", False, ("an archive was written",)),
                ("preview_archives", "preview", True, ("an archive was written",)),
                ("missing_stage", "archive", True, ("the stages",)),
                ("restart_twice", "preview", False, ("the restart's records",)),
                # The owner a launch names.
                ("wrong_owner_plays", "owner", False, ("another owner",)),
                ("wrong_owner_plays", "owner", True, ("another owner",)),
                ("wrong_owner_writes", "owner", True, ("a launch of another owner changed the game",)),
                # A stop: the status is each program's own.
                ("stop_status", "stopped", False, ("the status", "0")),
                ("stop_other", "stopped", False, ("the status", "1")),
                ("stop_other", "stopped", True, ("the status", "130")),
                ("failed_on_stop", "stopped", True, ("a failed record",)),
                ("failed_on_stop", "owner_stopped", False, ("a failed record",)),
                ("no_cancel_word", "owner_stopped", True, ("the stop is not said",)),
                # A launch whose claim is gone when the owner's stop is to be recorded: the case says so, and
                # its test does not end in an error of its own.
                ("claim_gone", "owner_stopped", False, ("the game's claim was gone when the stop was to be recorded",)),
                ("claim_gone", "owner_stopped", True, ("the game's claim was gone when the stop was to be recorded",)),
                # A stale game is each program's own answer: the other program's is refused.
                ("stale_other", "stale", False, ("stale",)),
                ("stale_other", "stale", True, ("stale",)),
                # A reference by the line on a complete calibration is each program's own answer, and one
                # past the recording's end leaves the game as it was.
                ("reference_edit_other", "reference_edit", False, ("the status",)),
                ("reference_edit_other", "reference_edit", True, ("the status",)),
                ("past_end_drops", "reference_edit", True, ("the launch changed the game",)),
                # Another choice than the saved calibration's: the launcher plays, the application refuses
                # with the game as it was.
                ("choice_other", "choice_edit", False, ("a record",)),
                ("choice_other", "choice_edit", True, ("the status",)),
                ("choice_writes", "choice_edit", True, ("the launch changed the game",)),
                # A choice the calibration generated into the game's settings is not the next launch's own:
                # an application that takes it for that opens a solve whose mask is not published.
                ("generated_kept", "choice_edit", True, ("the status", "13")),
                # The count a reference by the line saves on a game the program calibrated itself: an
                # application that publishes the game first, and one that solves with the line's count.
                ("count_published", "reference_edit", True, ("the status", "3")),
                ("count_ignored", "reference_edit", True, ("the status", "0")),
                # A game without its mapping files: each program's own answer.
                ("maps_gone_opens", "maps_gone", True, ("the status", "13")),
                ("maps_gone_refused", "maps_gone", False, ("the status", "78")),
                # A new game solved with a matcher that runs a model: the maps are that matcher's.
                ("matcher_ignored", "neural", False, ("the matcher",)),
                ("matcher_ignored", "neural", True, ("the matcher",)),
                ("missing_stage", "neural", True, ("the stages",)),
                # A line that makes the calibration again by its own word makes it with its own choices and
                # at its own width: an application that refuses another choice there, a program that makes it
                # with the saved calibration's, and one that keeps the saved width.
                ("matcher_ignored", "forced_choice", True, ("the record of the maps",)),
                ("choice_again_refused", "forced_choice", True, ("the status", "78")),
                ("choice_again_kept", "forced_choice", False, ("the record of the maps",)),
                ("choice_again_kept", "forced_choice", True, ("the record of the maps",)),
                ("choice_again_kept", "reference_choice", False, ("the record of the maps",)),
                # Another choice on a line of another reference, at the saved width: an application that goes on.
                ("reference_choice_opens", "reference_choice", True, ("the status", "10")),
                ("width_kept", "forced_choice", False, ("the canvas",)),
                ("width_kept", "forced_choice", True, ("the canvas",)),
                # Another canvas width on a line of another reference: an application that goes on, and a
                # launcher that refuses the reference there as it does at the saved width.
                ("width_again_opens", "reference_choice", True, ("the status", "10")),
                ("wide_refused", "reference_choice", False, ("the status", "1")),
                ("maps_kept", "forced_choice", True, ("the maps were not made again",)),
                ("forced_keeps", "forced_choice", False, ("the owner was kept",)),
                # The launcher refuses every reference that is not its saved one's, whatever else the line names.
                ("reference_edit_other", "reference_choice", False, ("the status",)),
                # The dialog's two lines on a candidate: a solve from the control points' stage under the
                # candidate's owner, with the candidate's method, and a preview that plays what the solve made.
                ("candidate_from_input", "candidate", False, ("the stages",)),
                ("candidate_from_input", "candidate", True, ("the stages",)),
                ("pending_owner_replaced", "candidate", False, ("the candidate's owner",)),
                ("pending_owner_replaced", "candidate", True, ("the candidate's owner",)),
                ("method_ignored", "candidate", False, ("the selection",)),
                ("method_ignored", "candidate", True, ("the selection",)),
                ("reference_ignored", "candidate", True, ("the candidate's reference",)),
                ("one_pair", "candidate", False, ("the solve's pairs",)),
                ("one_pair", "candidate", True, ("the solve's pairs",)),
                ("no_inspection", "candidate", False, ("the inspection's frames",)),
                ("no_inspection", "candidate", True, ("the inspection's frames",)),
                ("show_refused", "candidate", True, ("the status", "78")),
                ("show_changes_pipeline", "candidate", True, ("the pipeline with --show and without it",)),
                ("preview_solves", "candidate", False, ("a stage of a calibration",)),
                ("preview_solves", "candidate", True, ("a stage of a calibration",)),
                # What the preview says and leaves is each program's own: the other program's is refused.
                ("shown_other", "candidate", False, ("the preview's records",)),
                ("shown_other", "candidate", True, ("the preview's records",)),
                ("preview_writes", "candidate", True, ("the launch wrote the candidate's settings",)),
                ("tracks_in_panorama", "candidate", False, ("the track observations",)),
                # A solve from an edited match set: a program that matches by itself, an application that
                # refuses every game that names one, and a solve that keeps no snapshot of its matches.
                ("manual_ignored", "edited", False, ("the manual set",)),
                ("manual_ignored", "edited", True, ("the manual set",)),
                ("manual_refused", "edited", True, ("the status", "78")),
                ("no_snapshot", "edited", False, ("no snapshot of the matches",)),
                ("no_snapshot", "edited", True, ("no snapshot of the matches",)),
                ("candidate_from_input", "edited", True, ("the stages",)),
                # The stitcher's own word for a solve from the set: a program that does not say it, and one
                # that says it of the solve that had no set.
                ("manual_unsaid", "edited", False, ("the stitcher does not say that it solves from the set",)),
                ("manual_unsaid", "edited", True, ("the stitcher does not say that it solves from the set",)),
                ("set_said_unasked", "edited", False, ("the first solve says that it solves from a set",)),
                ("set_said_unasked", "edited", True, ("the first solve says that it solves from a set",)),
                # The dialog's blend on a candidate's lines: an application that refuses the mode, and one
                # that refuses the alpha blend's width.
                ("blend_refused", "candidate", True, ("the status", "78")),
                ("blend_refused", "edited", True, ("the status", "78")),
                ("feather_refused", "edited", True, ("the status", "78")),
                # The playback's restart reads the game again.
                ("edit_unseen", "restart_edit", False, ()),
                # Outputs on the graph a calibration is made in (unit 30b). A graph the application retires
                # writes no archive and shows no channel.
                ("retired_writes", "restart_outputs", True, ("the archives written",)),
                ("retired_writes", "completed_outputs", True, ("the archives written",)),
                ("retired_shows", "restart_outputs", True, ("the channels that said a first picture",)),
                ("retired_shows", "monitor", True, ("the channels that said a first picture",)),
                # The graph that plays writes each archive of the line, whole, and shows its channel.
                ("archive_missing", "restart_outputs", False, ("the archives written",)),
                ("stitched_missing", "restart_outputs", True, ("the archives written",)),
                ("stitched_missing", "completed_outputs", True, ("the archives written",)),
                ("archive_short", "restart_outputs", True, ("the pictures of",)),
                ("archive_short", "completed_outputs", False, ("the pictures of",)),
                ("no_draw", "completed_outputs", True, ("the pictures the channel drew",)),
                ("no_draw", "monitor", True, ("the pictures the channel drew",)),
                ("layer_unloaded", "completed_outputs", True, ("the Rink layer's mask",)),
                ("layer_unloaded", "restart_outputs", True, ("the Rink layer's mask",)),
                ("monitor_archives", "monitor", True, ("an archive was written",)),
                ("monitor_archives", "monitor_kept", False, ("an archive was written",)),
                # What every calibration is held to holds under outputs too.
                ("restart_twice", "restart_outputs", True, ("the restart's records",)),
                ("missing_stage", "monitor", True, ("the stages",)),
                ("stage_twice", "kept_outputs", False, ("a stage completed more than once", "features")),
                ("tracks_in_panorama", "monitor_kept", False, ("the track observations",)),
                ("completion_masks", "completed_outputs", True, ("the launch replaced the mask",)),
                ("completed_other", "completed_outputs", False, ("the stages of a completion",)),
                # A replay over a game that is calibrated first: each program's own refusal, the game as it
                # was; a program that plays it, and one that says the other's words.
                ("replay_opens", "replay_refused", False, ("the status", "0")),
                ("replay_opens", "replay_refused", True, ("the status", "0")),
                ("replay_other", "replay_refused", False, ("the status", "78")),
                ("replay_other", "replay_refused", True, ("the status", "1")),
                # An application that claims the game before it refuses leaves the claim's files in it.
                ("replay_claims", "replay_refused", True, ("the launch changed the game",)),
                # A framed camera over a new alignment: an application that calibrates it.
                ("framed_opens", "framed_refused", True, ("the status", "0")),
                # An output on a graph the application keeps is played by both programs, whatever is made in
                # that graph (unit 30m): a program that refuses such a line, as the application did before.
                ("kept_outputs_refused", "kept_outputs", True, ("the status", "78")),
                ("kept_outputs_refused", "kept_outputs", False, ("the status", "78")),
                ("kept_outputs_refused", "monitor_kept", True, ("the status", "78")),
                ("kept_outputs_refused", "monitor_kept", False, ("the status", "78")),
                ("kept_outputs_refused", "monitor_kept_plain", True, ("the status", "78")),
                ("kept_outputs_refused", "kept_stitched", True, ("the status", "78")),
                ("kept_outputs_refused", "kept_program", True, ("the status", "78")),
                ("kept_outputs_refused", "kept_preview", False, ("the status", "78")),
                ("kept_outputs_refused", "kept_channels", True, ("the status", "78")),
                ("kept_outputs_refused", "kept_camera", True, ("the status", "78")),
                ("kept_outputs_refused", "kept_commands", True, ("the status", "78")),
                ("kept_outputs_refused", "kept_completed", True, ("the status", "78")),
                ("kept_outputs_refused", "kept_owed", True, ("the status", "78")),
                ("kept_outputs_refused", "kept_monitor", True, ("the status", "78")),
                # What the outputs of a graph that plays are held to holds on a kept graph whose alignment
                # the launch makes: each archive of the line, whole; the channel shown, and no other output.
                ("archive_missing", "kept_program", False, ("the archives written",)),
                ("archive_missing", "kept_outputs", True, ("the archives written",)),
                ("stitched_missing", "kept_stitched", True, ("the archives written",)),
                ("stitched_missing", "kept_outputs", True, ("the archives written",)),
                ("archive_short", "kept_stitched", True, ("the pictures of",)),
                ("archive_short", "kept_program", True, ("the pictures of",)),
                ("preview_archives", "kept_preview", True, ("the archives written",)),
                ("monitor_archives", "monitor_kept_plain", True, ("an archive was written",)),
                ("no_draw", "kept_preview", True, ("the pictures the channel drew",)),
                ("no_draw", "kept_channels", True, ("the pictures the channel drew",)),
                ("no_draw", "kept_camera", True, ("the pictures the channel drew",)),
                # Stitched's channel stands behind the play tracker, whose caps keep the cameras' size when
                # the stitcher sizes its canvas: an application whose channel goes by those caps fails at its
                # first picture, and its run goes on and ends well without the channel. A camera's channel
                # is held the same way, and says no mask.
                ("channel_fails", "kept_channels", True, ("the channels that said a first picture",)),
                ("channel_fails", "kept_camera", True, ("the channels that said a first picture",)),
                ("layer_camera", "kept_camera", True, ("a mask is said for a camera's channel",)),
                ("no_draw", "monitor_kept_plain", True, ("the pictures the channel drew",)),
                ("layer_unloaded", "kept_outputs", True, ("the Rink layer's mask",)),
                ("layer_unloaded", "kept_preview", True, ("the Rink layer's mask",)),
                ("layer_unloaded", "kept_channels", True, ("the Rink layer's mask",)),
                # The Rink layer of a graph the application keeps asks for no mask where the graph is built,
                # which is before its calibration: an application whose layer reads the game there says of
                # the mask the launch is about to make again that it cannot be read.
                ("layer_early", "kept_outputs", True, ("the Rink layer says a mask it could not read",)),
                ("layer_early", "kept_owed", True, ("the Rink layer says a mask it could not read",)),
                ("layer_early", "kept_preview", True, ("the Rink layer says a mask it could not read",)),
                ("layer_early", "kept_channels", True, ("the Rink layer says a mask it could not read",)),
                # What every calibration is held to holds there too, and the pairs are counted as each
                # program counts a kept graph's.
                ("missing_stage", "kept_stitched", True, ("the stages",)),
                ("stage_twice", "kept_program", True, ("a stage completed more than once", "features")),
                ("restart_twice", "kept_preview", True, ("the restart's records",)),
                ("tracks_in_panorama", "monitor_kept_plain", True, ("the track observations",)),
                ("kept_at_limit", "kept_outputs", True, ("the pairs against the line's limit",)),
                ("kept_at_limit", "monitor_kept", True, ("the pairs against the line's limit",)),
                ("kept_at_limit", "kept_stitched", True, ("the pairs against the line's limit",)),
                ("kept_past_limit", "kept_program", False, ("the pairs against the line's limit",)),
                ("kept_past_limit", "monitor_kept_plain", False, ("the pairs against the line's limit",)),
                # A kept graph that is sent commands behind its first picture: a seek that is refused, one
                # that begins no run of pairs, one that lands on another pair, and one behind which the
                # monitor does not say its first picture again; a pair inside the process's pause; an
                # application that refuses the key, and a launcher that says nothing of it.
                ("seek_refused", "kept_commands", True, ("the run stopped answering at step",)),
                ("seek_no_timeline", "kept_commands", True, ("the run's timelines",)),
                ("seek_no_timeline", "kept_commands", False, ("the run's timelines",)),
                ("seek_elsewhere", "kept_commands", True, ("the seek landed on another pair",)),
                ("seek_unshown", "kept_commands", False, ("the run stopped answering at step",)),
                ("pause_says_pairs", "kept_commands", True, ("a pair was said while the process was paused",)),
                ("pause_says_pairs", "kept_commands", False, ("a pair was said while the process was paused",)),
                ("key_refused", "kept_commands", True, ("a pair was said while the pipeline waited",)),
                ("key_unsaid", "kept_commands", False, ("the run stopped answering at step",)),
                ("missing_stage", "kept_commands", True, ("the stages",)),
                ("monitor_archives", "kept_commands", False, ("an archive was written",)),
                ("no_draw", "kept_commands", True, ("the pictures the channel drew",)),
                ("last_twice", "kept_commands", True, ("the last record, once",)),
                # What the outputs of a graph that plays are held to holds on the kept one.
                ("archive_missing", "kept_completed", False, ("the archives written",)),
                ("stitched_missing", "kept_owed", True, ("the archives written",)),
                ("archive_short", "kept_owed", False, ("the pictures of",)),
                ("layer_unloaded", "kept_completed", True, ("the Rink layer's mask",)),
                ("no_draw", "kept_monitor", True, ("the pictures the channel drew",)),
                ("monitor_archives", "kept_monitor", False, ("an archive was written",)),
                ("completion_masks", "kept_completed", True, ("the launch replaced the mask",)),
                ("completion_masks", "kept_monitor", False, ("the launch replaced the mask",)),
                ("completed_other", "kept_completed", False, ("the stages of a completion",)),
                ("tracks_in_panorama", "kept_monitor", True, ("the track observations",)),
                # And its pairs are counted as each program counts a kept graph's: the application more than
                # the line's limit, the launcher the limit's.
                ("kept_at_limit", "kept_completed", True, ("the pairs against the line's limit",)),
                ("kept_at_limit", "kept_monitor", True, ("the pairs against the line's limit",)),
                ("kept_past_limit", "kept_owed", False, ("the pairs against the line's limit",)),
                # The sizes (unit 30m). A shown channel says its first picture at the size a preview shows
                # its picture at: Program's, the launch's own canvas or a camera's, fitted to the budget of
                # one preview; the launcher's own runner shows Program's at its own size. A program whose
                # channel says the cameras' size, as one that went by a play tracker's caps behind a
                # stitcher that sized its canvas late would, is refused on every line that shows a channel.
                ("picture_unfitted", "kept_channels", True, ("the size of the channel's first picture",)),
                ("picture_unfitted", "kept_camera", True, ("the size of the channel's first picture",)),
                ("picture_unfitted", "kept_preview", True, ("the size of the channel's first picture",)),
                ("picture_unfitted", "kept_preview", False, ("the size of the channel's first picture",)),
                ("picture_unfitted", "kept_outputs", True, ("the size of the channel's first picture",)),
                ("picture_unfitted", "kept_owed", True, ("the size of the channel's first picture",)),
                ("picture_unfitted", "kept_completed", False, ("the size of the channel's first picture",)),
                ("picture_unfitted", "monitor_kept", True, ("the size of the channel's first picture",)),
                ("picture_unfitted", "monitor_kept", False, ("the size of the channel's first picture",)),
                ("picture_unfitted", "monitor_kept_plain", True, ("the size of the channel's first picture",)),
                ("picture_unfitted", "kept_commands", True, ("the size of the channel's first picture",)),
                ("picture_unfitted", "kept_commands", False, ("the size of the channel's first picture",)),
                ("picture_unfitted", "kept_monitor", True, ("the size of the channel's first picture",)),
                ("picture_unfitted", "kept_monitor", False, ("the size of the channel's first picture",)),
                ("picture_unfitted", "restart_outputs", True, ("the size of the channel's first picture",)),
                ("picture_unfitted", "completed_outputs", False, ("the size of the channel's first picture",)),
                ("picture_unfitted", "monitor", True, ("the size of the channel's first picture",)),
                ("picture_unfitted", "monitor", False, ("the size of the channel's first picture",)),
                # The application says the budget its previews are fitted to: one that says none is refused.
                ("budget_unsaid", "kept_preview", True, ("the budget of one preview",)),
                ("budget_unsaid", "kept_channels", True, ("the budget of one preview",)),
                ("budget_unsaid", "monitor_kept", True, ("the budget of one preview",)),
                # Each archive says the size it is encoded at: Program's, and the launch's own canvas with
                # each side rounded down to an even number. A stitched archive at the cameras' size, as one
                # that went by the caps a stitcher said before it sized its canvas would, and Program's at
                # another size than Program's.
                ("stitched_unfitted", "kept_stitched", True, ("the sizes of the archives",)),
                ("stitched_unfitted", "kept_outputs", True, ("the sizes of the archives",)),
                ("stitched_unfitted", "kept_owed", True, ("the sizes of the archives",)),
                ("stitched_unfitted", "kept_completed", True, ("the sizes of the archives",)),
                ("stitched_unfitted", "restart_outputs", True, ("the sizes of the archives",)),
                ("stitched_unfitted", "completed_outputs", True, ("the sizes of the archives",)),
                ("program_unfitted", "kept_program", True, ("the sizes of the archives",)),
                ("program_unfitted", "kept_program", False, ("the sizes of the archives",)),
                ("program_unfitted", "kept_outputs", False, ("the sizes of the archives",)),
                ("program_unfitted", "kept_owed", True, ("the sizes of the archives",)),
                # A launch's stitcher says one canvas: the size its stitched outputs are held to.
                ("canvas_resized", "kept_stitched", True, ("the stitcher's line of its canvas's size",)),
                ("canvas_resized", "kept_channels", True, ("the stitcher's line of its canvas's size",)),
                ("canvas_resized", "monitor_kept", False, ("the stitcher's line of its canvas's size",)),
                ("canvas_resized", "kept_monitor", True, ("the stitcher's line of its canvas's size",)),
                # The Rink layer's mask is said once, the process's resume is acknowledged once, and the
                # panorama's line without its mask leaves no mask's file.
                ("layer_twice", "kept_outputs", True, ("the Rink layer's mask",)),
                ("layer_twice", "kept_channels", True, ("the Rink layer's mask",)),
                ("layer_twice", "kept_owed", True, ("the Rink layer's mask",)),
                ("layer_twice", "completed_outputs", True, ("the Rink layer's mask",)),
                ("resume_twice", "kept_commands", True, ("the acknowledgments",)),
                ("resume_twice", "kept_commands", False, ("the acknowledgments",)),
                ("mask_left", "monitor_kept_plain", True, ("a mask was made",)),
                ("mask_left", "monitor_kept_plain", False, ("a mask was made",)),
                ("mask_left", "kept_commands", True, ("a mask was made",)),
                ("mask_left", "kept_commands", False, ("a mask was made",)),
                # What the cases of a mask alone and of a mask's selection hold, held on a kept graph too.
                ("retime_ignored", "kept_preview", True, ("-00:00:01",)),
                ("retime_ignored", "kept_stitched", True, ("-00:00:01",)),
                ("retime_ignored", "kept_owed", False, ("-00:00:01",)),
                ("mask_solves", "kept_owed", True, ("the stages of a mask alone",)),
                ("mask_replaces_maps", "kept_owed", True, ("the launch replaced the maps",)),
                # A forced line of a calibrated game with every output on its kept graph: the calibration
                # made again, and the outputs as a new game's launch has them.
                ("kept_outputs_refused", "kept_forced", True, ("the status", "78")),
                ("maps_kept", "kept_forced", True, ("the maps were not made again",)),
                ("maps_kept", "kept_forced", False, ("the maps were not made again",)),
                ("forced_keeps", "kept_forced", False, ("the owner was kept",)),
                ("forced_owns", "kept_forced", True, ("an owner",)),
                ("stitched_missing", "kept_forced", True, ("the archives written",)),
                ("stitched_unfitted", "kept_forced", True, ("the sizes of the archives",)),
                ("picture_unfitted", "kept_forced", True, ("the size of the channel's first picture",)),
                ("layer_early", "kept_forced", True, ("the Rink layer says a mask it could not read",)),
                ("kept_at_limit", "kept_forced", True, ("the pairs against the line's limit",)),
                ("kept_past_limit", "kept_forced", False, ("the pairs against the line's limit",)),
                # A stop inside the calibration of a launch with outputs on its line: what a stopped
                # calibration is held to, no archive's file and no channel's first picture, and the same line
                # launched again.
                ("stop_status", "kept_stopped", False, ("the status", "0")),
                ("stop_other", "kept_stopped", True, ("the status", "1")),
                ("stop_other", "kept_stopped", False, ("the status", "1")),
                ("failed_on_stop", "kept_stopped", True, ("a failed record",)),
                ("no_cancel_word", "kept_stopped", True, ("the stop is not said",)),
                ("claim_left", "kept_stopped", True, ("claimed",)),
                ("stopped_archive", "kept_stopped", True, ("an archive was left",)),
                ("stopped_archive", "kept_stopped", False, ("an archive was left",)),
                ("shows_early", "kept_stopped", True, ("a channel said a first picture",)),
                ("shows_early", "kept_outputs", True, ("the channels that said a first picture",)),
                ("stitched_missing", "kept_stopped", True, ("the archives written",)),
                ("kept_outputs_refused", "kept_stopped", True, ("the launch ended before a record",)),
                # The panorama into the sink that discards on a kept graph: the calibration made once, the
                # pairs as each program counts a kept graph's, no track and no archive.
                ("missing_stage", "kept_panorama", True, ("the stages",)),
                ("mask_twice", "kept_panorama", False, ("a stage completed more than once", "rink-mask")),
                ("kept_at_limit", "kept_panorama", True, ("the pairs against the line's limit",)),
                ("kept_past_limit", "kept_panorama", False, ("the pairs against the line's limit",)),
                ("tracks_in_panorama", "kept_panorama", True, ("the track observations",)),
                ("archive_written", "kept_panorama", False, ("an archive was written",)),
                # A kept graph under the monitor, paused with the scoreboard layout's variable: the pause keeps
                # a description and a picture, whose size both name; the mask is made alone; the corners and
                # the maps stay.
                ("layout_keeps_nothing", "kept_layout_picture", True, ("what the pause kept",)),
                ("layout_keeps_nothing", "kept_layout_picture", False, ("what the pause kept",)),
                ("layout_no_picture", "kept_layout_picture", True, ("what the pause kept",)),
                ("layout_no_picture", "kept_layout_picture", False, ("what the pause kept",)),
                ("layout_other_size", "kept_layout_picture", True, ("the picture's size",)),
                ("layout_other_source", "kept_layout_picture", False, ("the description of the picture",)),
                ("pause_says_pairs", "kept_layout_picture", True, ("a pair was said while the process was paused",)),
                ("pause_fails", "kept_layout_picture", True, ("the pause failed",)),
                ("pause_fails", "kept_layout_picture", False, ("the pause failed",)),
                ("resume_twice", "kept_layout_picture", False, ("the acknowledgments",)),
                ("mask_solves", "kept_layout_picture", True, ("the stages of a mask alone",)),
                ("mask_replaces_maps", "kept_layout_picture", False, ("the launch replaced the maps",)),
                ("retime_ignored", "kept_layout_picture", True, ("-00:00:01",)),
                ("monitor_archives", "kept_layout_picture", True, ("an archive was written",)),
                ("picture_unfitted", "kept_layout_picture", False, ("the size of the channel's first picture",)),
                ("no_draw", "kept_layout_picture", True, ("the pictures the channel drew",))):
            refused(fault, case, application, *named)

        # A fault leaves the cases it has no part in alone: the refusals above are the fault's.
        accepted("mask_only", False, "a forced launch that keeps its owner, in a launch that is not forced",
                 "forced_keeps")
        accepted("stopped", False, "a reference that is ignored, in a launch that is stopped", "reference_ignored")
        # A case that is none.
        for none in ("calibrated", "none"):
            try:
                play(none, False)
            except AssertionError as error:
                expect("no such case" in str(error), "%s: refused as no case: %s" % (none, error))
            else:
                expect(False, "%s: refused as no case" % none)

    # A test that is killed leaves no launch behind: a launch is a session of its own, and ends with the test
    # that made it all the same (AmdProgramLifecycleTest.py, launched_apart).
    left = module.left_by_a_killed_test(
        Path(__file__).with_name("AmdCalibrationCases.py"), "cases.play(args, env, patience=120)")
    expect(not left, "a launch whose test is killed ends with it: left %s" % left)

    print("%d cases played, %d failed expectations" % (count[0], len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
