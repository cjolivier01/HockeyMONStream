"""The prompts' cases on a stand-in program: no GPU, no recording and no tool.

AmdPromptCases.py is what says, on real hardware, that a calibration under its operator's prompts asks each
prompt, takes its answer and leaves the game as the answers say: for the AMD launcher, and for the one
application in its own role. This holds the cases themselves: to a program that asks and answers as each of the
two does (AmdPromptStandIn.py), which every case has to accept in the roles that play it, and to the same
program doing one thing wrong, which the case named beside each fault has to refuse, for the reason named.
"""

import contextlib
import fcntl
import importlib.util
import io
import json
import os
from pathlib import Path
import shlex
import sys
import tempfile

START = "60"
# How long the cases' held prompts are held here: the stand-in has no deadline to outlast.
HELD = 0.3
# The hold against a stand-in whose prompt gives up by itself: long, because the operator's hold ends when the
# launch does, whenever that is. The order is the launch's end and no pace of this host.
HELD_UNTIL_THE_END = 20.0
# The faults of a stand-in whose prompt gives up by itself, which the hold above is for.
GIVES_UP = ("prompt_deadline", "prompt_deadline_keeps_directory", "prompt_looks_late")


def cases():
    here = str(Path(__file__).parent)
    if here not in sys.path:
        sys.path.insert(0, here)
    spec = importlib.util.spec_from_file_location("prompt_cases", Path(__file__).with_name("AmdPromptCases.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


# The cases that hold a game's settings for an edit (AmdPromptCases.py, Hold): a write lease, which a network
# file system does not give.
HOLDING = ("restart_edit",)


def gives_leases(directory):
    """Whether a file of `directory` can be held by a write lease."""
    probe = Path(directory) / "lease-probe"
    probe.write_text("")
    try:
        with open(probe, "r+b") as file:
            fcntl.fcntl(file, fcntl.F_SETLEASE, fcntl.F_WRLCK)
            fcntl.fcntl(file, fcntl.F_SETLEASE, fcntl.F_UNLCK)
        return True
    except OSError:
        return False
    finally:
        probe.unlink(missing_ok=True)


def finalizer(directory, name, fault=None):
    """A launcher for the finalizer's stand-in (AmdPromptStandIn.py --finalize), with one fault or none."""
    path = directory / name
    path.write_text("#!/bin/sh\nFINALIZER_FAULT={} exec {} -B {} --finalize \"$@\"\n".format(
        shlex.quote(fault or ""), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdPromptStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def program(directory, name, answers, application, fault=None, holds=None):
    """A launcher for the stand-in in one role, with one fault or none. `holds` is the directory of the marks
    a case's hold makes."""
    told = dict(application=application, fault=fault, pace=0.01, answers=answers,
                holds=str(holds) if holds else None)
    path = directory / name
    path.write_text("#!/bin/sh\nPROMPT_STAND_IN={} exec {} -B {} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdPromptStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def main():
    module = cases()
    calibration = module.calibration
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    with tempfile.TemporaryDirectory(prefix="prompt-case-") as scratch:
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
        # The tools the cases call beside the program: an `ffmpeg` that gives another mask, and an `ffprobe`
        # that reads how many pictures the stand-in's archive says it holds.
        tools = scratch / "tools"
        tools.mkdir()
        ffmpeg = tools / "ffmpeg"
        ffmpeg.write_text('#!/bin/sh\nfor last; do :; done\ntr "a-z" "A-Z" < "$4" > "$last"\n')
        ffmpeg.chmod(0o755)
        ffprobe = tools / "ffprobe"
        ffprobe.write_text('#!/bin/sh\nfor last; do :; done\nsed -n "s/ pictures$//p" "$last"\n')
        ffprobe.chmod(0o755)
        os.environ["PATH"] = str(tools) + os.pathsep + os.environ.get("PATH", "")
        for name in ("HSTREAM_AMD_TEST_MODEL_CACHE", "HSTREAM_AMD_TEST_LOGS", "HSTREAM_AMD_TEST_KEEP"):
            os.environ.pop(name, None)
        programs = scratch / "programs"
        programs.mkdir()
        count = [0]
        # A hold of a case's on a game's settings is marked for the stand-in, which waits for the hold itself
        # and not for a time: `coming` when the hold is made, before its launch, and `held` when its lease is
        # held or could not be taken. The marks are made here, around the cases' own Hold, and not in the cases.
        holds = scratch / "holds"
        holds.mkdir()
        made, taken = module.Hold.__init__, module.Hold.take

        def hold_made(self, *arguments, **named):
            made(self, *arguments, **named)
            (holds / "coming").write_text("")

        def hold_taken(self, *arguments):
            taken(self, *arguments)
            (holds / "held").write_text("")

        module.Hold.__init__, module.Hold.take = hold_made, hold_taken
        # A scratch that gives no lease (a network file system's) cannot hold a game's settings: the cases
        # that need a hold are not played there, and the twin says so.
        leases = gives_leases(scratch)
        if not leases:
            print("the twin's scratch gives no write lease (%s): the cases that hold a game's settings are not "
                  "played here: %s" % (scratch, " ".join(HOLDING)), flush=True)

        # What the stand-in reads of a role's answers in the calibration's table.
        read = ("state", "stale", "pending_owner", "interrupted", "mask_only", "forced_owner", "completed",
                "reference_edit", "past_end", "choice_edit", "reference_count", "maps_gone")

        def answers_of(role):
            return {key: calibration.ANSWERS[role][key] for key in read}

        def play(case, application, fault=None):
            count[0] += 1
            role = "one" if application else "launcher"
            # A fault named `finalizer:WHAT` is the finalizer's, and the program does nothing wrong.
            unpublished = fault.split(":", 1)[1] if fault and fault.startswith("finalizer:") else None
            fault = None if unpublished else fault
            for mark in ("coming", "held"):
                (holds / mark).unlink(missing_ok=True)
            cli = program(programs, "%s-%s-%d" % (role, fault or "plays", count[0]), answers_of(role), application,
                          fault, holds)
            # The one application's cases that begin from a calibration saved under an owner are given the
            # launcher for that: the stand-in in the launcher's role, which does nothing wrong.
            launcher = (program(programs, "premise-%d" % count[0], answers_of("launcher"), False, None, holds)
                        if application else None)
            context = module.Context(cli, application, source, START, scratch / ("run-%d" % count[0]),
                                     str(snapshot), patience=60, launcher=launcher,
                                     finalizer=finalizer(programs, "finalizer-%d" % count[0], unpublished),
                                     held=HELD_UNTIL_THE_END if fault in GIVES_UP else HELD)
            with contextlib.redirect_stdout(io.StringIO()):
                return module.play_case(context, case)

        def accepted(case, application, what, fault=None):
            try:
                return play(case, application, fault)
            except AssertionError as refused:
                expect(False, "%s: %s is accepted: %s" % (what, case, str(refused)[:1200]))
            return None

        def refused(fault, case, application, *named):
            role = "the one application" if application else "the launcher"
            try:
                play(case, application, fault)
            except AssertionError as error:
                said = str(error)
                expect(all(word in said for word in named),
                       "%s in %s's role: %s refuses it for %s: %s" % (fault, role, case, named, said[:700]))
            else:
                expect(False, "%s in %s's role: %s refuses it" % (fault, role, case))

        # A program that asks and answers as each of the two does is accepted by every case its role plays.
        found = {}
        for case in module.CASES:
            for application in (False, True):
                role = "one" if application else "launcher"
                if case in module.NOT_PLAYED.get(role, {}) or (case in HOLDING and not leases):
                    continue
                found[case, role] = accepted(case, application, "the %s's role" % role)
        expect(len(module.CASES) == 22, "twenty-two cases")
        expect(module.NOT_PLAYED == {"launcher": module.NOT_PLAYED["launcher"]} and
               list(module.NOT_PLAYED["launcher"]) == ["restart_edit"], "one case is not played by one role")
        refused(None, "restart_edit", False, "not played by this program")
        # What a case found is each program's own where the table says so.
        for case, role, key, value in (
                ("prompt_no_owner", "launcher", "answer", "plays"), ("prompt_no_owner", "one", "answer", "refuses"),
                ("review", "launcher", "answer", "reviews"), ("review", "one", "answer", "remakes"),
                ("other_reference", "launcher", "answer", "refuses"), ("other_reference", "one", "answer", "solves"),
                ("prompt_stop", "launcher", "leveling", 130), ("prompt_stop", "one", "leveling", 1),
                ("prompt_stop", "launcher", "paint", 130), ("prompt_stop", "one", "paint", 1),
                ("prompt_terminate", "launcher", "crop", 143), ("prompt_terminate", "one", "crop", -15),
                ("prompt_terminate", "launcher", "later", None), ("prompt_terminate", "one", "later", "refuses"),
                ("stale_prompted", "launcher", "owned", "refuses"), ("stale_prompted", "launcher", "own", None),
                ("stale_prompted", "one", "owned", "calibrates"), ("stale_prompted", "one", "own", "fails"),
                ("prompt_stop", "launcher", "later", None), ("prompt_stop", "one", "later", None),
                ("prompt_held", "launcher", "held", HELD), ("prompt_held", "one", "held", HELD)):
            expect((found.get((case, role)) or {}).get(key) == value,
                   "%s in the %s's role found %s=%s: %s" % (case, role, key, value, found.get((case, role))))
        for role in ("launcher", "one"):
            expect((found.get(("desk_calibration", role)) or {}).get("again"),
                   "desk_calibration in the %s's role played the calibrated game again under the variables" % role)
        # The answers the cases give are the ones their records are read for.
        expect(module.LEVEL == "use 0 0.5 -0.25\n" and module.LEVELED == [0.0, 0.5, -0.25], "the leveling's answer")
        expect(module.CROP.split()[2:] == [str(edge) for edge in module.CROPPED], "the crop's answer")
        expect(module.HELD > 30, "a held prompt outlasts the sources' one deadline")
        expect(module.VARIABLES == dict(HSTREAM_RINK_LEVELING_FLOW="1", HSTREAM_PROJECTION_CROP_FLOW="1",
                                        HSTREAM_RINK_MASK_PAINT_FLOW="1"), "the three variables, each at 1")

        # A case that begins from a calibration saved under an owner needs the launcher in the application's
        # role, and says so by name where it is not given it.
        count[0] += 1
        alone = module.Context(program(programs, "one-alone", answers_of("one"), True), True, source, START,
                               scratch / "run-alone", str(snapshot), patience=60, held=HELD)
        try:
            with contextlib.redirect_stdout(io.StringIO()):
                module.play_case(alone, "desk_calibration")
        except AssertionError as error:
            expect("--launcher=PATH" in str(error), "a case without its launcher says what it needs: %s" % error)
        else:
            expect(False, "a case that needs the launcher fails without it")

        for fault, case, application, named in (
                # What every launch is held to.
                ("claim_left", "desk_calibration", False, ("claimed",)),
                ("claim_left", "prompt_no_owner", False, ("claimed",)),
                ("leaves_a_process", "desk_calibration", True, ("a process is left",)),
                ("miopen_error", "desk_one_pass", False, ("MIOpen could not keep its kernels",)),
                ("status", "desk_calibration", True, ("the status", "3")),
                ("fewer_pairs", "desk_kept", False, ("the pairs",)),
                # Each prompt is asked, once, where its variable asks.
                ("leveling_unasked", "desk_calibration", False, ("the stages",)),
                ("leveling_unasked", "desk_one_pass", True, ("the stages",)),
                ("leveling_stage_missing", "desk_calibration", True, ("the stages",)),
                ("crop_unasked", "desk_calibration", False, ("the prompts' records",)),
                ("crop_unasked", "desk_kept", True, ("the prompts' records",)),
                ("paint_unasked", "desk_calibration", True, ("the prompts' records",)),
                ("paint_unasked", "desk_outputs", False, ("the prompts' records",)),
                ("paint_unasked", "desk_panorama", True, ("the prompts' records",)),
                ("leveling_unasked", "desk_panorama", False, ("the stages",)),
                ("asks_twice", "desk_calibration", False, ("asked beyond the case's answers",)),
                ("asks_twice", "prompt_held", True, ("asked beyond the case's answers",)),
                # The crop is not asked for a geometry the game holds as reviewed.
                ("crop_always", "desk_outputs", False, ("the prompts' records",)),
                ("crop_always", "desk_outputs", True, ("the prompts' records",)),
                # What the operator finds where a prompt waits.
                ("no_project", "desk_calibration", True, ("no autooptimiser_out.pto",)),
                ("no_preview", "desk_calibration", False, ("no paint-preview.png",)),
                ("no_preview", "review", True, ("no paint-preview.png",)),
                ("claim_released_while_asked", "desk_calibration", True, ("the game is not claimed",)),
                ("claim_released_while_asked", "review", False, ("the game is not claimed",)),
                # What the program says of an answer: the numbers it was answered.
                ("record_other_angle", "desk_calibration", False, ("the angles",)),
                ("record_other_angle", "desk_calibration", True, ("the angles",)),
                ("record_other_angle", "monitor_kept_graph", True, ("the angles",)),
                ("record_other_edge", "desk_calibration", True, ("the crop",)),
                ("record_other_edge", "desk_one_pass", False, ("the crop",)),
                # What the answers leave in the game.
                ("answer_ignored", "desk_calibration", False, ("the leveling's angles in the game",)),
                ("answer_ignored", "prompt_held", True, ("the leveling's angles in the game",)),
                ("crop_ignored", "desk_calibration", True, ("the crop in the game",)),
                ("crop_ignored", "desk_one_pass", False, ("the crop in the game",)),
                ("crop_ignored", "desk_panorama", True, ("the crop in the game",)),
                ("unmarked", "desk_calibration", False, ("the mask is not marked reviewed",)),
                ("unmarked", "review", False, ("the mask is not marked reviewed",)),
                ("unmarked", "review", True, ("the mask is not marked reviewed",)),
                ("strokes_lost", "desk_one_pass", True, ("the mask's strokes",)),
                ("strokes_lost", "desk_kept", False, ("the mask's strokes",)),
                # Nothing of a prompt is left behind a launch that ended by itself.
                ("directory_left", "desk_calibration", True, ("a prompt's directory is left",)),
                ("link_left", "desk_calibration", False, ("the review's link is left",)),
                ("link_left", "review", True, ("the review's link",)),
                # A calibration with an archive and a preview on its line.
                ("archive_missing", "desk_outputs", True, ("the archives written",)),
                ("archive_short", "desk_outputs", False, ("the archive's pictures",)),
                # A calibration under its prompts in the launch's own graph, under outputs, and the panorama's
                # under the stitched monitor (unit 30g's second part).
                ("crop_unasked", "outputs_one_pass", True, ("the prompts' records",)),
                ("paint_unasked", "outputs_one_pass", False, ("the prompts' records",)),
                ("archive_missing", "outputs_one_pass", False, ("the archives written",)),
                ("archive_missing", "outputs_one_pass", True, ("the archives written",)),
                ("archive_short", "outputs_one_pass", True, ("the archive's pictures",)),
                ("leveling_unasked", "monitor_panorama", True, ("the stages",)),
                ("answer_ignored", "monitor_panorama", False, ("the leveling's angles in the game",)),
                ("preview_archives", "monitor_panorama", True, ("an archive was written",)),
                # The same calibration in a managed run: the receipt, the working directory, what is published.
                ("finalizer:receipt_open", "desk_managed", False, ("the run's receipt",)),
                ("finalizer:receipt_open", "desk_managed", True, ("the run's receipt",)),
                ("finalizer:work_left", "desk_managed", True, ("the run's working directory is left",)),
                ("finalizer:publishes_nothing", "desk_managed", False, ("the archives published",)),
                ("finalizer:game_debris", "desk_managed", True, ("what the game's directory gained",)),
                ("archive_missing", "desk_managed", True, ("the archives published",)),
                ("archive_short", "desk_managed", False, ("the pictures of the published",)),
                ("paint_unasked", "desk_managed", True, ("the prompts' records",)),
                # What the managed cases hold and a program could do otherwise: the mask a managed run made is
                # marked reviewed, and the operator's angles and crop are what the game holds.
                ("unmarked", "desk_managed", True, ("the mask is not marked reviewed",)),
                ("answer_ignored", "one_pass_managed", True, ("the leveling's angles in the game",)),
                ("crop_ignored", "one_pass_managed", False, ("the crop in the game",)),
                # A preview with none of the desktop's channels draws its pictures (the application says so).
                ("preview_undrawn", "desk_managed", True, ("the pictures the preview drew",)),
                ("preview_undrawn", "outputs_one_pass", True, ("the pictures the preview drew",)),
                # The panorama's calibration in the line's own graph under the stitched monitor.
                ("leveling_unasked", "monitor_own_graph", True, ("the stages",)),
                ("paint_unasked", "monitor_own_graph", False, ("the prompts' records",)),
                ("channel_silent", "monitor_own_graph", True, ("the channels that said a first picture",)),
                ("channel_silent", "monitor_own_graph", False, ("the channels that said a first picture",)),
                ("preview_archives", "monitor_own_graph", True, ("an archive was written",)),
                # The same from the recording's start, in the graph that goes on playing (unit 30m's second
                # part): the prompts, the channel behind them at its picture's size, the application's own
                # record that it kept its graph, and the pairs as each program counts a kept graph's.
                ("leveling_unasked", "monitor_kept_graph", True, ("the stages",)),
                ("crop_unasked", "monitor_kept_graph", False, ("the prompts' records",)),
                ("paint_unasked", "monitor_kept_graph", True, ("the prompts' records",)),
                ("strokes_lost", "monitor_kept_graph", False, ("the mask's strokes",)),
                ("channel_silent", "monitor_kept_graph", True, ("the channels that said a first picture",)),
                ("shows_early", "monitor_kept_graph", True, ("the channels that said a first picture",)),
                ("picture_unfitted", "monitor_kept_graph", True, ("the size of the channel's first picture",)),
                ("picture_unfitted", "monitor_kept_graph", False, ("the size of the channel's first picture",)),
                ("preview_archives", "monitor_kept_graph", False, ("an archive was written",)),
                ("graph_rebuilt", "monitor_kept_graph", True, ("the restart's own record of its graph",)),
                ("graph_unsaid", "monitor_kept_graph", True, ("the restart's own record of its graph",)),
                ("kept_at_limit", "monitor_kept_graph", True, ("the pairs against the line's limit",)),
                ("kept_past_limit", "monitor_kept_graph", False, ("the pairs against the line's limit",)),
                ("directory_left", "monitor_kept_graph", True, ("a prompt's directory is left",)),
                # A managed run for the telemetry alone under the prompts.
                ("finalizer:receipt_open", "desk_telemetry_managed", True, ("the run's receipt",)),
                ("finalizer:telemetry_unpublished", "desk_telemetry_managed", False, ("the telemetry published",)),
                ("finalizer:work_left", "desk_telemetry_managed", True, ("the run's working directory is left",)),
                ("paint_unasked", "desk_telemetry_managed", False, ("the prompts' records",)),
                # The telemetry's run holds its database to the run it played: one run, complete, a sample for
                # each pair, the first at the first pair.
                ("telemetry_failed", "desk_telemetry_managed", True, ("what the database says of its run",)),
                ("telemetry_late", "desk_telemetry_managed", False,
                 ("the database's samples against the pairs the run said",)),
                # The desktop's default export: the archive and the telemetry in one managed run. The database is
                # published once, under the archive's number, and holds the run that played.
                ("finalizer:receipt_open", "desk_managed_recording", True, ("the run's receipt",)),
                ("archive_short", "desk_managed_recording", False, ("the pictures of the published",)),
                ("finalizer:telemetry_unpublished", "desk_managed_recording", True,
                 ("the databases the run published",)),
                ("finalizer:telemetry_twice", "desk_managed_recording", False, ("the databases the run published",)),
                ("telemetry_retired_run", "desk_managed_recording", True, ("the database holds one run",)),
                ("telemetry_failed", "desk_managed_recording", False, ("what the database says of its run",)),
                ("telemetry_short", "desk_managed_recording", True, ("what the database says of its run",)),
                ("telemetry_late", "desk_managed_recording", True,
                 ("the database's samples against the pairs the run said",)),
                ("paint_unasked", "desk_managed_recording", False, ("the prompts' records",)),
                # The scoreboard layout's variable, which the application's launches carry: left empty.
                ("layout_frame_kept", "desk_calibration", True, ("the scoreboard layout's directory is left empty",)),
                # And that managed run into an archive alone.
                ("finalizer:receipt_open", "desk_managed_archives", True, ("the run's receipt",)),
                ("archive_missing", "desk_managed_archives", False, ("the archives published",)),
                # And in the launch's own graph, in a managed run.
                ("finalizer:receipt_open", "one_pass_managed", True, ("the run's receipt",)),
                ("finalizer:work_left", "one_pass_managed", False, ("the run's working directory is left",)),
                ("archive_missing", "one_pass_managed", True, ("the archives published",)),
                ("archive_short", "one_pass_managed", True, ("the pictures of the published",)),
                ("crop_unasked", "one_pass_managed", True, ("the prompts' records",)),
                # A stop inside a prompt: the status is each program's own, and so is what a termination leaves.
                ("interrupt_status", "prompt_stop", False, ("the status", "7")),
                ("interrupt_status", "prompt_stop", True, ("the status", "7")),
                ("failed_on_stop", "prompt_stop", True, ("a failed record",)),
                ("failed_on_stop", "prompt_terminate", False, ("a failed record",)),
                ("stop_leaves_directory", "prompt_stop", False, ("the prompt's directory",)),
                ("stop_leaves_directory", "prompt_stop", True, ("the prompt's directory",)),
                ("terminate_other", "prompt_terminate", False, ("the status", "-15")),
                ("terminate_other", "prompt_terminate", True, ("the status", "143")),
                ("half_written", "prompt_stop", True, ("the alignment's files",)),
                ("half_written", "prompt_terminate", False, ("the alignment's files",)),
                # A game that a terminated program left claimed is refused by a later launch, which writes
                # nothing.
                ("claimed_plays", "prompt_terminate", True, ("the launch after it", "the status")),
                ("claimed_writes", "prompt_terminate", True, ("the launch after it", "changed the game")),
                # A line that plays is asked nothing, whatever the variables say.
                ("plays_asks", "desk_calibration", False, ("a prompt was asked",)),
                ("plays_asks", "desk_calibration", True, ("a prompt was asked",)),
                # A stale game under the crop's variable: each program's own answer, and what a solve that ends
                # at its prompt leaves of a game.
                ("stale_other", "stale_prompted", False, ("the status",)),
                ("stale_asks", "stale_prompted", True, ("the status",)),
                ("stale_keeps_mask", "stale_prompted", True, ("what the game is left as",)),
                ("claim_left", "stale_prompted", True, ("claimed",)),
                # A calibration under a prompt's variable that has no owner: each program's own answer.
                ("no_owner_opens", "prompt_no_owner", True, ("the status", "13")),
                ("no_owner_refused", "prompt_no_owner", False, ("the status", "78")),
                # A saved mask that is not marked reviewed: each program's own answer, and a review that is
                # stopped replaces nothing.
                ("review_plays", "review", True, ("the prompts asked",)),
                ("launcher_remakes", "review", False, ("the stages of a review",)),
                ("review_replaces_mask", "review", False, ("the mask or the maps changed",)),
                ("review_replaces_mask", "review", True, ("the mask or the maps changed",)),
                ("review_writes", "review", False, ("the game's settings were written",)),
                ("terminate_other", "review", True, ("the status",)),
                # A prompt has no deadline.
                ("prompt_deadline", "prompt_held", False,
                 ("the launch ended while its prompt was held", "'leveling', 13")),
                ("prompt_deadline", "prompt_held", True,
                 ("the launch ended while its prompt was held", "'leveling', 13")),
                # The operator watches the launch while it holds: a prompt that gives up and leaves its
                # directory is refused when the launch ends, not written into.
                ("prompt_deadline_keeps_directory", "prompt_held", False,
                 ("the launch ended while its prompt was held", "'leveling', 13")),
                ("prompt_deadline_keeps_directory", "prompt_held", True,
                 ("the launch ended while its prompt was held", "'leveling', 13")),
                # The hold against a prompt that gives up lasts until the launch ends: a stand-in that looks
                # for its answer late would take the answer of an operator that held it for a moment only.
                ("prompt_looks_late", "prompt_held", False,
                 ("the launch ended while its prompt was held", "'leveling', 13")),
                ("prompt_looks_late", "prompt_held", True,
                 ("the launch ended while its prompt was held", "'leveling', 13")),
                # An answer whose directory is gone is the case's expectation, with the launch's status, and no
                # error of the file system: whether the operator's hold ends before the launch does or after.
                ("prompt_directory_gone", "prompt_held", False,
                 ("the launch ended while its prompt was held", "'leveling', 13",
                  "the prompt's directory was gone when its answer was written")),
                ("prompt_directory_gone", "prompt_held", True,
                 ("the launch ended while its prompt was held", "'leveling', 13",
                  "the prompt's directory was gone when its answer was written")),
                # A line's reference that is another time: each program's own answer.
                ("reference_edit_other", "other_reference", False, ("the status",)),
                ("reference_edit_other", "other_reference", True, ("the status",)),
                # A game edited while its playback restarts: the application's own answers, under the hold.
                ("restart_checks", "restart_edit", True, ("the status",)),
                ("restart_unread", "restart_edit", True, ("the playback read no settings",))):
            if case in HOLDING and not leases:
                continue
            refused(fault, case, application, *named)

        # A fault leaves the cases it has no part in alone: the refusals above are the fault's.
        accepted("desk_calibration", False, "a termination that is another program's, in a launch that is not stopped",
                 "terminate_other")
        accepted("prompt_no_owner", True, "a crop that is always asked, in a launch that is refused", "crop_always")
        # The other notation is no fault: a program whose standard output is in fixed notation writes an
        # answer's numbers with seventeen decimals, and every case that reads an answer's record takes them.
        for case, application in (("desk_calibration", False), ("desk_calibration", True),
                                  ("monitor_kept_graph", True), ("outputs_one_pass", True)):
            accepted(case, application, "an answer's numbers in fixed notation", "fixed_notation")
        # A case that is none.
        for none in ("calibrated", "none"):
            try:
                play(none, False)
            except AssertionError as error:
                expect("no such case" in str(error), "%s: refused as no case: %s" % (none, error))
            else:
                expect(False, "%s: refused as no case" % none)

    print("%d cases played, %d failed expectations" % (count[0], len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
