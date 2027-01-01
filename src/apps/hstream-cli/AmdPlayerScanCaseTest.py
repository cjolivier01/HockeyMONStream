"""The player scan's cases on a stand-in program: no GPU and no recording.

AmdPlayerScanCases.py is what says, on real hardware, what a program does with a player scan's line: for the
AMD launcher, and for the one application in its own role. This holds the cases themselves: to a program that
calibrates a baseline and scans it as each of the two does (AmdPlayerScanStandIn.py), which every case of a
role has to accept; to the same program doing one thing wrong, which the case named beside each fault has to
refuse, for the reason named; and to a program that answers as the other role's does, which the cases of a
role have to refuse where the two differ. And the cases' own start: a directory that is kept, where a second
run scans the baseline the first left and calibrates nothing, and what a run says that is not given its game.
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

START = "3"

# Each fault, the case that has to refuse it, the roles it is played in (the launcher's, the one
# application's), and what the case's refusal names.
BOTH = (False, True)
FAULTS = [
    ("leaves_claim", "plain", BOTH, "the game is still claimed"),
    ("changes_the_settings", "plain", BOTH, "a scan changed the game it read"),
    ("one_observation_short", "plain", BOTH, "the observations and the pairs selected"),
    ("two_programs", "plain", BOTH, "one compiled detector"),
    ("says_another_program", "plain", BOTH, "the runtime identity is the loaded program's"),
    ("calibrates_in_a_scan", "plain", BOTH, "a scan calibrates nothing"),
    ("leaves_a_file_beside_the_report", "plain", BOTH, "the report and nothing beside it"),
    ("leaves_a_process", "plain", BOTH, "a launch left processes behind"),
    ("selects_a_file_the_game_does_not_link", "plain", BOTH, "a selected pair is a chapter of each camera"),
    ("selects_one_camera_twice", "plain", BOTH, "a selected pair is a chapter of each camera"),
    ("another_report_each_launch", "again", BOTH, "two scans of one baseline differ"),
    ("replays_for_a_scan", "replay", BOTH, "a scan under telemetry reuse differs"),
    ("reads_the_calibrations_environment", "stale_environment", BOTH, "the scan ends with status 0"),
    ("does_not_wrap", "wrapped", BOTH, "one wrap, to Playback start"),
    ("wraps_twice", "wrapped", BOTH, "one wrap, to Playback start"),
    ("another_detector_when_wrapped", "wrapped", BOTH, "the wrapped scan's and the plain scan's"),
    ("scans_without_the_cache", "cache_off", BOTH, "the status of a refused scan"),
    ("report_when_cancelled", "cancel", BOTH, "a cancelled scan left a report"),
    ("cancelled_with_status_0", "cancel", BOTH, "the status of a cancelled scan"),
    ("calibrates_for_a_scan", "needs_calibration", BOTH, "the status of a refused scan"),
    # What only the one application's role holds.
    ("scans_a_line_without_a_number", "no_interval", (True,), "the status of a refused scan"),
    ("scans_a_line_without_a_number", "no_count", (True,), "the status of a refused scan"),
    ("refusal_touches_the_game", "cache_off", (True,), "a launch the start-up refused touched the game"),
    ("refusal_touches_the_game", "needs_calibration", (True,), "a launch the start-up refused touched the game"),
    ("another_mask_setting_by_the_application", "plain", (True,), "the two programs' reports differ"),
    ("another_mask_setting_by_the_application", "wrapped", (True,), "the two programs' reports differ"),
    ("freezes_the_optics", "plain", (True,), "a scan changed the game it read"),
    # A turned output (unit 31h): the one application scans it, says the angle as the launch's settings
    # resolve it, and refuses a scan that would turn the saved output.
    ("refuses_a_turned_output", "turned", (True,), "the scan ends with status 0"),
    ("says_the_stitchers_float", "turned", (True,), "the report says the rotation the launch's settings resolve"),
    ("scans_another_rotation", "turned", (True,), "the status of a refused scan"),
]

# A program that answers as the other role's does: the case that tells the two apart, and by what. The first
# word is the role the cases hold the program to, the second the role it plays in.
OTHER_ROLE = [
    (True, False, "cancel", "the status of a cancelled scan"),
    (True, False, "cache_off", "the status of a refused scan"),
    (True, False, "needs_calibration", "the status of a refused scan"),
    (True, False, "no_interval", "the status of a refused scan"),
    (True, False, "no_count", "the status of a refused scan"),
    # Held to the launcher's role, the one application's stand-in is told apart at the baseline, which it
    # does not calibrate.
    (False, True, "plain", "ordinary Play calibrates the baseline"),
    (False, True, "cancel", "ordinary Play calibrates the baseline"),
]


def cases():
    spec = importlib.util.spec_from_file_location("scans", Path(__file__).with_name("AmdPlayerScanCases.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def program(directory, name, application, fault=None):
    """A launcher for the stand-in in one role, with one fault or none."""
    told = dict(application=application, fault=fault)
    path = directory / name
    path.write_text("#!/bin/sh\nPLAYER_SCAN_STAND_IN={} exec {} -B {} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdPlayerScanStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def main():
    module = cases()
    failures, played = [], [0]

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    with tempfile.TemporaryDirectory(prefix="player-scan-case-") as scratch:
        scratch = Path(scratch)
        # A game as far as the cases read it: saved settings that list the two cameras' recordings, and the two.
        source = scratch / "source" / "twin"
        (source / "_hockeymon").mkdir(parents=True)
        (source / "_hockeymon" / "config.yaml").write_text("game:\n  videos:\n    left: [a.mp4]\n    right: [b.mp4]\n")
        for chapter in ("a.mp4", "b.mp4"):
            (source / chapter).write_bytes(b"")
        for name in ("HSTREAM_AMD_TEST_MODEL_CACHE", "HSTREAM_AMD_TEST_LOGS"):
            os.environ.pop(name, None)
        programs = scratch / "programs"
        programs.mkdir()

        def play(case, application, fault=None, plays_as=None, launcher=True):
            """One case on a baseline of its own. `plays_as` is the role the stand-in plays in where that is
            not the role the cases hold it to. In the one application's role the launcher beside it is the
            stand-in in the launcher's role, with no fault."""
            played[0] += 1
            role = "one" if application else "launcher"
            cli = program(programs, "%s-%s-%d" % (role, fault or "plays", played[0]),
                          application if plays_as is None else plays_as, fault)
            beside = program(programs, "beside-%d" % played[0], False) if application and launcher else None
            context = module.Context(cli, application, source, START, scratch / ("run-%d" % played[0]),
                                     launcher=beside, patience=60)
            module.play_case(context, case)

        def accepted(case, application):
            role = "the one application" if application else "the launcher"
            try:
                with contextlib.redirect_stdout(io.StringIO()):
                    play(case, application)
            except AssertionError as refused:
                expect(False, "%s: %s is accepted: %s" % (role, case, str(refused)[:1500]))

        def refused(what, case, application, named, **more):
            """The case refuses the program, for what is named."""
            role = "the one application" if application else "the launcher"
            try:
                with contextlib.redirect_stdout(io.StringIO()):
                    play(case, application, **more)
            except AssertionError as refusal:
                expect(named in str(refusal),
                       "%s, %s: %s refuses it for %r: %s" % (role, what, case, named, str(refusal)[:1500]))
            else:
                expect(False, "%s, %s: %s refuses it" % (role, what, case))

        # A program that scans as its role's does is accepted by every case, in both roles.
        for application in BOTH:
            for case in module.CASES:
                accepted(case, application)
        # Every case of the list is played, and no other name is a case.
        expect(sorted(module.CASES) == sorted(set(module.CASES)) and len(module.CASES) == 11,
               "eleven cases, each once: %s" % module.CASES)
        refused("a name that is no case's", "no_such_case", False, "no such case")
        # The one application's cases scan a baseline the launcher calibrated.
        refused("no launcher beside it", "plain", True, "give --launcher=LAUNCHER", launcher=False)
        # One thing wrong.
        for fault, case, roles, named in FAULTS:
            for application in roles:
                refused("the fault " + fault, case, application, named, fault=fault)
        expect(len({fault for fault, _, _, _ in FAULTS}) == 27, "twenty-seven faults: %d" % len(
            {fault for fault, _, _, _ in FAULTS}))
        # The other role's answers.
        for held_to, plays_as, case, named in OTHER_ROLE:
            refused("a program that answers as %s does" % ("the one application" if plays_as else "the launcher"),
                    case, held_to, named, plays_as=plays_as)

        # The cases' own start.
        names = ("HM_GAME_DIR", "HSTREAM_AMD_TEST_GAME_ID", "HSTREAM_AMD_TEST_START_SECONDS",
                 "HSTREAM_AMD_TEST_KEEP", "HSTREAM_AMD_TEST_LOGS")

        def started(arguments, keep=None, logs=None, game=True):
            """The cases' main with `arguments`: its status, or the refusal it ended with, and what it said."""
            before = {name: os.environ.pop(name, None) for name in names}
            os.environ.update(HM_GAME_DIR=str(source.parent), HSTREAM_AMD_TEST_START_SECONDS=START)
            if game:
                os.environ["HSTREAM_AMD_TEST_GAME_ID"] = source.name
            if keep:
                os.environ["HSTREAM_AMD_TEST_KEEP"] = str(keep)
            if logs:
                logs.mkdir(parents=True)
                os.environ["HSTREAM_AMD_TEST_LOGS"] = str(logs)
            said = io.StringIO()
            try:
                with contextlib.redirect_stdout(said), contextlib.redirect_stderr(said):
                    return module.main(arguments), said.getvalue()
            except AssertionError as refusal:
                return refusal, said.getvalue()
            finally:
                for name, value in before.items():
                    os.environ.pop(name, None)
                    if value is not None:
                        os.environ[name] = value

        def lines(logs):
            """The command line of each launch a run kept, in the launches' order."""
            return [kept.read_text().splitlines()[0] for kept in sorted(logs.iterdir())]

        def scans(line):
            return "--stitching-player-scan-output=" in line

        launcher, one = program(programs, "launcher-starts", False), program(programs, "one-starts", True)
        keep, logs = scratch / "kept", scratch / "kept-logs"
        baseline = keep / "games" / "baseline" / "_hockeymon"
        # A kept directory: the first run calibrates the baseline there and scans it, and it stays.
        played[0] += 1
        status, said = started([launcher, "plain"], keep=keep, logs=logs / "first")
        expect(status == 0 and '"played": 1' in said and (baseline / "config.yaml").exists(),
               "a run with a kept directory leaves its baseline there: %r %s" % (status, said[-600:]))
        expect([scans(line) for line in lines(logs / "first")] == [False, True],
               "its first launch calibrates the baseline and its second scans: %s" % lines(logs / "first"))
        made = (baseline / "stitching_generation_id").stat().st_mtime_ns if status == 0 else None
        # A second run scans that baseline as it is.
        played[0] += 1
        status, said = started([launcher, "again"], keep=keep, logs=logs / "second")
        expect(status == 0 and [scans(line) for line in lines(logs / "second")] == [True, True],
               "a second run scans the kept baseline and calibrates nothing: %r %s" % (status, said[-600:]))
        expect(made is not None and (baseline / "stitching_generation_id").stat().st_mtime_ns == made,
               "the kept baseline is as the first run left it")
        # And so does the one application's, with the launcher beside it.
        played[0] += 1
        status, said = started([one, "--one", "--launcher=" + launcher, "plain"], keep=keep, logs=logs / "third")
        expect(status == 0 and [scans(line) for line in lines(logs / "third")] == [True, True] and
               '"same_as_launcher": true' in said,
               "the one application's run scans the launcher's kept baseline, and the launcher beside it: %r %s" % (
                   status, said[-600:]))
        # A kept baseline that is no completed calibration is not scanned, and not calibrated over.
        broken = scratch / "kept-broken"
        (broken / "games" / "baseline" / "_hockeymon").mkdir(parents=True)
        (broken / "games" / "baseline" / "_hockeymon" / "config.yaml").write_text(
            "hstream_ui:\n  stitching_calibration:\n    status: pending\n")
        played[0] += 1
        status, said = started([launcher, "plain"], keep=broken, logs=logs / "broken")
        expect(isinstance(status, AssertionError) and "the kept baseline is not a completed calibration" in str(status)
               and not lines(logs / "broken"),
               "a kept baseline that is not complete is refused by name, with nothing launched: %r" % (status,))
        # Without a kept directory a run plays in a directory of its own.
        played[0] += 1
        status, said = started([launcher, "plain"])
        expect(status == 0 and '"played": 1' in said, "a run without a kept directory plays: %r %s" % (
            status, said[-600:]))
        # A run that is not given its game has played nothing, and does not pass.
        status, said = started([launcher, "plain"], game=False)
        expect(status == 2 and "not given HSTREAM_AMD_TEST_GAME_ID: no case was played" in said,
               "a run that is not given its game plays nothing and says so: %r %s" % (status, said[-300:]))
        status, said = started([])
        expect(status == 2 and "AmdPlayerScanCases.py CLI" in said, "a run without a program says how it is started")

    # A test that is killed leaves no launch behind: a launch is a session of its own, and ends with the test
    # that made it all the same (AmdProgramLifecycleTest.py, launched_apart).
    left = module.lifecycle().left_by_a_killed_test(
        Path(__file__).with_name("AmdPlayerScanCases.py"), "cases.play(args, env, 120)")
    expect(not left, "a launch whose test is killed ends with it: left %s" % left)

    print("%d cases played against the stand-in, %d failed" % (played[0], len(failures)), flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
