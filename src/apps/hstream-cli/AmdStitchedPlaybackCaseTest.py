"""The lifecycle harness's stitched playback case, on a stand-in program: no GPU and no recording.

`stitched_playback_case` is what says that a stitched playback of a saved game into the sink that discards
played, on real hardware: for the AMD launcher, and for the one application held to the launcher. This holds
the case itself: to a program that plays as the two do (AmdStitchedPlaybackStandIn.py), which every case has
to accept in both roles, and to the same program doing one thing wrong, which the case named beside each
fault has to refuse.
"""

import contextlib
from fractions import Fraction
import importlib.util
import io
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import threading
import time
import types

RATE = Fraction(60000, 1001)
# The recording: its pair 0 a little after nought, a minute and more of pairs. A run nobody stops plays for
# ten seconds and more, which is longer than a stopped run may go on after its stop.
RECORDING = {"rate": [RATE.numerator, RATE.denominator], "phase_ns": 2020838, "pairs": 4000, "pace": 0.003}
# A rate whose three periods are no decimal of nine digits, and round up there.
SEVENTH = Fraction(7)
START = "3"
# No launch of the stand-in takes this long, so one that does not end fails soon.
PATIENCE = 30


def harness():
    spec = importlib.util.spec_from_file_location(
        "lifecycle", Path(__file__).with_name("AmdProgramLifecycleTest.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def program(directory, name, application, fault=None, **recording):
    """A launcher for the stand-in in one role, with one fault or none, and what is other about its recording."""
    told = dict(RECORDING, application=application, fault=fault, **recording)
    path = directory / name
    path.write_text("#!/bin/sh\nSTITCHED_PLAYBACK_STAND_IN={} exec {} -B {} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdStitchedPlaybackStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def main():
    lifecycle = harness()
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    with tempfile.TemporaryDirectory(prefix="stitched-playback-case-") as scratch:
        scratch = Path(scratch)
        # A saved game as far as the case reads it: settings, an inventory, the two journals, artifacts.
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
        # Every launch plays a copy: the game the cases are given is as it was when all is done.
        given = lifecycle.saved_state(scratch / "games", "twin")
        programs = scratch / "programs"
        programs.mkdir()
        launcher = program(programs, "launcher", application=False)
        one = program(programs, "one", application=True)
        count = [0]
        printed = {}

        def play(case, cli, against=None, rate=RATE, line_end_after=0.8, patience=PATIENCE):
            """One case, with what it printed kept: its line of results, and the run's text when it fails."""
            count[0] += 1
            out, err = io.StringIO(), io.StringIO()
            try:
                with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                    lifecycle.stitched_playback_case(
                        cli, "twin", START, scratch / f"run-{count[0]}", case, launcher=against, rate=rate,
                        line_end_after=line_end_after, patience=patience)
            finally:
                printed["out"], printed["err"] = out.getvalue(), err.getvalue()

        def accepted(case, cli, against, what, **more):
            try:
                play(case, cli, against, **more)
            except AssertionError as refused:
                expect(False, f"{what}: {case} is accepted: {refused}")
                return None
            # The case's one line: the case, the status, the pairs and what changed in the game.
            lines = printed["out"].splitlines()
            expect(len(lines) == 1 and printed["err"] == "", f"{what}: {case} prints one line: {printed}")
            return json.loads(lines[0]) if len(lines) == 1 else None

        def refused(case, cli, against, what, *named, **more):
            try:
                play(case, cli, against, **more)
            except AssertionError as error:
                said = str(error)
                expect(all(word in said for word in named), f"{what}: {case} refuses it for {named}: {said[:300]}")
                # A case that fails prints what its run said, and no line of results.
                expect(printed["out"] == "", f"{what}: {case} prints no result: {printed['out'][:200]}")
            else:
                expect(False, f"{what}: {case} refuses it")

        # A program that plays as a playback does is accepted by every case, in both roles.
        bounded, quit = "stitched_playback_bounded", "stitched_playback_quit"
        split, interrupt = "stitched_playback_quit_split", "stitched_playback_sigint"
        whole, end = "stitched_playback_whole_periods", "stitched_playback_source_end"
        saved = "stitched_playback_saved_start"
        writes = [".hstream-rink-journal-v1", ".hstream-stitch-journal-v1", "manifest.json"]
        for case in lifecycle.STITCHED_PLAYBACK_CASES:
            result = accepted(case, launcher, None, "the launcher's role")
            expect(result is not None and (result["case"], result["exit"], result["changed"]) == (case, 0, writes),
                   f"the launcher's role: {case}: its line of results: {result}")
            result = accepted(case, one, launcher, "the one application's role")
            expect(result is not None and result["changed"] == sorted(writes + ["config.yaml"]),
                   f"the one application's role: {case}: what changed: {result}")
            if case in (bounded, saved):
                expect(result is not None and result["frames"] == 16, f"{case}: sixteen pairs: {result}")
        expect(len(lifecycle.STITCHED_PLAYBACK_CASES) == 9, "nine cases")
        # A start that takes more than a second before its first line, in which the case waits and goes on.
        accepted(bounded, program(programs, "launcher-slow", False, wait=1.3), None, "a slow start")
        # Three whole periods at a rate where their nine digits round up: the length is the nanosecond below.
        seventh = dict(rate=[SEVENTH.numerator, SEVENTH.denominator])
        launcher7, one7 = program(programs, "launcher7", False, **seventh), program(programs, "one7", True, **seventh)
        result = accepted(whole, launcher7, None, "three periods of a seventh of a second", rate=SEVENTH)
        expect(result is not None and result["frames"] == 3, f"three periods of a seventh hold three pairs: {result}")
        accepted(whole, one7, launcher7, "three periods of a seventh of a second, the one application", rate=SEVENTH)

        # One thing wrong, in the launcher's role: the case named refuses it, for the reason named.
        for fault, case, named in (
                ("one_more", bounded, ("17",)),
                ("one_less", bounded, ("15",)),
                ("one_more", "stitched_playback_one", ()),
                ("one_more", "stitched_playback_whole_periods", ()),
                ("one_more", "stitched_playback_clip", ()),
                ("gap", bounded, ()),
                ("complete_wrong", bounded, ("HSTREAM_AMD_COMPLETE frames=17",)),
                ("no_complete", bounded, ()),
                ("two_complete", quit, ()),
                ("track", bounded, ("track-observations=5",)),
                ("status", bounded, ("3",)),
                ("error_from", bounded, ()),
                ("stream_error", bounded, ()),
                ("first_late", bounded, ()),
                ("first_late", end, ()),
                ("first_late", quit, ()),
                # The first pair is the recording's, not the first one after the start.
                ("saved_start_ignored", saved, (str(RECORDING["phase_ns"]),)),
                ("period", bounded, ()),
                ("claim_left", bounded, ("claimed",)),
                ("artifact:hm_project.pto", bounded, ("an artifact of the calibration changed", "hm_project.pto")),
                ("artifact:mapping_0000_x.tif", bounded, ("an artifact of the calibration changed", ".tif")),
                ("artifact:seam_file.png", bounded, ("an artifact of the calibration changed", ".png")),
                ("artifact:stitching_canvas_provenance", bounded,
                 ("an artifact of the calibration changed", "stitching_canvas_provenance")),
                ("artifact_bytes:seam_file.png", bounded, ("an artifact of the calibration changed", ".png")),
                ("stranger", quit, ("changed in the game", "left-behind.txt")),
                ("directory", bounded, ("changed in the game", "left-behind")),
                ("dangling_link", bounded, ("changed in the game", "left-behind-link")),
                ("ends_early", end, ()),
                ("stops_itself", quit, ("ended before its stop", "10")),
                ("ignores_interrupt", interrupt, ("not stopped",)),
                ("ends_at_q", split, ("no pair between the q and its line's end",)),
                ("noise_at_q", split, ("no pair between the q and its line's end",)),
                ("leaves_a_process", bounded, ("a process is left",)),
                ("clip_no_reason", "stitched_playback_clip", ()),
                ("reason_always", bounded, ("HSTREAM_CLIP_RESULT",))):
            refused(case, program(programs, "launcher-" + fault.replace(":", "-"), False, fault), None, fault, *named)
            # What the case prints of a run it refuses is the run's own text.
            expect("HSTREAM_AMD_FRAME sequence=0 " in printed["err"],
                   f"{fault}: {case} prints its run: {printed['err'][:200]}")
        # The pairs stop a while after the `q` and the run goes on to its line's end: with two seconds to
        # the line's end, the last pair is too early.
        refused(split, program(programs, "launcher-pairs_stop_after_q", False, "pairs_stop_after_q"), None,
                "pairs that stop before the line's end", "ended before the line's end", line_end_after=2.0)
        # A run that does not end is killed when the patience it is given has passed, and nothing of it is left.
        mark = scratch / "never-ends.pid"
        os.environ["STITCHED_PLAYBACK_STAND_IN_PID"] = str(mark)
        refused(bounded, program(programs, "launcher-never_ends", False, "never_ends"), None, "a run that does not end",
                "no end", patience=3)
        del os.environ["STITCHED_PLAYBACK_STAND_IN_PID"]
        try:
            os.kill(int(mark.read_text()), 0)
        except ProcessLookupError:
            pass
        else:
            expect(False, "a run that does not end: its process is gone when the case has failed")
            os.kill(int(mark.read_text()), 9)
        # A fault leaves the cases it has no part in alone: the refusals above are the fault's.
        accepted(quit, program(programs, "launcher-one_more-quit", False, "one_more"), None, "one pair more, unbounded")
        accepted(bounded, program(programs, "launcher-ends_at_q-bounded", False, "ends_at_q"), None,
                 "a q taken at once, in a run that is sent none")
        accepted(quit, program(programs, "launcher-ignores_interrupt-quit", False, "ignores_interrupt"), None,
                 "an interrupt ignored, in a run that is sent a q")
        accepted(bounded, program(programs, "launcher-saved_start_ignored-bounded", False, "saved_start_ignored"), None,
                 "a saved start ignored, in a run whose line names its start")

        # One thing wrong in the one application's role, beside a launcher that plays.
        for fault, case, named in (
                ("no_mode", bounded, ("HSTREAM_PIPELINE_MODE",)),
                ("no_bound_line", bounded, ()),
                ("calibration_record", bounded, ("a calibration's record",)),
                ("shifted", bounded, ("the one application against the launcher",)),
                ("one_more", bounded, ()),
                ("first_late", quit, ()),
                ("saved_start_ignored", saved, (str(RECORDING["phase_ns"]),)),
                ("stranger", bounded, ("changed in the game",))):
            refused(case, program(programs, "one-" + fault, True, fault), launcher, fault, *named)
        # And a launcher that is wrong beside an application that plays is refused too.
        refused(bounded, one, program(programs, "launcher-shifted", False, "shifted"), "a launcher half a period off",
                "the one application against the launcher")

        # The settings as another document, written by the application's role.
        changing = programs / "one-settings"
        changing.write_text("#!/bin/sh\necho 'changed: true' >> \"$HM_GAME_DIR/twin/_hockeymon/config.yaml\"\n"
                            f"exec {shlex.quote(one)} \"$@\"\n")
        changing.chmod(0o755)
        refused(bounded, str(changing), launcher, "settings changed", "the settings are another document")
        # The launcher's role may change them.
        changing_launcher = programs / "launcher-settings"
        changing_launcher.write_text(
            "#!/bin/sh\necho 'changed: true' >> \"$HM_GAME_DIR/twin/_hockeymon/config.yaml\"\n"
            f"exec {shlex.quote(launcher)} \"$@\"\n")
        changing_launcher.chmod(0o755)
        accepted(bounded, str(changing_launcher), None, "the launcher's role changes the settings")

        # A case that is none.
        refused("stitched_playback_none", launcher, None, "no such case", "no such case")

        # The game the application's configurator invalidates: the one application's ninth case.
        def stale(cli, what, *named):
            count[0] += 1
            try:
                lifecycle.stitched_playback_stale_case(cli, "twin", START, scratch / f"run-{count[0]}")
            except AssertionError as error:
                said = str(error)
                expect(bool(named) and all(word in said for word in named),
                       f"{what}: the stale game's case refuses it for {named}: {said[:300]}")
            else:
                expect(not named, f"{what}: the stale game's case refuses it")

        stale(one, "a program that invalidates the game and whose calibration then ends")
        for fault, named in (("stale_plays", ("the status", "0")),
                             ("stale_status", ("the status", "3")),
                             ("stale_silent", ("the refusal's words",)),
                             ("stale_claim", ("claimed",)),
                             ("stale_keeps_mask", ("gone from the game",)),
                             ("stale_stranger", ("new in the game", "left-behind.txt")),
                             ("stale_other_key", ("a key of the settings", "changed")),
                             ("stale_complete", ("the saved calibration's state", "complete"))):
            stale(program(programs, "one-" + fault, True, fault), fault, *named)

        after = lifecycle.saved_state(scratch / "games", "twin")
        expect(after == given, "the game the cases are given is left as it was: " + str(
            sorted(path for path in set(given) | set(after) if given.get(path) != after.get(path))))

    # A test that is killed leaves no launch behind: a launch is a session of its own, and ends with the test
    # that made it all the same (AmdProgramLifecycleTest.py, launched_apart).
    left = lifecycle.left_by_a_killed_test(
        Path(__file__).with_name("AmdProgramLifecycleTest.py"), "cases.stitched_playback(args, env, patience=120)")
    expect(not left, f"a launch whose test is killed ends with it: left {left}")
    # The row can tell: a launch in a session of its own that is given nothing is left by its killed test.
    left = lifecycle.left_by_a_killed_test(
        Path(__file__).with_name("AmdProgramLifecycleTest.py"),
        "import subprocess\nsubprocess.Popen(args, env=env, start_new_session=True).wait()")
    expect(len(left) == 1, f"a launch that is given no end with its test is left by a killed one: {left}")
    # A launch that is stopped when its test is killed ends too: a stopped process acts on a kill alone.
    left = lifecycle.left_by_a_killed_test(
        Path(__file__).with_name("AmdProgramLifecycleTest.py"), "cases.stitched_playback(args, env, patience=120)",
        stopped=True)
    expect(not left, f"a stopped launch whose test is killed ends with it: left {left}")
    # A build tool ends a test at its rule's time by its process group. The watch is a session of its own, so
    # that kill does not reach it, and the launch ends all the same.
    left = lifecycle.left_by_a_killed_test(
        Path(__file__).with_name("AmdProgramLifecycleTest.py"), "cases.stitched_playback(args, env, patience=120)",
        group=True)
    expect(not left, f"a launch whose test is killed with its process group ends with it: left {left}")
    # The row can tell: a watch that is not apart, one the test keeps in its own group, ends a launch whose
    # test's process alone is killed, and is killed with its test where the group is, which leaves the launch.
    kept_close = "\n".join([
        "import subprocess",
        "watch = subprocess.Popen([sys.executable, '-I', '-c', cases.WATCH], stdin=subprocess.PIPE)",
        "launch = subprocess.Popen(args, env=env, start_new_session=True)",
        "watch.stdin.write(('%d %s\\n' % (launch.pid, cases.started_at(launch.pid))).encode())",
        "watch.stdin.flush()",
        "launch.wait()"])
    left = lifecycle.left_by_a_killed_test(Path(__file__).with_name("AmdProgramLifecycleTest.py"), kept_close)
    expect(not left, f"a watch in its test's own group ends the launch of a test that is killed alone: left {left}")
    left = lifecycle.left_by_a_killed_test(
        Path(__file__).with_name("AmdProgramLifecycleTest.py"), kept_close, group=True)
    expect(len(left) == 1,
           f"a watch in its test's own group is killed with that group, and the launch is left: {left}")
    # A row whose own test does not come as far as its kill is a failed expectation of the twin's, with its
    # reason, whichever count the row expects: neither nothing nor one process.
    left = lifecycle.left_by_a_killed_test(
        Path(__file__).with_name("AmdProgramLifecycleTest.py"), "raise SystemExit(3)")
    expect(len(left) == 2 and "ended by itself, with status 3" in left[1],
           f"a row whose own test ended before its launch says so, and is neither nothing nor one process: {left}")
    # Nothing of a launch's life hangs on the thread that made it: one made by a thread that has ended goes on.
    waits, made = [sys.executable, "-c", "import time; time.sleep(60)"], []
    maker = threading.Thread(target=lambda: made.append(lifecycle.launched_apart(waits, stdin=subprocess.DEVNULL)))
    maker.start()
    maker.join()
    time.sleep(0.5)
    expect(len(made) == 1 and made[0].poll() is None, "a launch made by a thread that has ended goes on")
    # The watch itself: it ends when its input closes and its work is done, and it signals a number only as
    # a launch it was told and its test never waited for. A test that ends in order has waited for every launch
    # and told its watch so: the watch has forgotten them, and kills nothing. Where a number it still knows is
    # another process's by then, which the kernel tells by the process's start, it leaves that process alone.
    # Told a launch and nothing more, it ends the launch.
    for launch in made:
        own = lifecycle.started_at(launch.pid)
        for lines, ends, what in (
                (["%d 1" % launch.pid], False,
                 "leaves a process alone that has a told launch's number and another start"),
                (["%d %s" % (launch.pid, own), "%d -" % launch.pid], False,
                 "leaves a launch alone that its test has waited for"),
                (["%d %s" % (launch.pid, own)], True, "ends the launch it was told when its input closes")):
            watch = subprocess.Popen([sys.executable, "-I", "-c", lifecycle.WATCH], stdin=subprocess.PIPE)
            watch.stdin.write(("\n".join(lines) + "\n").encode())
            watch.stdin.close()
            try:
                status = watch.wait(timeout=30)
            except subprocess.TimeoutExpired:
                status = None
                watch.kill()
                watch.wait()
            expect(status == 0, f"a watch ends when its input closes and its work is done: {status}")
            time.sleep(0.5)
            expect((launch.poll() is not None) == ends, "a watch " + what)
        launch.kill()
        launch.wait()
    # A number that no process has says nothing of whose group it is: the watch signals nothing whose start it
    # cannot compare. A launch whose first process has ended and was waited for, with a second process still
    # in its group: a watch that is told that group, with the start its first process had, leaves it alone.
    # The second process waits for the end of a pipe from this test, and ends by itself.
    stays, held = os.pipe()
    first = lifecycle.launched_apart(
        [sys.executable, "-c", "import os\nsecond = os.fork()\nif second:\n    print(second, flush=True)\n"
                               "    os._exit(0)\nos.read(0, 1)\n"],
        stdin=stays, stdout=subprocess.PIPE)
    os.close(stays)
    second = int(first.stdout.readline() or 0)
    first.stdout.close()
    started = lifecycle.started_at(first.pid)
    first.wait()

    def lives(process, group):
        try:
            with open("/proc/%d/stat" % process) as stat:
                fields = stat.read().rsplit(")", 1)[1].split()
        except (OSError, IndexError):
            return False
        return fields[0] != "Z" and int(fields[2]) == group

    expect(second > 1 and lives(second, first.pid) and not os.path.exists("/proc/%d" % first.pid),
           f"a launch's second process lives in the launch's group when its first has ended: {second}")
    watch = subprocess.Popen([sys.executable, "-I", "-c", lifecycle.WATCH], stdin=subprocess.PIPE)
    watch.stdin.write(("%d %s\n" % (first.pid, started)).encode())
    watch.stdin.close()
    try:
        status = watch.wait(timeout=30)
    except subprocess.TimeoutExpired:
        status = None
        watch.kill()
        watch.wait()
    time.sleep(0.5)
    expect(status == 0 and lives(second, first.pid),
           f"a watch leaves a told group alone whose first process is gone: status {status}")
    os.close(held)
    # What a test tells its watch: a launch when it makes it, by its group and its start, and to forget it once
    # it has waited for it. Read from a pipe in the watch's place.
    state = sys.modules["amd_launch_watch"]
    read, write = os.pipe()
    with state.lock:
        real, state.watch = state.watch, types.SimpleNamespace(
            poll=lambda: None, stdin=types.SimpleNamespace(fileno=lambda: write))
    try:
        launch = lifecycle.launched_apart(waits, stdin=subprocess.DEVNULL)
        own = lifecycle.started_at(launch.pid)
        launch.kill()
        launch.wait()
    finally:
        with state.lock:
            state.watch = real
    os.close(write)
    told = os.read(read, 4096).decode().splitlines()
    os.close(read)
    expect(told == ["%d %s" % (launch.pid, own), "%d -" % launch.pid],
           f"a test tells its watch a launch when it makes it and to forget it when it has waited for it: {told}")

    print(f"{count[0]} cases played, {len(failures)} failed expectations")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
