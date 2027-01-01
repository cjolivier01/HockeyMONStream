"""The main window's lines that calibrate, as cases, on a stand-in program: no GPU, no recording and no tool.

AmdWindowCalibrationCases.py is what says, on real hardware, that the line the desktop's main window writes
for a calibration it has still to make is calibrated and played: by the AMD launcher, and by the one
application in its own role. This holds the cases themselves: to a program that takes the window's line as
each of the two does (AmdWindowCalibrationStandIn.py), which every case has to accept in both roles, and to
the same program doing one thing wrong, which the case named beside each fault has to refuse, for the reason
named. It also holds the lines the cases launch to the window's words: every word of a case's line is a word
of the list (amd_sides/WindowLine.py), and a line that calibrates has the calibration's words and variables.
The one line of a case that is no line of the window's is the cleaner's, by which the Restart's case asks for
the cleanup the window runs in its own process: it is held to its six words.
"""

import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import shlex
import shutil
import sys
import tempfile

START = "60"


def cases():
    here = str(Path(__file__).parent)
    if here not in sys.path:
        sys.path.insert(0, here)
    spec = importlib.util.spec_from_file_location(
        "window_calibration_cases", Path(__file__).with_name("AmdWindowCalibrationCases.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def program(directory, name, answers, application, tables, windows, fault=None):
    """A launcher for the stand-in in one role, with one fault or none: a shell's line, so that the name of
    the interpreter stands in a file and not in a first line the kernel cuts short."""
    told = dict(application=application, fault=fault, pace=0.002, answers=answers, holds=None, tables=tables,
                windows=windows)
    path = directory / name
    path.write_text("#!/bin/sh\nWINDOW_STAND_IN={} exec {} -B {} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdWindowCalibrationStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def baseline_file():
    """The baseline the window fills an untouched control from: the rule's data, or the checkout's."""
    places = []
    if os.environ.get("TEST_SRCDIR"):
        places.append(Path(os.environ["TEST_SRCDIR"]) / (os.environ.get("TEST_WORKSPACE") or "_main") / "configs")
    here = Path(__file__).resolve().parent
    places += [directory / "configs" for directory in [here, *here.parents]]
    for place in places:
        if (place / "baseline.yaml").is_file():
            return place / "baseline.yaml"
    raise AssertionError(("no baseline", [str(place) for place in places[:4]]))


def the_tables():
    """The start-up's two tables of a launch that calibrates, read from their headers: the rule's data, or the
    files beside this one."""
    here = Path(__file__).resolve().parent
    spec = importlib.util.spec_from_file_location("window_tables", here / "amd_sides" / "WindowTables.py")
    reader = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(reader)
    return reader.read(here / "amd_sides" / "WindowCalibration.h", here / "amd_sides" / "CalibrationLaunch.h")


def main():
    module = cases()
    calibration, window = module.calibration, module.window
    failures = []
    tables = the_tables()

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    with tempfile.TemporaryDirectory(prefix="window-calibration-case-") as scratch:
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
        # The window's configuration root: the baseline, and a structural file, which no stand-in reads.
        configs = scratch / "configs"
        configs.mkdir()
        shutil.copy(baseline_file(), configs / "baseline.yaml")
        (configs / "ds_hockey_app_config.yaml").write_text("pipeline: {}\n")
        os.environ["HM_CONFIG_ROOT"] = str(configs)
        for name in ("HSTREAM_AMD_TEST_MODEL_CACHE", "HSTREAM_AMD_TEST_LOGS", "HSTREAM_AMD_TEST_KEEP"):
            os.environ.pop(name, None)
        programs = scratch / "programs"
        programs.mkdir()
        count = [0]

        # What the stand-in reads of a role's answers in the calibration's table.
        read = ("state", "stale", "pending_owner", "interrupted", "mask_only", "forced_owner", "completed",
                "reference_edit", "past_end", "choice_edit", "reference_count", "maps_gone", "shown", "unmasked",
                "restart")

        def answers_of(role):
            return {key: calibration.ANSWERS[role][key] for key in read if key in calibration.ANSWERS[role]}

        lines = []
        launched = module.launches().play

        def recorded(args, env, *rest, **named):
            lines.append((list(args), dict(env)))
            return launched(args, env, *rest, **named)

        module.launches().play = recorded

        def play(case, application, fault=None, told=tables, patience=60):
            count[0] += 1
            role = "one" if application else "launcher"
            cli = program(programs, "%s-%s-%d" % (role, fault or "plays", count[0]), answers_of(role), application,
                          told, module.ANSWERS[role], fault)
            # A stand-in's pauses are short, and its launches that are sent commands are read in step.
            context = module.prompts.Context(cli, application, source, START, scratch / ("run-%d" % count[0]),
                                             str(snapshot), patience=patience,
                                             pace=calibration.Pace(still=0.2, quiet=0.2, settle=0.2, key_quiet=0.3))
            context.windows = module.ANSWERS[context.role]
            context.in_step = True
            with contextlib.redirect_stdout(io.StringIO()):
                return module.play_case(context, case)

        def accepted(case, application, what, fault=None):
            try:
                return play(case, application, fault)
            except AssertionError as refused:
                expect(False, "%s: %s is accepted: %s" % (what, case, str(refused)[:1500]))
            return None

        def refused(fault, case, application, *named, patience=60):
            role = "the one application" if application else "the launcher"
            try:
                play(case, application, fault, patience=patience)
            except AssertionError as error:
                said = str(error)
                expect(all(word in said for word in named),
                       "%s in %s's role: %s refuses it for %s: %s" % (fault, role, case, named, said[:700]))
            else:
                expect(False, "%s in %s's role: %s refuses it" % (fault, role, case))

        # A program that takes the window's line as each of the two does is accepted by every case.
        found = {}
        for case in module.CASES:
            for application in (False, True):
                role = "one" if application else "launcher"
                at = len(lines)
                found[case, role] = accepted(case, application, "the %s's role" % role)
                # THE LINES. Every word a case launches is a word of the window's list, each line that
                # calibrates names the window's owner by its word and by its variable, and the line's
                # variables are the list's.
                stems = [word.literal.split("%1")[0] for word in window.WORDS]
                names = ({variable.name for variable in window.VARIABLES}
                         | {name for _, name, _, _, _ in window.OTHER_VARIABLES} | set(window.INHERITED))
                # The cleanup of a Restart is asked for by the cleaner's line, between the case's two
                # launches: the game, the word, the owner the forced line names, and the structural file.
                cleaners = [(args[1:], env) for args, env in lines[at:] if "--clean" in args]
                expect(["--clean" in args for args, _ in lines[at:]] == (
                    [False, True, False] if case in ("restart", "kept_restart") else [False]),
                       "%s: the cleaner's line stands between the two launches of a Restart alone" % case)
                # Every launch carries the scoreboard layout's variable as the window sets it: a directory of
                # the case's own, which the launch leaves empty.
                for args, env in lines[at:]:
                    frames = env.get(window.LAYOUT_FRAMES)
                    expect(bool(frames) and Path(frames).is_dir() and Path(frames).parent.name.startswith("run-")
                           and not any(Path(frames).iterdir()),
                           "%s: a launch carries the layout's variable, a directory of the case's own, and "
                           "leaves it empty: %s" % (case, frames))
                for words, env in cleaners:
                    owner = env.get("HSTREAM_CALIBRATION_INVALIDATION_ID")
                    forced = [args for args, _ in lines[at:] if "--force-reconfigure" in args]
                    expect(len(words) == 6 and words[:3] == ["-g", "game", "--clean"] and owner
                           and words[3] == "--clean-expected-invalidation-id=" + owner and words[4] == "-c"
                           and words[5].endswith("ds_hockey_app_config.yaml")
                           and all(words[3] in args for args in forced),
                           "%s: the cleaner's line is the game, the word, the Restart's owner and the "
                           "structural file: %s" % (case, words))
                lines[at:] = [(args, env) for args, env in lines[at:] if "--clean" not in args]
                for args, env in lines[at:]:
                    words = args[1:]
                    for word in words:
                        if word in ("twin", "game") or word.endswith("ds_hockey_app_config.yaml"):
                            continue
                        known = any(word.startswith(stem) and (stem.endswith("=") or stem == word
                                                               or not stem.startswith("--options="))
                                    for stem in stems)
                        control = word.startswith("--options=") and (
                            word[len("--options="):].split("=")[0] in window.CALIBRATING_CONTROLS)
                        expect(known or control, "%s: the word %s is a word of the window's list" % (case, word))
                    owner = [word.split("=", 1)[1] for word in words
                             if word.startswith("--clean-expected-invalidation-id=")]
                    expect(len(owner) == 1 and env.get("HSTREAM_CALIBRATION_INVALIDATION_ID") == owner[0]
                           and env.get("HSTREAM_CALIBRATION_PENDING") == "1"
                           and env.get("HSTREAM_CALIBRATION_START_STAGE") == "input"
                           and env.get("HM_STITCH_CALIBRATION_FRAME_COUNT") == "4"
                           and env.get("HM_MAX_CONTROL_POINTS") == "1500",
                           "%s: the line names the window's owner, and its variables a pending calibration" % case)
                    expect(not any(word.startswith("-t") for word in words), "%s: the line has no limit" % case)
                    # What the case gives the launch beside what this test's own environment holds.
                    held = [name for name in env if name.startswith(("HM_", "HSTREAM_")) and name not in names
                            and os.environ.get(name) != env[name]
                            and name not in ("HM_GAME_DIR", "HM_OUTPUT_WORK_DIR", "HSTREAM_USER_CONFIG_SNAPSHOT",
                                             "HSTREAM_AMD_PREVIEW_OFFSCREEN")]
                    expect(not held, "%s: the launch's variables are the list's: %s" % (case, held))
                if case == "sensors":
                    expect(["--options=stitching.sync_method=imu" in args for args, _ in lines[at:]] == [True],
                           "sensors: the line names the sensors as the method")
                forced = ["--force-reconfigure" in args for args, _ in lines[at:]]
                expect(forced == ([False, True] if case in ("restart", "kept_restart") else [False]),
                       "%s: Restart Stage's word on the forced line alone: %s" % (case, forced))
                # The cases of a graph the application keeps play from the recording's beginning, whatever
                # start the cases are given, under the embedded windows, with both dialogs on: the panorama's
                # line under the stitched monitor, or Program's under its preview with the ice mask's review.
                if case.startswith("kept_"):
                    for args, env in lines[at:]:
                        panorama = "--stitching-calibration-only" in args
                        shown = "--ui-preview-active=" + ("stitched" if panorama else "program")
                        expect("--start-time=00:00:00" in args and "--enable-sinks=RENDER" in args and shown in args
                               and "--render-realtime" not in args and "--options=playback.realtime=false" in args
                               and env.get("HSTREAM_RINK_LEVELING_FLOW") == "1"
                               and env.get("HSTREAM_PROJECTION_CROP_FLOW") == "1"
                               and (env.get("HSTREAM_RINK_MASK_PAINT_FLOW") == "1") == (case == "kept_program")
                               and panorama == (case != "kept_program"),
                               "%s: the window's line from the recording's beginning, not paced, under its "
                               "preview, with its dialogs on: %s" % (case, args))
                # Restart Stage forces in Stitching Calibration mode alone.
                expect(all("--stitching-calibration-only" in args for args, _ in lines[at:] if
                           "--force-reconfigure" in args), "%s: a forced line is the panorama's" % case)
        expect(len(module.CASES) == 9, "nine cases")
        # What a case found is each program's own where the table says so: both play the line at eight bits
        # by the box, the application at eight bits and the launcher at ten.
        for role, said in (("launcher", 0), ("one", 1)):
            got = found.get(("eight_bits", role)) or {}
            expect("frames" in got and got.get("prompts") == ["leveling", "crop"]
                   and got.get("kept") == module.ANSWERS[role]["kept"] and len(got.get("precision") or ()) == said,
                   "eight_bits in the %s's role: %s" % (role, got))
        expect(module.ANSWERS["one"]["kept"] != module.ANSWERS["launcher"]["kept"],
               "the two programs keep the frame of a rink mask at eight bits by the box in two formats")
        for case, asked in (("new_discard", ["leveling", "crop"]), ("new_preview", ["leveling", "crop"]),
                            ("restart", ["leveling"]), ("kept_stitched", ["leveling", "crop"]),
                            ("kept_restart", ["leveling"]), ("kept_program", ["leveling", "crop", "paint"])):
            for role in ("launcher", "one"):
                expect((found.get((case, role)) or {}).get("prompts") == asked,
                       "%s in the %s's role was asked %s: %s" % (case, role, asked, found.get((case, role))))
        for role in ("launcher", "one"):
            expect((found.get(("new_stitched", role)) or {}).get("prompts") == [],
                   "new_stitched in the %s's role was asked nothing" % role)
            got = found.get(("sensors", role)) or {}
            expect(got.get("synchronized") is None and got.get("status") == module.ANSWERS[role]["sensors_status"]
                   and module.NO_OFFSET in (got.get("said") or ""),
                   "sensors in the %s's role ends in the library's words: %s" % (role, got))

        # A launch that is paused twice: where the pause sent during the solve is prepared, and what each
        # pause keeps, are each program's own.
        for case, line in (("kept_stitched", "stitched"), ("kept_program", "program")):
            for role in ("launcher", "one"):
                got, paused = found.get((case, role)) or {}, module.ANSWERS[role]["paused"]
                expect(got.get("place") == paused["place"] and got.get("kept") == list(paused[line]),
                       "%s in the %s's role: the pause's place and what each pause kept: %s" % (case, role, got))
        expect(module.ANSWERS["one"]["paused"]["place"] == "at once"
               and module.ANSWERS["launcher"]["paused"]["place"] == "behind",
               "the application prepares a pause sent during a solve at once, the launcher behind the calibration")

        for fault, case, application, named in (
                # What every launch is held to.
                ("claim_left", "new_discard", False, ("claimed",)),
                ("leaves_a_process", "new_discard", True, ("a process is left",)),
                ("miopen_error", "new_preview", False, ("MIOpen could not keep its kernels",)),
                ("status", "new_discard", True, ("the status", "3")),
                # The launch plays until it is told to stop, and counts the pairs it said.
                ("ends_by_itself", "new_discard", False, ("the pairs",)),
                ("ends_by_itself", "new_stitched", True, ("the pairs",)),
                ("fewer_pairs", "new_discard", True, ("the last record",)),
                ("fewer_pairs", "restart", False, ("the last record",)),
                # The calibration is made, under the window's owner, with the window's count.
                ("missing_stage", "new_discard", False, ("the stages",)),
                ("stage_twice", "new_discard", True, ("a stage completed more than once",)),
                ("one_pair", "new_discard", False, ("the solve's pairs",)),
                ("one_pair", "new_stitched", True, ("the solve's pairs",)),
                ("pass_says_pairs", "new_discard", True, ("a pair was reported before the calibration",)),
                # Each prompt is asked, once, where its variable asks, and its answer is in the game.
                ("leveling_unasked", "new_discard", False, ("the stages",)),
                ("crop_unasked", "new_discard", True, ("the prompts' records",)),
                ("crop_unasked", "new_preview", False, ("the prompts' records",)),
                ("asks_twice", "new_preview", True, ("asked beyond the case's answers",)),
                ("answer_ignored", "new_discard", True, ("the leveling's angles in the game",)),
                ("crop_ignored", "new_preview", False, ("the crop in the game",)),
                # The crop is not asked again for a geometry the game holds as reviewed.
                ("crop_always", "restart", False, ("the prompts' records",)),
                ("crop_always", "restart", True, ("the prompts' records",)),
                # The cleanup of a Restart: the cleaner ends well, removes the calibration's files and
                # leaves the mark to the window.
                ("cleaner_keeps", "restart", False, ("the cleanup left files of the calibration",)),
                ("cleaner_keeps", "restart", True, ("the cleanup left files of the calibration",)),
                ("cleaner_fails", "restart", False, ("the cleanup for the owner of the Restart", "the status")),
                ("cleaner_fails", "restart", True, ("the cleanup for the owner of the Restart", "the status")),
                ("cleaner_marks", "restart", False, ("the cleaner marked the cleanup itself",)),
                ("cleaner_marks", "restart", True, ("the cleaner marked the cleanup itself",)),
                # The window's forced line names its owner, and the calibration is saved under it.
                ("restart_owner_replaced", "restart", False, ("the window's owner was replaced",)),
                ("restart_owner_replaced", "restart", True, ("the window's owner was replaced",)),
                ("directory_left", "new_discard", False, ("a prompt's directory is left",)),
                # A preview under the window's channels says its first picture once.
                ("retired_shows", "new_stitched", True, ("the preview's first picture",)),
                # Eight bits by the box: the line is played, and each program's precision is its own: what the
                # application says of it with every graph, and the format of the frame the mask keeps.
                ("eight_bits_refused", "eight_bits", True, ("the line was refused",)),
                ("precision_unsaid", "eight_bits", True, ("the record of the stitch's precision",)),
                ("precision_of_the_cameras", "eight_bits", True, ("the record of the stitch's precision",)),
                ("precision_ignored", "eight_bits", True, ("the record of the stitch's precision",)),
                ("launcher_at_eight", "eight_bits", False, ("the record of the stitch's precision",)),
                ("kept_in_the_other_format", "eight_bits", True, ("the format of the frame the rink mask keeps",)),
                ("kept_in_the_other_format", "eight_bits", False, ("the format of the frame the rink mask keeps",)),
                ("kept_frame_missing", "eight_bits", True, ("the format of the frame the rink mask keeps",)),
                # Where the first pair lies, and the calibration saved as complete.
                ("first_pair_elsewhere", "new_discard", True, ("the first pair",)),
                ("first_pair_elsewhere", "new_stitched", False, ("the first pair",)),
                ("saved_pending", "new_discard", False, ("the saved state",)),
                ("saved_pending", "new_preview", True, ("the saved state",)),
                # The sensors alone: the library's sentence and the role's status, or a calibration that is
                # synchronized by them and by nothing else.
                ("sensors_silent", "sensors", False, ("the library's sentence",)),
                ("sensors_silent", "sensors", True, ("the library's sentence",)),
                ("sensors_status", "sensors", False, ("the status",)),
                ("sensors_status", "sensors", True, ("the status",)),
                ("sensors_no_record", "sensors", False, ("the record of a calibration that failed",)),
                ("sensors_record_twice", "sensors", False, ("the record of a calibration that failed",)),
                ("sensors_record_twice", "sensors", True, ("the record of a calibration that failed",)),
                ("sensors_calibrates", "sensors", False, ("synchronized by another method",)),
                ("sensors_calibrates", "sensors", True, ("synchronized by another method",)),
                # The scoreboard layout's variable: a line that calibrates is taken with it, and a launch that
                # was never paused keeps no picture in its directory.
                ("layout_refused", "new_discard", True, ("the line was refused",)),
                ("layout_refused", "restart", True, ("the line was refused",)),
                ("layout_frame_kept", "new_discard", False, ("kept a picture for the layout",)),
                ("layout_frame_kept", "new_stitched", True, ("kept a picture for the layout",)),
                ("layout_frame_kept", "sensors", False, ("kept a picture for the layout",)),
                # The launch that ends there leaves the game pending under the window's owner, without maps.
                ("sensors_takes_the_owner", "sensors", False, ("no longer pending under the window's owner",)),
                ("sensors_takes_the_owner", "sensors", True, ("no longer pending under the window's owner",)),
                ("sensors_leaves_maps", "sensors", False, ("maps were made",)),
                ("sensors_leaves_maps", "sensors", True, ("maps were made",)),
                ("claim_left", "sensors", True, ("claimed",)),
                # FROM THE RECORDING'S BEGINNING. The pairs begin with the program's own pair, and the
                # application says that it kept its graph.
                ("kept_from_first", "kept_stitched", True, ("the pair the records begin with",)),
                ("kept_from_last", "kept_stitched", False, ("the pair the records begin with",)),
                ("kept_from_first", "kept_program", True, ("the pair the records begin with",)),
                ("first_pair_elsewhere", "kept_restart", False, ("the pair the records begin with",)),
                ("graph_unsaid", "kept_stitched", True, ("the restart's own record of its graph",)),
                ("graph_rebuilt", "kept_restart", True, ("the restart's own record of its graph",)),
                ("graph_rebuilt", "kept_program", True, ("the restart's own record of its graph",)),
                # The line is taken with the layout's variable and with its prompts, and is played.
                ("layout_refused", "kept_stitched", True, ("the line was refused",)),
                ("layout_refused", "kept_restart", True, ("the line was refused",)),
                ("layout_refused", "kept_program", True, ("the line was refused",)),
                ("layout_frame_kept", "kept_restart", True, ("kept a picture for the layout",)),
                ("crop_unasked", "kept_restart", True, ("the prompts' records",)),
                ("crop_always", "kept_restart", True, ("the prompts' records",)),
                ("answer_ignored", "kept_restart", False, ("the leveling's angles in the game",)),
                ("one_pair", "kept_restart", False, ("the solve's pairs",)),
                ("restart_owner_replaced", "kept_restart", True, ("the window's owner was replaced",)),
                ("saved_pending", "kept_stitched", False, ("the saved state",)),
                ("fewer_pairs", "kept_program", True, ("the last record",)),
                # The shown channel says its first picture once, behind the last prompt, at its picture's size,
                # and draws it.
                ("shows_early", "kept_restart", True, ("the preview's first picture",)),
                ("picture_unfitted", "kept_stitched", True, ("the size of the channel's first picture",)),
                ("picture_unfitted", "kept_program", False, ("the size of the channel's first picture",)),
                ("no_draw", "kept_restart", True, ("the pictures the channel drew",)),
                ("budget_unsaid", "kept_program", True, ("the budget of one preview",)),
                # A rink mask of the first frame by the game's own settings is made, and no other.
                ("mask_time_of_the_line", "kept_program", False, ("the mask's frame",)),
                ("unmarked", "kept_program", True, ("reviewed",)),
                # The pauses: acknowledged, each once; nothing said of a pause that failed; what each keeps;
                # and no pair while the process is paused.
                ("pause_fails", "kept_stitched", True, ("a pause failed",)),
                ("pause_fails", "kept_program", False, ("a pause failed",)),
                ("resume_twice", "kept_stitched", False, ("the acknowledgments",)),
                ("resume_twice", "kept_program", True, ("the acknowledgments",)),
                ("pause_keeps_nothing", "kept_stitched", True, ("what the pause kept",)),
                ("pause_keeps_nothing", "kept_program", False, ("what the pause kept",)),
                ("pause_other_words", "kept_stitched", True, ("what the pause kept",)),
                ("pause_other_words", "kept_stitched", False, ("what the pause kept",)),
                ("pause_other_words", "kept_program", True, ("what the pause kept",)),
                ("pause_names_a_source", "kept_stitched", False, ("what the pause kept",)),
                ("pause_keeps_a_picture", "kept_program", True, ("what the pause kept",)),
                ("pause_says_pairs", "kept_stitched", True, ("a pair was said while the process was paused",)),
                ("pause_says_pairs", "kept_program", False, ("a pair was said while the process was paused",))):
            refused(fault, case, application, *named)
        # A pause sent during a solve that is prepared in the other program's place: every step is taken, and
        # the place is the role's own.
        refused("pause_other_place", "kept_stitched", True, "a pause sent during a solve is prepared at once")
        refused("pause_other_place", "kept_stitched", False,
                "a pause sent during a solve is prepared behind the calibration")
        refused("pause_other_place", "kept_program", True, "a pause sent during a solve is prepared at once")
        # A host's other pace is no fault: the application's solve comes to its first prompt before the
        # application has read the resume of the pause it prepared, and the case answers it there.
        for case in ("kept_stitched", "kept_program"):
            more = ["asked"] * (2 if case == "kept_program" else 1)
            got = accepted(case, True, "a prompt asked ahead of the first pause's resume", fault="asks_while_paused")
            expect(bool(got) and got.get("place") == "at once"
                   and got.get("order") == ["prepared", "asked", "resumed"] + more,
                   "%s with a prompt asked ahead of the first pause's resume: %s" % (case, got))
            # At the stand-in's own pace the resume is read first, and the launcher's prompts come first.
            expect((found.get((case, "one")) or {}).get("order") == ["prepared", "resumed", "asked"] + more
                   and (found.get((case, "launcher")) or {}).get("order") == ["asked"] + more + ["prepared", "resumed"],
                   "%s: the order behind the first pause's command is each program's own: %s, %s"
                   % (case, (found.get((case, "one")) or {}).get("order"),
                      (found.get((case, "launcher")) or {}).get("order")))
        # Nor is the other notation a fault: a program whose detector was compiled ahead of its prompts writes
        # an answer's numbers with seventeen decimals, and the case reads them as numbers.
        for case, application in (("kept_program", True), ("kept_stitched", False), ("new_preview", True)):
            accepted(case, application, "an answer's numbers in fixed notation", fault="fixed_notation")
        refused("record_other_angle", "kept_program", True, "the angles")
        refused("record_other_edge", "kept_restart", True, "the crop")
        # The launcher reads nothing while it calibrates, and is the same launch at that pace.
        got = accepted("kept_stitched", False, "the launcher at the host's other pace", fault="asks_while_paused")
        expect(bool(got) and got.get("order") == ["asked", "asked", "prepared", "resumed"],
               "the launcher at the host's other pace: %s" % got)
        # The tables are the start-up's own. An application whose table lacks a key the window's line names
        # refuses the line for it before it takes the game, and every case that calibrates fails on that: the
        # label's key, which the parser makes of a word the window writes on every line; a key of both lines;
        # and a key of Program's line alone, which the panorama's line does not name.
        def without(key):
            return {name: [held for held in keys if held != key] for name, keys in tables.items()}

        for key, plays_on in (("output.label", ("new_discard", "new_stitched", "restart")),
                              ("video_out.tone.exposure", ("new_discard", "new_preview", "new_stitched")),
                              ("rink.tracking.cam_ignore_referees", ("new_discard", "new_preview"))):
            expect(any(key in keys for keys in tables.values()), "the tables hold %s" % key)
            for case in plays_on:
                try:
                    play(case, True, None, without(key))
                except AssertionError as error:
                    expect("the line was refused" in str(error) and ("name %s," % key) in str(error),
                           "%s by an application whose tables lack %s fails for the refusal: %s"
                           % (case, key, str(error)[:500]))
                else:
                    expect(False, "%s by an application whose tables lack %s fails" % (case, key))
        for case in ("new_stitched", "restart"):
            try:
                play(case, True, None, without("rink.tracking.cam_ignore_referees"))
            except AssertionError as error:
                expect(False, "%s: the panorama's line names no key of Program's line alone: %s"
                       % (case, str(error)[:500]))
        # The launcher reads no table.
        try:
            play("new_discard", False, None, without("output.label"))
        except AssertionError as error:
            expect(False, "the launcher reads no table: %s" % str(error)[:500])

        # Where the cases keep a launch's output (HSTREAM_AMD_TEST_LOGS), each launch is kept twice: as it was
        # read, and with every line behind the time it was read at.
        kept = scratch / "kept"
        kept.mkdir()
        os.environ["HSTREAM_AMD_TEST_LOGS"] = str(kept)
        try:
            accepted("restart", True, "with the launches' output kept")
        finally:
            del os.environ["HSTREAM_AMD_TEST_LOGS"]
        names = sorted(path.name for path in kept.iterdir())
        expect(names == ["%02d-restart-one.%s" % (launch, kind) for launch in (1, 2, 3)
                         for kind in ("log", "timed.log")],
               "the two launches of a case and the cleanup between them are kept, each twice: %s" % names)
        for name in names:
            lines = (kept / name).read_text().splitlines()
            pairs = [line for line in lines if " HSTREAM_AMD_FRAME " in " " + line]
            if name.startswith("02-"):
                expect(not pairs and any("Removed " in line for line in lines),
                       "%s holds the cleanup, which plays nothing: %s" % (name, lines[:3]))
            else:
                expect(len(pairs) >= module.STOPPED_AFTER, "%s holds the launch's pairs: %d" % (name, len(pairs)))
            if name.endswith(".timed.log"):
                times = [line.split(" ", 1)[0] for line in lines if line.strip()]
                expect(times and all(time.replace(".", "", 1).isdigit() for time in times)
                       and [float(time) for time in times] == sorted(float(time) for time in times),
                       "%s has a time before every line, in their order: %s" % (name, times[:3]))

        # The stitched case is of a start behind the recording's beginning, and says so of another.
        context = module.prompts.Context(program(programs, "one-from-the-beginning", answers_of("one"), True, tables,
                                                 module.ANSWERS["one"]), True, source, "0", scratch / "run-beginning",
                                         str(snapshot), patience=60)
        context.windows = module.ANSWERS["one"]
        try:
            with contextlib.redirect_stdout(io.StringIO()):
                module.play_case(context, "new_stitched")
        except AssertionError as error:
            expect("from behind the recording's beginning" in str(error),
                   "new_stitched from the recording's beginning is no case: %s" % error)
        else:
            expect(False, "new_stitched from the recording's beginning is no case")

        # A case that is none.
        try:
            play("none", False)
        except AssertionError as error:
            expect("no such case" in str(error), "none: refused as no case: %s" % error)
        else:
            expect(False, "none: refused as no case")

    print("%d cases played, %d failed expectations" % (count[0], len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
