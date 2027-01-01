"""The cases of a line's remaining forms on a stand-in program: no GPU, no game and no backend.

AmdLineFormCases.py is what says, on real hardware, what each of the two AMD programs answers to a form of a
launch's line that the one application does not take, and to the four it takes. This holds the cases
themselves: to a program that answers each as each of the two does (AmdLineFormStandIn.py), which every case
has to accept in both roles; to the same program doing one thing wrong, which the case named beside each
fault has to refuse, for the reason named; and to a program that answers as the other role's does, which the
cases of a role have to refuse.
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


def cases():
    spec = importlib.util.spec_from_file_location("line_form_cases", Path(__file__).with_name("AmdLineFormCases.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def program(directory, name, application, structural, fault=None):
    """A launcher for the stand-in in one role, with one fault or none."""
    told = dict(application=application, structural=str(structural), fault=fault)
    path = directory / name
    path.write_text("#!/bin/sh\nLINE_FORM_STAND_IN={} exec {} -B {} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdLineFormStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def game(directory):
    """A saved game as far as the cases and the stand-in read one: its settings, its alignment's project, its
    two journals and one recording a camera."""
    source = directory / "games" / "game"
    (source / "_hockeymon").mkdir(parents=True)
    for journal in (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1"):
        (source / "_hockeymon" / journal).write_text("")
    (source / "_hockeymon" / "config.yaml").write_text(
        "game:\n  videos:\n    left: [left.mp4]\n    right: [right.mp4]\n")
    (source / "_hockeymon" / "hm_project.pto").write_text("# a calibration\n")
    for chapter in ("left.mp4", "right.mp4"):
        (source / chapter).write_text(chapter)
    return source


def configuration(directory):
    """The configuration's directory as far as the cases find one: the baseline and the structural file, and
    beside them what a program's own directory holds more: a file the tree is built with, a file a launch
    names, and a directory of its own."""
    configs = directory / "tree" / "configs"
    (configs / "scoreboard-layouts").mkdir(parents=True)
    (configs / "BUILD.bazel").write_text("# the tree's own\n")
    (configs / "baseline.yaml").write_text("output: {}\n")
    (configs / "config_infer.yaml").write_text("property: {}\n")
    (configs / "ds_hockey_app_config.yaml").write_text("pipeline: {}\n")
    (configs / "scoreboard-layouts" / "arena.json").write_text("{}\n")
    return configs / "ds_hockey_app_config.yaml"


# One thing done wrong, the role it is done in, the case that has to refuse it, and for what.
FAULTS = [
    ("plays_a_named_form", True, "launchers_letter", "the status of a refused launch"),
    ("other_words", True, "no_sources", "the one line of a form not taken"),
    ("other_words", True, "option_gpu_id", "the one line of a form not taken"),
    ("says_more", True, "no_sources", "the one line of a form not taken"),
    ("says_more", True, "structural_file", "the one line, in the words that stand"),
    ("touches_the_game", True, "launchers_letter", "a refused launch changed the game"),
    ("touches_the_game", True, "croppers_map_for_its_crop", "a refused launch changed the game"),
    ("claims_and_gives_back", True, "launchers_letter", "a refused launch changed the game"),
    ("claims_and_gives_back", True, "structural_file", "a refused launch changed the game"),
    ("claims_and_gives_back", True, "another_root", "a refused launch changed the game"),
    ("takes_any_root", True, "another_root", "the status of a refused launch"),
    ("takes_any_root", True, "another_roots_link", "the status of a refused launch"),
    ("refuses_a_view", True, "root_of_links", "the status of a launch that plays"),
    ("status_of_a_failure", True, "no_sources", "the status of a refused launch"),
    ("status_of_a_failure", True, "interval_beside_a_preview", "the status of a refused launch"),
    ("no_line", True, "runner_variable", "the line of a variable that is ignored"),
    ("says_the_record", True, "runner_variable", "the launcher's record of its runner"),
    ("does_not_calibrate", True, "forced_letter", "the forced calibration's completion"),
    ("window_not_scaled", True, "show_scaled", "half the ratio gives half the window"),
    ("odd_window", True, "show_scaled", "an even size"),
    ("leaves_a_claim", True, "runner_variable", "the game is still claimed"),
    ("refuses_its_letter", False, "launchers_letter", "the status of a launch that plays"),
    ("plays_an_unknown_option", False, "letter_d", "the status of a line the parser turns down"),
    ("no_record", False, "runner_variable", "the launcher's record of its runner"),
    ("takes_any_runner", False, "runner_variable", "a word that names no runner is refused"),
    ("does_not_calibrate", False, "forced_letter", "the forced calibration's completion"),
    ("window_not_scaled", False, "show_scaled", "half the ratio gives half the window"),
    ("odd_window", False, "show_scaled", "an even size"),
    ("leaves_a_claim", False, "no_sources", "the game is still claimed"),
    ("plays_a_named_form", True, "memory_profile_that_is_none", "the status of a refused launch"),
    ("plays_a_named_form", True, "clip_before_its_start", "the status of a refused launch"),
    ("other_words", True, "pace_as_a_number", "the one line of a form not taken, around another library's words"),
    ("other_words", True, "stitching_benchmark_without_a_limit", "the one line of a form not taken"),
    ("touches_the_game", True, "tiled_display_switched_on", "a refused launch changed the game"),
    ("takes_any_clip", False, "clip_before_its_start", "the status of a launch the launcher's main ends"),
    ("takes_any_clip", False, "limit_shorter_than_the_clip", "the status of a launch the launcher's main ends"),
    ("main_writes_the_settings", False, "clip_before_its_start", "a launch the launcher's main ended changed the game"),
    ("main_writes_the_settings", False, "memory_profile_that_is_none",
     "a launch the launcher's main ended changed the game"),
    ("main_writes_the_settings", False, "interval_beside_a_preview",
     "a launch the launcher's main ended changed the game"),
    ("main_claims", False, "clip_before_its_start", "a launch the launcher's main ended changed the game"),
    ("plays_any_interval", False, "interval_beside_a_preview", "the status of a launch the launcher's main ends"),
    ("benchmarks_without_a_duration", False, "detection_benchmark_without_a_limit",
     "the status of a line the parser turns down"),
]

# A program that answers as the other role's does: the role the cases are played in, the case, and for what
# it is refused.
OTHER_ROLE = [
    (True, "launchers_letter", "the status of a refused launch"),
    (True, "no_sources", "the status of a refused launch"),
    (True, "option_tiledtext", "the status of a refused launch"),
    (True, "runner_variable", "the launcher's record of its runner"),
    (True, "show_scaled", "the window's size, said once"),
    (False, "no_sources", "the status of a launch that plays"),
    (False, "letter_p", "the status of a line the parser turns down"),
    (False, "a_word_of_its_own", "the status of a line the parser turns down"),
    (False, "question_help", "the parser's own answer"),
    (False, "runner_variable", "the launcher's record of its runner"),
    (True, "clip_before_its_start", "the status of a refused launch"),
    (True, "another_roots_link", "the status of a refused launch"),
    (False, "tiled_display_switched_on", "the status of a launch that plays"),
    (False, "stitching_benchmark_without_a_limit", "the status of a line the parser turns down"),
]


def main():
    module = cases()
    failures, played = [], 0
    saved = dict(os.environ)
    for name in ("HSTREAM_AMD_TEST_MODEL_CACHE", "HSTREAM_AMD_TEST_LOGS", "HM_CONFIG_ROOT", "TEST_SRCDIR"):
        os.environ.pop(name, None)
    try:
        with tempfile.TemporaryDirectory(prefix="amd-line-form-case-") as scratch:
            directory = Path(scratch)
            source, structural = game(directory), configuration(directory)

            def context(application, fault=None, answers_as=None, tag=""):
                told = application if answers_as is None else answers_as
                cli = program(directory, "stand-in-%s-%s%s" % ("one" if told else "launcher", fault or "plain", tag),
                              told, structural, fault)
                work = directory / ("work-%d" % len(list(directory.iterdir())))
                work.mkdir()
                return module.Context(cli, application, source, START, work, patience=60, structural=structural)

            def run(context, name):
                """Why a case failed, or nothing."""
                captured = io.StringIO()
                try:
                    with contextlib.redirect_stderr(captured):
                        module.play_case(context, name)
                except AssertionError as failure:
                    return str(failure.args)
                return None

            # Every case is accepted in both roles.
            for application in (False, True):
                for name in module.CASES:
                    played += 1
                    failure = run(context(application), name)
                    if failure:
                        failures.append("%s by the %s: %s" % (name, "one application" if application else "launcher",
                                                               failure[:600]))
            # Each fault is refused by its case, for its reason.
            for fault, application, name, why in FAULTS:
                played += 1
                failure = run(context(application, fault), name)
                if not failure or why not in failure:
                    failures.append("the fault %s in the %s's role was not refused by %s for '%s': %s" % (
                        fault, "one application" if application else "launcher", name, why,
                        (failure or "accepted")[:600]))
            # A program that answers as the other role's does is refused.
            for application, name, why in OTHER_ROLE:
                played += 1
                failure = run(context(application, answers_as=not application, tag="-other"), name)
                if not failure or why not in failure:
                    failures.append("%s in the %s's role accepted the other program's answers ('%s'): %s" % (
                        name, "one application" if application else "launcher", why, (failure or "accepted")[:600]))
            # A name that is no case.
            played += 1
            failure = run(context(True), "no_such_case")
            if not failure or "no such case" not in failure:
                failures.append("a name that is no case: %s" % failure)
            # The list holds each case once, the four that are no refusal among them.
            names = module.CASES
            if len(set(names)) != len(names) or not {"runner_variable", "forced_letter", "show_scaled",
                                                       "root_of_links"} <= set(names):
                failures.append("the cases' names: %s" % names)
            if len(FAULTS) != 42:
                failures.append("forty-two faults: %d" % len(FAULTS))
    finally:
        os.environ.clear()
        os.environ.update(saved)
    for failure in failures:
        print("FAILED: " + failure, file=sys.stderr)
    print("%d cases played against the stand-in, %d failed" % (played, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
