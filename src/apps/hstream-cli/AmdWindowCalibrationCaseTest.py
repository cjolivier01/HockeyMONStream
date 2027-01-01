"""The main window's lines that calibrate, as cases, on a stand-in program: no GPU, no recording and no tool.

AmdWindowCalibrationCases.py is what says, on real hardware, that the line the desktop's main window writes
for a calibration it has still to make is calibrated and played: by the AMD launcher, and by the one
application in its own role. This holds the cases themselves: to a program that takes the window's line as
each of the two does (AmdWindowCalibrationStandIn.py), which every case has to accept in both roles, and to
the same program doing one thing wrong, which the case named beside each fault has to refuse, for the reason
named. It also holds the lines the cases launch to the window's words: every word of a case's line is a word
of the list (amd_sides/WindowLine.py), and a line that calibrates has the calibration's words and variables.
The one line of a case that is no line of the window's is the cleaner's, by which the Restart's case asks for
the cleanup the window runs in its own process: it is held to its six words. A managed run stands under a
finalizer's stand-in (AmdPromptStandIn.py --finalize), which a fault named `finalizer:WHAT` makes do one thing
wrong.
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
# The launches of a case that has more than one, without a Restart's cleaner; which of a case's launches are of
# a calibration still to make, where that is not its one launch; and which are managed runs, where any is.
LAUNCHES = dict(turned_stitched=2, whole_stop=2)
PENDING = dict(restart=[True, True], turned_stitched=[True, False], whole_stop=[True, False],
               kept_restart=[True, True], kept_restart_corners=[True, True])
# The cases that restart a stage: two launches with the cleaner's line between them.
RESTARTS = ("restart", "kept_restart", "kept_restart_corners")
MANAGED = dict(whole_play=[True], whole_archive=[True], whole_stop=[True, True], view_board=[True],
               whole_off=[True], whole_off_archive=[True], view_corners=[True], view_auto=[True], whole_begin=[True])
# How long the application's page stands open in `whole_begin` here: the cases' own is a minute and a half.
STANDS = 0.6
# What a pending launch's four variables say, where that is not a calibration from its input with the
# baseline's two numbers: a saved view edit is pending from the stage that frames, with the saved
# calibration's own numbers.
VARIABLES = dict(view_board=["1", "canvas", "1", "1500"], view_corners=["1", "canvas", "1", "1500"],
                 view_auto=["1", "canvas", "1", "1500"])
# The canvas the stand-in frames a request under Auto crop to (AmdWindowCalibrationStandIn.py, AUTO_CROPPED).
AUTO_CROPPED = (447, 90)
# A saved request to frame an alignment again, as far as the cases and the stand-in read one the desktop
# staged: the settings, and the calibration's files. The desktop's Save writes the Playback start its control
# holds, the baseline's, and the board's corners as nobody's.
STAGED_VIEW = """game:
  videos:
    left: [a.mp4]
    right: [b.mp4]
  stitching:
    frame_offsets: {left: 1.25, right: 0}
hstream_ui:
  show_crop_dialog: true
  show_leveling_dialog: true
  stitching_calibration:
    status: pending
    rink_mask_status: pending
    stale_from: canvas
    invalidation_id: the-view
    control_points: 1500
    frame_count: 1
    reframe:
      version: 1
      source_owner: the-solve
      desired_owner: the-view
      desired_view: {max_output_width: 1536}
stitching:
  calibration_frame_count: 1
  max_output_width: 1536
rink:
  mask_frame:
    selection: "-00:00:01"
  scoreboard:
    perspective_polygon: null
  stitched_output_generation: the output of the-solve
playback:
  start_seconds: 0
"""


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


def finalizer(directory, name, fault=None):
    """A launcher for the finalizer's stand-in (AmdPromptStandIn.py --finalize), with one fault or none."""
    path = directory / name
    path.write_text("#!/bin/sh\nFINALIZER_FAULT={} exec {} -B {} --finalize \"$@\"\n".format(
        shlex.quote(fault or ""), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdPromptStandIn.py")))))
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
        # The saved requests the desktop staged, as far as the cases that play one read them: the width brought
        # down, whose Save leaves the board's corners nobody's; and the same with Auto crop switched on, on a
        # base whose file held four real corners, which that Save keeps beside the request.
        kept = "perspective_polygon: %s" % json.dumps(module.CORNERS)
        assert STAGED_VIEW.count("perspective_polygon: null") == 1 and STAGED_VIEW.count("\nstitching:\n") == 1
        views = {module.STAGED_PLAN: STAGED_VIEW,
                 module.STAGED_AUTO: STAGED_VIEW.replace("perspective_polygon: null", kept).replace(
                     "\nstitching:\n", "\nstitching:\n  projection_framing: {auto_crop: true}\n", 1)}
        for plan, settings in views.items():
            staged = scratch / "staged" / plan / "_hockeymon"
            staged.mkdir(parents=True)
            (staged / "config.yaml").write_text(settings)
            for name in ("hm_project.pto", "mapping_0000.tif", "mapping_0001.tif", "seam_file.png",
                         "stitching_canvas_provenance", "stitching_generation_id", "rink_mask_0.png"):
                (staged / name).write_text("%s of the-solve\n" % name)
        os.environ[module.STAGED] = str(scratch / "staged")
        # The tool the cases call beside the program: an `ffprobe` that reads how many pictures the stand-in's
        # archive says it holds.
        tools = scratch / "tools"
        tools.mkdir()
        (tools / "ffprobe").write_text('#!/bin/sh\nfor last; do :; done\nsed -n "s/ pictures$//p" "$last"\n')
        (tools / "ffprobe").chmod(0o755)
        os.environ["PATH"] = str(tools) + os.pathsep + os.environ.get("PATH", "")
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
            # A fault named `finalizer:WHAT` is the finalizer's, and the program does nothing wrong.
            unpublished = fault.split(":", 1)[1] if fault and fault.startswith("finalizer:") else None
            fault = None if unpublished else fault
            cli = program(programs, "%s-%s-%d" % (role, fault or "plays", count[0]), answers_of(role), application,
                          told, module.ANSWERS[role], fault)
            # A stand-in's pauses are short, and its launches that are sent commands are read in step.
            context = module.prompts.Context(cli, application, source, START, scratch / ("run-%d" % count[0]),
                                             str(snapshot), patience=patience,
                                             pace=calibration.Pace(still=0.2, quiet=0.2, settle=0.2, key_quiet=0.3),
                                             finalizer=finalizer(programs, "finalizer-%d" % count[0], unpublished))
            context.windows, context.stands = module.ANSWERS[context.role], STANDS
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
                # THE LINES. Every word a case launches is a word of the window's list, each line names the
                # window's owner by its word and by its variable, a line of a calibration still to make has
                # the variables of one, and the line's variables are the list's.
                stems = [word.literal.split("%1")[0] for word in window.WORDS]
                names = ({variable.name for variable in window.VARIABLES}
                         | {name for _, name, _, _, _ in window.OTHER_VARIABLES} | set(window.INHERITED)
                         | {window.BINDING})
                # The cleanup of a Restart is asked for by the cleaner's line, between the case's two
                # launches: the game, the word, the owner the forced line names, and the structural file.
                cleaners = [(args[1:], env) for args, env in lines[at:] if "--clean" in args]
                expect(["--clean" in args for args, _ in lines[at:]] == (
                    [False, True, False] if case in RESTARTS
                    else [False] * LAUNCHES.get(case, 1)),
                       "%s: the cleaner's line stands between the two launches of a Restart alone" % case)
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
                managed = []
                for args, env in lines[at:]:
                    # A managed run's line stands behind its supervisor's words: the finalizer's, which a
                    # shell becomes once it has named its own process in the window's variable.
                    supervised = "--" in args
                    managed.append(supervised)
                    words = args[args.index("--") + 2:] if supervised else args[1:]
                    if supervised:
                        before = args[:args.index("--")]
                        shell = before.index("/bin/sh") if "/bin/sh" in before else -1
                        expect(shell >= 0 and before[shell + 1:shell + 4] == [
                            "-c", 'HSTREAM_UI_PARENT_PID=$$ exec "$@"', "supervised"]
                               and before[shell + 5:shell + 11:2] == ["--game-dir", "--work-root", "--run-id"],
                               "%s: a managed run's supervisor names itself as the launch's parent: %s"
                               % (case, before[shell:]))
                        run_directory = Path(before[before.index("--work-root") + 1]) / "game" / "runs" / before[
                            before.index("--run-id") + 1]
                        last = "--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir="
                        expect(words[-1] == last + str(run_directory) and env.get("HM_OUTPUT_WORK_DIR") == before[
                            before.index("--work-root") + 1],
                               "%s: the window's last word names the run's own directory, below the output root "
                               "the launch is given: %s" % (case, words[-1]))
                        expect(("--telemetry-only" in before) == (not any(
                            sink.startswith("ENCODE_") for word in words if word.startswith("--enable-sinks=")
                            for sink in word.split("=", 1)[1].split(","))),
                               "%s: a run for the telemetry alone where the line has no archive" % case)
                        binding = env.get(window.BINDING, "")
                        expect(len(binding) == 64 and all(digit in "0123456789abcdef" for digit in binding),
                               "%s: the failure analysis' binding is 64 hexadecimal digits: %s" % (case, binding))
                    # Every launch carries the scoreboard layout's variable as the window sets it, a launch
                    # that turns the saved output among them: a directory of the case's own, which the launch
                    # leaves empty.
                    frames = env.get(window.LAYOUT_FRAMES)
                    expect(bool(frames) and Path(frames).is_dir() and Path(frames).parent.name.startswith("run-")
                           and not any(Path(frames).iterdir()),
                           "%s: a launch carries the layout's variable, a directory of the case's own, and "
                           "leaves it empty: %s" % (case, frames))
                    for word in words:
                        if word in ("twin", "game") or word.endswith("ds_hockey_app_config.yaml"):
                            continue
                        known = any(word.startswith(stem) and (stem.endswith("=") or stem == word
                                                               or not stem.startswith("--options=")
                                                               or stem.endswith("."))
                                    for stem in stems)
                        control = word.startswith("--options=") and (
                            word[len("--options="):].split("=")[0] in window.CALIBRATING_CONTROLS)
                        expect(known or control, "%s: the word %s is a word of the window's list" % (case, word))
                    owner = [word.split("=", 1)[1] for word in words
                             if word.startswith("--clean-expected-invalidation-id=")]
                    expect(len(owner) == 1 and env.get("HSTREAM_CALIBRATION_INVALIDATION_ID") == owner[0],
                           "%s: the line names the window's owner by its word and its variable" % case)
                    pending = ("HSTREAM_CALIBRATION_PENDING", "HSTREAM_CALIBRATION_START_STAGE",
                               "HM_STITCH_CALIBRATION_FRAME_COUNT", "HM_MAX_CONTROL_POINTS")
                    if env.get("HSTREAM_CALIBRATION_PENDING"):
                        expect([env.get(name) for name in pending] == VARIABLES.get(case, ["1", "input", "4", "1500"]),
                               "%s: the variables of a pending calibration: %s" % (
                                   case, [env.get(name) for name in pending]))
                    else:
                        expect(not any(name in env for name in pending),
                               "%s: a line of a calibrated game has no variable of a pending calibration" % case)
                    expect(not any(word.startswith("-t") for word in words), "%s: the line has no limit" % case)
                    # What the case gives the launch beside what this test's own environment holds.
                    held = [name for name in env if name.startswith(("HM_", "HSTREAM_")) and name not in names
                            and os.environ.get(name) != env[name]
                            and name not in ("HM_GAME_DIR", "HM_OUTPUT_WORK_DIR", "HSTREAM_USER_CONFIG_SNAPSHOT",
                                             "HSTREAM_AMD_PREVIEW_OFFSCREEN")]
                    expect(not held, "%s: the launch's variables are the list's: %s" % (case, held))
                # The launches of a case, by whether each is pending and whether each is a managed run. A role
                # that refuses a line launches it all the same.
                waits = [bool(env.get("HSTREAM_CALIBRATION_PENDING")) for _, env in lines[at:]]
                expect(waits == PENDING.get(case, [True]), "%s: which launches calibrate: %s" % (case, waits))
                expect(managed == MANAGED.get(case, [False] * len(managed)),
                       "%s: which launches are managed runs: %s" % (case, managed))
                if case == "sensors":
                    expect(["--options=stitching.sync_method=imu" in args for args, _ in lines[at:]] == [True],
                           "sensors: the line names the sensors as the method")
                forced = ["--force-reconfigure" in args for args, _ in lines[at:]]
                expect(forced == ([False, True] if case in RESTARTS else [False] * len(forced)),
                       "%s: Restart Stage's word on the forced line alone: %s" % (case, forced))
                # The cases of a graph the application keeps play from the recording's beginning, whatever
                # start the cases are given, under the embedded windows, with both dialogs on: the panorama's
                # line under the stitched monitor, or Program's under its preview with the ice mask's review.
                if case.startswith("kept_"):
                    # The Restart of a game whose corners were chosen plays its forced line so: the game's own
                    # Play, at whose page the corners are chosen, is Program's into the sink that discards.
                    for args, env in [(args, env) for args, env in lines[at:]
                                      if case != "kept_restart_corners" or "--force-reconfigure" in args]:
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
        expect(len(module.CASES) == 22, "twenty-two cases")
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
                            ("kept_restart", ["leveling"]), ("kept_restart_corners", ["leveling"]),
                            ("kept_program", ["leveling", "crop", "paint"])):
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
        # The cases of the window's whole line. Each role's own answers are the table's: the application plays
        # the line that names the players' boxes and the launcher refuses it; a turn leaves the launcher's game
        # its mask, its still and its corners and the application's none of them; the application keeps a
        # timeline and says the binding's records, and the launcher neither.
        one, launcher = module.ANSWERS["one"], module.ANSWERS["launcher"]
        expect(one["named"] == ("plays",) and launcher["named"][0] == "refuses", "the two answers to new_named")
        expect((found.get(("new_named", "one")) or {}).get("prompts") == ["leveling", "crop"]
               and (found.get(("new_named", "launcher")) or {}).get("refused") == launcher["named"][1],
               "new_named: the application plays and the launcher refuses: %s %s" % (
                   found.get(("new_named", "one")), found.get(("new_named", "launcher"))))
        for role in ("launcher", "one"):
            got = found.get(("board_moved", role)) or {}
            expect(got.get("prompts") == ["leveling", "crop"] and got.get("board") == 14 and got.get("page"),
                   "board_moved in the %s's role: %s" % (role, got))
            got = found.get(("turned_stitched", role)) or {}
            keeps = module.ANSWERS[role]["turn_keeps"]
            expect(got.get("had") == dict(mask=True, still=True, corners=True)
                   and got.get("left") == dict(mask=keeps, still=keeps, corners=keeps) and got.get("frames", 0) >= 30,
                   "turned_stitched in the %s's role: %s" % (role, got))
            records = module.ANSWERS[role]["binding"]
            # The whole line with Render on and with Render off: the same calibration, page and publication.
            for case, archives in (("whole_play", False), ("whole_archive", True), ("whole_off", False),
                                   ("whole_off_archive", True)):
                got = found.get((case, role)) or {}
                published = got.get("published") or {}
                expect(got.get("prompts") == ["leveling", "crop"] and got.get("page")
                       and bool((got.get("binding") or {}).get("scopes")) == records
                       and (published.get("database") or {}).get("name") == "game_telemetry-1.db"
                       and bool(published.get("archives")) == archives
                       and bool(published.get("timeline")) == (archives and module.ANSWERS[role]["timeline"]),
                       "%s in the %s's role: %s" % (case, role, got))
            # The whole line from the recording's beginning: the line starts at nought, and the application's
            # page stood open for as long as its operator left it.
            got = found.get(("whole_begin", role)) or {}
            published = got.get("published") or {}
            expect(got.get("prompts") == ["leveling", "crop"] and got.get("page") and got.get("start") == 0
                   and got.get("stood", -1) >= (STANDS if role == "one" else 0)
                   and (published.get("database") or {}).get("name") == "game_telemetry-1.db"
                   and not published.get("archives"),
                   "whole_begin in the %s's role: %s" % (role, got))
            got = found.get(("whole_stop", role)) or {}
            stopped = dict(module.PAGE_STOP)
            expect(got.get("stopped") == stopped and got.get("frames", 0) >= 30
                   and ((got.get("published") or {}).get("archives") or {}).get("program", {}).get("pictures")
                   == got.get("frames"),
                   "whole_stop in the %s's role: %s" % (role, got))
        expect(one["turn_keeps"] != launcher["turn_keeps"] and one["timeline"] != launcher["timeline"]
               and one["binding"] != launcher["binding"], "the two programs' answers differ where the table says")
        for role in ("launcher", "one"):
            for case in ("view_board", "view_corners", "view_auto"):
                got = found.get((case, role)) or {}
                expect(got.get("stages") == ["canvas", "projection", "rink-mask"] and got.get("page")
                       and got.get("frames", 0) >= 30
                       and bool((got.get("binding") or {}).get("scopes")) == module.ANSWERS[role]["binding"]
                       and ((got.get("published") or {}).get("database") or {}).get("name") == "game_telemetry-1.db",
                       "%s in the %s's role: %s" % (case, role, got))
            # The corners that stood beside the request were retired before the page: the ones the case gave,
            # and the ones the desktop's Save kept under Auto crop.
            for case, held in (("view_corners", module.REPLACED_CORNERS), ("view_auto", module.CORNERS)):
                got = found.get((case, role)) or {}
                expect(got.get("held") == held and "at_page" in got and not got["at_page"],
                       "%s in the %s's role, its corners: %s" % (case, role, got))
            # Under Auto crop the page's operator chose inside the canvas the launch framed, which is smaller
            # than the kept corners reach: the stand-in's page refuses a corner outside it.
            got = found.get(("view_auto", role)) or {}
            width, height = AUTO_CROPPED
            expect(got.get("canvas") == list(AUTO_CROPPED) and got.get("chosen") and all(
                0 <= x < width and 0 <= y < height for x, y in got["chosen"])
                and not all(0 <= x < width and 0 <= y < height for x, y in got.get("held") or []),
                "view_auto in the %s's role, the corners chosen inside the canvas: %s" % (role, got))
            # On that canvas the run tracked nobody, and its database holds no row of Program's camera.
            rows = (((got.get("published") or {}).get("database") or {}).get("rows") or {})
            expect(got.get("tracked") is False and rows.get("cameras") == 0 and rows.get("frames", 0) >= 30,
                   "view_auto in the %s's role, a run that tracked nobody: %s" % (role, got))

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
        # Restart Stage of a game whose corners were chosen: the one pause, in the playback, keeps the
        # stitcher's sentence for an output without corners by either program, and the game holds none.
        for role in ("launcher", "one"):
            got = found.get(("kept_restart_corners", role)) or {}
            expect(got.get("kept") == module.OF_THE_OUTPUT == module.ANSWERS[role]["paused"]["stitched"][1]
                   and got.get("corners") == {} and got.get("frames", 0) >= 30 and got.get("first", 0) >= 30,
                   "kept_restart_corners in the %s's role: what the pause kept, and no corners: %s" % (role, got))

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
                ("pause_says_pairs", "kept_program", False, ("a pair was said while the process was paused",)),
                # The same of the first pause, by the launcher, which prepares it behind its calibration's
                # completion: a pair said there is behind that completion and ahead of the playback.
                ("first_pause_says_a_pair", "kept_stitched", False,
                 ("a pair was said while the process was paused', 1",)),
                ("first_pause_says_a_pair", "kept_program", False,
                 ("a pair was said while the process was paused', 1",)),
                # A description names the pause it was kept at.
                ("pause_other_number", "kept_stitched", True, ("the pause a kept description names",)),
                ("pause_other_number", "kept_program", False, ("the pause a kept description names",)),
                # RESTART STAGE OF A GAME WHOSE CORNERS WERE CHOSEN: the cleanup takes the corners out with the
                # output they were chosen on; the forced line is then played, and its one pause, in the
                # playback, keeps the stitcher's sentence and no picture.
                ("cleaner_keeps_corners", "kept_restart_corners", True,
                 ("the cleanup left the corners of the output it removed",)),
                ("cleaner_keeps_corners", "kept_restart_corners", False,
                 ("the cleanup left the corners of the output it removed",)),
                ("cleaner_keeps", "kept_restart_corners", True, ("the cleanup left files of the calibration",)),
                ("layout_refused", "kept_restart_corners", True, ("the line was refused",)),
                ("restart_owner_replaced", "kept_restart_corners", False, ("the window's owner was replaced",)),
                ("crop_always", "kept_restart_corners", True, ("the prompts' records",)),
                ("pause_fails", "kept_restart_corners", True, ("the pause failed",)),
                ("resume_twice", "kept_restart_corners", False, ("the acknowledgments",)),
                ("pause_keeps_nothing", "kept_restart_corners", False, ("what the pause kept",)),
                ("pause_other_words", "kept_restart_corners", True, ("what the pause kept",)),
                ("pause_keeps_a_picture", "kept_restart_corners", True, ("what the pause kept",)),
                ("pause_keeps_a_picture", "kept_restart_corners", False, ("what the pause kept",)),
                ("pause_names_a_source", "kept_restart_corners", True, ("what the pause kept",)),
                ("pause_other_number", "kept_restart_corners", False, ("the pause a kept description names",)),
                ("pause_says_pairs", "kept_restart_corners", True,
                 ("a pair was said while the process was paused",)),
                # THE SCOREBOARD'S PAGE of a launch that calibrated: once, behind the restart's record and ahead
                # of every pair and of the channel's first picture; the corners it saves are the chosen ones,
                # and its record names the game's stitched output.
                ("no_page", "board_moved", True, ("the pages announced",)),
                ("no_page", "whole_play", False, ("the pages announced",)),
                ("page_twice", "whole_archive", False, ("the pages announced",)),
                ("page_before_restart", "board_moved", True, ("the restart was not acknowledged",)),
                ("page_before_restart", "whole_play", False, ("the restart was not acknowledged",)),
                ("pair_before_page", "board_moved", False, ("a pair was completed before the page",)),
                ("page_unsaved", "board_moved", False, ("the corners saved",)),
                ("page_elsewhere", "whole_archive", True, ("the corners saved",)),
                ("no_commit_record", "board_moved", True, ("the committed record",)),
                ("commit_other_output", "whole_play", True, ("does not name the game's stitched output",)),
                ("ready_before_page", "whole_play", False, ("a first picture was shown before the page",)),
                ("ready_before_page", "whole_archive", True, ("a first picture was shown before the page",)),
                # A MANAGED RUN of the window's line publishes what it wrote, and nothing else: the database,
                # one run with a sample for each pair; an archive with a picture for each; the timeline where
                # the program keeps one.
                ("telemetry_unrecorded", "whole_play", False, ("the telemetry published",)),
                ("telemetry_short", "whole_play", True, ("what the database says of its run",)),
                ("telemetry_failed", "whole_archive", False, ("what the database says of its run",)),
                ("archive_short", "whole_archive", True, ("the pictures of the published",)),
                ("no_timeline", "whole_archive", True, ("the timelines the run published",)),
                ("launcher_keeps_timeline", "whole_archive", False, ("a timeline by a program that keeps none",)),
                ("timeline_unread", "whole_archive", True, ("a line of the timeline that does not read",)),
                ("finalizer:receipt_open", "whole_play", True, ("the run's receipt",)),
                ("finalizer:work_left", "whole_archive", False, ("the run's working directory is left",)),
                ("finalizer:timeline_unpublished", "whole_archive", True, ("the timelines the run published",)),
                ("finalizer:telemetry_twice", "whole_archive", True, ("the databases the run published",)),
                ("finalizer:game_debris", "whole_play", False, ("what the game's directory gained",)),
                ("layout_frame_kept", "whole_play", True, ("kept a picture for the layout",)),
                ("claim_left", "whole_archive", True, ("claimed",)),
                # THE BINDING: the application's records under it, and none by the launcher.
                ("binding_unsaid", "whole_play", True, ("the records under the binding",)),
                ("binding_other", "whole_archive", True, ("the binding and the launch's name",)),
                ("scope_skips", "whole_play", True, ("the scopes, counted from one",)),
                ("context_invalid", "whole_archive", True, ("a record under the binding that does not read",)),
                ("binds_other", "whole_play", False, ("a record under a binding this program does not read",)),
                ("binds_other", "whole_archive", True, ("the records under the binding",)),
                # THE WHOLE LINE WITH RENDER OFF: the window names no channel among its previews' windows, and
                # no channel says a first picture; the page, the pairs and the publication are the line's
                # with Render on.
                ("shows_when_off", "whole_off", True, ("the preview's first picture",)),
                ("shows_when_off", "whole_off_archive", False, ("the preview's first picture",)),
                ("no_page", "whole_off", True, ("the pages announced",)),
                ("page_unsaved", "whole_off_archive", False, ("the corners saved",)),
                ("page_before_restart", "whole_off", False, ("the restart was not acknowledged",)),
                ("telemetry_unrecorded", "whole_off", True, ("the telemetry published",)),
                ("archive_short", "whole_off_archive", True, ("the pictures of the published",)),
                ("no_timeline", "whole_off_archive", True, ("the timelines the run published",)),
                ("launcher_keeps_timeline", "whole_off_archive", False, ("a timeline by a program that keeps none",)),
                ("binding_unsaid", "whole_off", True, ("the records under the binding",)),
                ("first_pair_elsewhere", "whole_off_archive", True, ("the first pair",)),
                # THE WHOLE LINE FROM THE RECORDING'S BEGINNING, its page left open: no pair while the page
                # stands, no deadline of the program's ends it there, the line starts at the beginning, and the
                # calibration is made in passes.
                ("pair_under_page", "whole_begin", True, ("a pair came while the page stood open",)),
                ("page_deadline", "whole_begin", True, ("the launch ended while its page stood open",)),
                ("first_pair_elsewhere", "whole_begin", True, ("the first pair",)),
                ("graph_kept_said", "whole_begin", True, ("the calibration was made in the graph the line asks for",)),
                ("page_unsaved", "whole_begin", False, ("the corners saved",)),
                # A STOP AT THE OPEN PAGE of a managed run: the role's status, nothing published, no corners
                # saved, and what the run leaves as the table says.
                # A finalizer that forgets it was interrupted: the program's run ended well behind the stop, so
                # that finalizer publishes it.
                ("finalizer:interrupt_unsaid", "whole_stop", True, ("a stopped run published",)),
                ("finalizer:interrupt_unsaid", "whole_stop", False, ("a stopped run published",)),
                ("finalizer:publishes_failed", "whole_stop", False, ("a stopped run published",)),
                ("finalizer:publishes_failed", "whole_stop", True, ("a stopped run published",)),
                ("stop_saves_corners", "whole_stop", True, ("a stopped selection saved corners",)),
                ("stop_ignored", "whole_stop", True, ("the stop at the page was not taken",)),
                ("stop_ignored", "whole_stop", False, ("the stop at the page was not taken",)),
                ("claim_left", "whole_stop", False, ("the window's Play again", "the status")),
                ("no_page", "whole_stop", True, ("the page was not reached",)),
                ("play_takes_the_owner", "whole_stop", True, ("the calibration was touched",)),
                # What the stopped run leaves (the cases' PAGE_STOP): the finalizer's status for a run it was
                # interrupted in, the game's record of the run as the admission wrote it, the working
                # directory standing, and the pairs that were under way played behind the stop.
                ("finalizer:interrupt_plain", "whole_stop", False, ("what the stopped run leaves",)),
                ("finalizer:interrupt_plain", "whole_stop", True, ("what the stopped run leaves",)),
                ("finalizer:failure_recorded", "whole_stop", True, ("what the stopped run leaves",)),
                ("finalizer:failure_recorded", "whole_stop", False, ("what the stopped run leaves",)),
                ("finalizer:failed_work_removed", "whole_stop", True, ("what the stopped run leaves",)),
                ("finalizer:failed_work_removed", "whole_stop", False, ("what the stopped run leaves",)),
                ("stop_plays_nothing", "whole_stop", True, ("what the stopped run leaves",)),
                ("stop_plays_nothing", "whole_stop", False, ("what the stopped run leaves",)),
                # No pair stands ahead of the page a stop meets, and the Play again makes nothing of a
                # calibration.
                ("pair_before_page", "whole_stop", True, ("a pair was played before the page",)),
                ("stage_unmade", "whole_stop", False, ("the window's Play again", "a stage of a calibration was made")),
                # The readings' timeline is published under its archives' number.
                ("finalizer:timeline_other_number", "whole_archive", True,
                 ("the timeline's number against its archives'",)),
                # A LAUNCH THAT ONLY TURNS: nothing of a calibration is made, the alignment and the window's
                # reserved owner stay, and what is left of the mask, the still and the corners is the role's.
                ("turn_keeps_other", "turned_stitched", True, ("what a turn leaves",)),
                ("turn_keeps_other", "turned_stitched", False, ("what a turn leaves",)),
                ("turn_remaps", "turned_stitched", True, ("the alignment was made again",)),
                ("turn_remaps", "turned_stitched", False, ("the alignment was made again",)),
                ("stage_unmade", "turned_stitched", True, ("a stage of a calibration was made",)),
                ("stage_unmade", "turned_stitched", False, ("a stage of a calibration was made",)),
                # The launch that turns carries the layout's variable, and leaves its directory empty.
                ("turn_layout_refused", "turned_stitched", True, ("the line was refused",)),
                ("layout_frame_kept", "turned_stitched", True, ("kept a picture for the layout",)),
                ("turn_closed_table", "turned_stitched", True, ("the line was refused",)),
                ("play_takes_the_owner", "turned_stitched", False, ("the saved state",)),
                ("first_pair_elsewhere", "turned_stitched", True, ("the first pair",)),
                # THE LINE THAT NAMES THE PLAYERS' BOXES, the detector and Home's sweater: the application
                # plays it, and the launcher's own runner refuses it before it calibrates.
                ("named_refused", "new_named", True, ("the line was refused",)),
                ("boxes_play", "new_named", False, ("the status",)),
                # THE PAGE BEHIND A SAVED VIEW EDIT: the view is framed again and no alignment made, the
                # request goes and the maps are other ones, and the board's corners are asked for behind it.
                ("view_board_refused", "view_board", True, ("the line was refused",)),
                ("reframe_solves", "view_board", True, ("the stages of a view framed again",)),
                ("reframe_solves", "view_board", False, ("the stages of a view framed again",)),
                ("reframe_keeps_request", "view_board", True, ("the saved state after the view was framed",)),
                ("reframe_keeps_maps", "view_board", False, ("the view was not made again",)),
                ("no_page", "view_board", True, ("the pages announced",)),
                ("page_before_restart", "view_board", False, ("the restart was not acknowledged",)),
                ("page_unsaved", "view_board", True, ("the corners saved",)),
                ("ready_before_page", "view_board", False, ("a first picture was shown before the page",)),
                # FOUR REAL CORNERS BESIDE THE REQUEST: the pass that frames the view retires them, so the
                # graph that plays asks; a program that keeps them asks nobody, and one that retires them only
                # at the page's answer still holds them when the page is announced.
                ("reframe_keeps_corners", "view_corners", True, ("the pages announced",)),
                ("reframe_keeps_corners", "view_corners", False, ("the pages announced",)),
                ("reframe_retires_late", "view_corners", True, ("the corners the game's file held at the page",)),
                ("reframe_retires_late", "view_corners", False, ("the corners the game's file held at the page",)),
                ("view_board_refused", "view_corners", True, ("the line was refused",)),
                ("page_unsaved", "view_corners", False, ("the corners saved",)),
                ("reframe_keeps_request", "view_corners", True, ("the saved state after the view was framed",)),
                # The same on the state the desktop's Save leaves under Auto crop.
                ("reframe_keeps_corners", "view_auto", True, ("the pages announced",)),
                ("reframe_retires_late", "view_auto", False, ("the corners the game's file held at the page",)),
                ("page_unsaved", "view_auto", True, ("the corners saved",)),
                ("camera_without_players", "view_auto", True, ("Program's camera in the database",)),
                ("camera_without_players", "view_auto", False, ("Program's camera in the database",))):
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

        for key, plays_on in (("output.label", ("new_discard", "new_stitched", "restart", "turned_stitched")),
                              ("video_out.tone.exposure", ("new_discard", "new_preview", "new_stitched")),
                              ("rink.tracking.cam_ignore_referees", ("new_discard", "new_preview")),
                              # The scoreboard's keys: Keep timeline's word, which the window writes on every
                              # Play of Program without an archive, and a control the operator moved.
                              ("rink.scoreboard.readings.record", ("whole_play", "board_moved")),
                              ("rink.scoreboard.scoreboard_scale", ("board_moved",)),
                              ("rink.scoreboard.teams.away.icon", ("board_moved",)),
                              # What a line names by a control its operator moved.
                              ("pipeline.hmplaycropper.plot-player-tracking", ("new_named",)),
                              ("pipeline.primary-gie.model-engine-file", ("new_named",)),
                              ("game.home_is_dark", ("new_named",))):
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
