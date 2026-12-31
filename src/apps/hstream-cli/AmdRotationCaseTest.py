"""The rotation's cases on a stand-in program and a stand-in desk: no GPU, no recording and no tool.

AmdRotationCases.py is what says, on real hardware, that a game's stitched output is turned while it plays
and by a launch, and what each turn leaves in the game: for the AMD launcher, and for the one application
in its own role. This holds the cases themselves: to a program that plays and turns as each of the two does
(AmdRotationStandIn.py), which every case has to accept in its role, and to the same program doing one
thing wrong, which the case named beside each fault has to refuse, for the reason named. A third role,
`saved`, is the application's on a game the launcher calibrated: a game whose calibration is saved under an
owner, of which the three cases that hold what a launch leaves of that state are played.
"""

import contextlib
import io
import json
import os
from pathlib import Path
import shlex
import sys
import tempfile

START = "60"

# The cases of the role `saved`: what a launch leaves of a calibration's state that is saved under an owner.
SAVED = ("turned", "saved_another", "saved_stopped")

# The stand-in doing one thing wrong, the case that refuses it, in which role, and words of the reason.
# A fault whose case is `calibrate` is refused where the invocation's game is calibrated. `quiet` is for a
# fault that leaves a run playing without the answer a step waits for: the seconds after which it is ended.
FAULTS = (
    # What every run that is talked to is held to.
    ("status", "unchanged", "launcher", ("the status",), None),
    ("status", "superseded", "one", ("the status",), None),
    ("fewer_frames", "archive_turned_twice", "launcher", ("the last record's pairs",), None),
    ("calibration_announced", "superseded", "launcher", ("a turned run printed a calibration's record",), None),
    ("calibration_announced", "recorded", "one", ("a turned run printed a calibration's record",), None),
    # The records of a calibration's end are each program's own.
    ("others_restart", "calibrate", "launcher", ("the restart's records",), None),
    ("others_restart", "calibrate", "one", ("the restart's records",), None),
    # A committed rotation.
    ("seek_taken_pending", "turned", "launcher", ("stopped at step",), 3),
    ("seek_taken_pending", "turned", "one", ("stopped at step",), 3),
    ("pause_waits_for_mask", "turned", "launcher", ("The pause waited for the mask",), None),
    # A mask that ends by itself before the case's seek is answered: the cases hold a stand-in's mask until
    # what has to land in it has (AmdRotationCases.py, mask_stands), and a stand-in that does not stand fails.
    ("mask_ends_early", "turned", "launcher", ("a committed rotation", "stopped at step"), 3),
    ("paused_takes_frame", "turned", "launcher", ("A paused output took a frame",), None),
    # The launcher's pause settles: the pairs under way are no launcher's to say during a pause.
    ("pause_unsettled", "turned", "launcher", ("A paused output took a frame",), None),
    ("corners_kept", "turned", "launcher", ("the corners of the output the run left stayed",), None),
    ("no_retired_mark", "turned", "one", ("The retired corners are not marked",), None),
    ("rotation_saved", "turned", "launcher", ("A live rotation was saved",), None),
    # The launcher's admission says its record, and the application none.
    ("admitted_missing", "turned", "launcher", ("the admission's record",), None),
    ("admitted_said", "turned", "one", ("a record of the launcher's admission",), None),
    # What the launcher refuses of an epoch, and what no program applies.
    ("stale_taken", "refused", "launcher", ("stopped at step",), 3),
    ("batch_partly", "refused", "launcher", ("Part of a refused command was applied",), None),
    ("unusable_applied", "refused", "one", ("An unusable value was applied",), None),
    # A Stop during a mask, as the launcher answers it.
    ("stop_plays_behind", "stopped", "launcher", ("A pair behind the mask was played",), None),
    ("stop_uncounted", "stopped", "launcher", ("The pairs behind the mask were not counted",), None),
    # The stitched panorama binds nothing to its output.
    ("panorama_masks", "stitched", "launcher", ("Stitched playback made a mask",), None),
    ("panorama_retires", "stitched", "one", ("The authorization was retired without a mask",), None),
    ("abandoned_kept", "abandoned", "launcher", ("the abandoned rotation was not settled",), None),
    ("abandoned_kept", "abandoned", "one", ("the abandoned rotation was not settled",), None),
    ("rink_not_followed", "rink_layer", "one", ("stopped at step",), 3),
    ("one_geometry", "recorded", "launcher", ("the recording's geometries",), None),
    # The recorded camera of a seek behind a turn is each program's own.
    ("recording_other", "seek_camera", "launcher", ("stopped at step",), 3),
    ("recording_other", "seek_camera", "one", ("stopped at step",), 3),
    # A rotation in a run that replays: the launcher refuses the epoch and plays on, the application's run
    # ends by name with no mask begun and the game as it was.
    ("replay_turned", "replayed", "launcher", ("stopped at step",), 3),
    ("replay_ends", "replayed", "launcher", ("stopped at step",), None),
    ("replay_turned", "replayed", "one", ("a mask was begun under a replay",), None),
    ("replay_plays_on", "replayed", "one", ("the run did not end by name",), None),
    ("replay_publishes", "replayed", "one", ("rollback r1",), None),
    # Pairs dropped under a superseded publication.
    ("drop_uncounted", "dropped", "launcher", ("No pair was dropped under the superseded publication",), None),
    ("drop_uncounted", "dropped", "one", ("No pair was dropped under the superseded publication",), None),
    ("gap_closed", "dropped", "one", ("A picture is not at its pair's time",), None),
    ("newer_waits", "dropped", "launcher", ("The newer epoch waited for the mask",), None),
    ("seek_forgets_dropped", "dropped_then_sought", "one",
     ("The pairs dropped before the seek were not counted",), None),
    ("one_mask", "same_again", "launcher", ("the masks made",), None),
    # The launcher's gate at the run's start, and its two waits behind a Stop.
    ("no_gate", "at_start", "launcher", ("The epoch did not wait for the run's first frame",), None),
    ("mask_timed", "end_deadline", "launcher", ("The wait for the mask had a deadline",), None),
    ("drain_untimed", "end_deadline", "launcher", ("was not reported",), None),
    ("capture_waits", "captured_in_mask", "launcher", ("The capture",), None),
    ("no_picture", "captured_when_paused", "one", ("The capture wrote no picture",), None),
    ("auto_reloads", "automatic_mask", "one", ("An automatic mask was made from a kept frame",), None),
    # A launch at the saved rotation, and at another.
    ("again_calibrates", "saved_again", "launcher", ("Play at the saved rotation",), None),
    ("angle_saved", "saved_another", "launcher", ("a launch's angle was saved",), None),
    ("angle_saved", "saved_another", "one", ("a launch's angle was saved",), None),
    ("maps_replaced", "saved_another", "one", ("the launch replaced the maps",), None),
    ("corners_stay", "saved_another", "launcher", ("the corners stayed",), None),
    ("refusal_writes", "saved_refused", "launcher", ("a refused launch changed",), None),
    ("refusal_writes", "saved_refused", "one", ("a refused launch changed",), None),
    # The launcher's refusal behind its reservation says the calibration's failure record, and the
    # application's none.
    ("reserved_other", "saved_refused", "launcher", ("a refused launch's records of a calibration",), None),
    ("reserved_other", "saved_refused", "one", ("a refused launch's records of a calibration",), None),
    ("stopped_keeps_mask", "saved_stopped", "one", ("a stopped launch left the old output",), None),
    # The saved calibration's state is the game's. One saved under an owner stays complete under that owner
    # behind a launch at another rotation, and has its mask marked pending behind one stopped in its mask's
    # pass, whichever program plays; a game that saves none gets none.
    ("owned_state_lost", "saved_another", "launcher", ("the saved state's owner",), None),
    ("owned_state_lost", "saved_another", "saved", ("the saved state's owner",), None),
    ("stop_not_pending", "saved_stopped", "launcher",
     ("a launch stopped in its mask's pass left the mask's state",), None),
    ("owned_stop_complete", "saved_stopped", "saved",
     ("a launch stopped in its mask's pass left the mask's state",), None),
    ("state_written", "saved_another", "one", ("a game without a saved state under an owner got one",), None),
    ("state_written", "saved_stopped", "one", ("a game without a saved state under an owner got one",), None),
    # The panorama at another rotation, and a game without an owner, are each program's own.
    ("panorama_other", "saved_panorama", "launcher",
     ("The panorama at another rotation changed the saved game",), None),
    ("panorama_other", "saved_panorama", "one", ("the panorama at another rotation left the saved output",), None),
    # The launcher's reservation writes a saved game's settings again before its stitched playback and binds
    # one setting of them; the application's stitched playback leaves the settings the bytes they were.
    ("panorama_binds", "saved_panorama", "one", ("The panorama at the saved rotation changed the saved game",), None),
    ("panorama_writes_more", "saved_panorama", "launcher",
     ("The panorama at the saved rotation changed the saved game", "stitching.blend_mode"), None),
    # The launcher's stitched playback says the restart's records, and the application's none.
    ("stitched_restart_other", "saved_panorama", "launcher", ("the stitched playback's records",), None),
    ("stitched_restart_other", "saved_panorama", "one", ("the stitched playback's records",), None),
    ("forced_keeps_maps", "saved_forced", "launcher", ("The maps were not made again",), None),
    ("digits_plays", "saved_digits", "launcher", ("the status",), None),
    ("digits_plays", "saved_digits", "one", ("the status",), None),
    ("unowned_other", "saved_unowned", "launcher", ("the status",), None),
    ("unowned_other", "saved_unowned", "one", ("the status",), None),
)


def cases():
    here = str(Path(__file__).parent)
    if here not in sys.path:
        sys.path.insert(0, here)
    import AmdRotationCases
    return AmdRotationCases


def program(directory, name, role, fault=None, **more):
    """A launcher for the stand-in in one role, with one fault or none."""
    told = dict(role=role, fault=fault, pace=0.004, mask=0.35, **more)
    path = directory / name
    path.write_text("#!/bin/sh\nROTATION_STAND_IN={} exec {} -B {} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdRotationStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def main():
    module = cases()
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    with tempfile.TemporaryDirectory(prefix="rotation-case-") as scratch:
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
        for name in ("HSTREAM_AMD_TEST_MODEL_CACHE", "HSTREAM_AMD_TEST_LOGS"):
            os.environ.pop(name, None)
        programs = scratch / "programs"
        programs.mkdir()
        desk = program(programs, "desk", "desk")
        # The stand-in's archives and recordings say what they hold as text.
        reads = module.Reads(lambda path: json.loads(Path(path).read_text()),
                             lambda path: json.loads(Path(path).read_text()))
        count = [0]

        def invocation(role, fault=None, quiet=None, marks=True, **more):
            """An invocation's run with the stand-in in `role`, and that stand-in doing `fault` wrong. In the
            role `saved` the stand-in is the application's and the launcher's calibrates the game. The cases
            are told that a stand-in plays (`marks`); without that the invocation is as a program's."""
            count[0] += 1
            plays = "one" if role == "saved" else role
            good = program(programs, "%s-%d" % (role, count[0]), plays, **more)
            faulty = program(programs, "%s-%s-%d" % (role, fault, count[0]), plays, fault) if fault else good
            launcher = program(programs, "calibrates-%d" % count[0], "launcher") if role == "saved" else None
            run = module.Run(good, plays == "one", desk, source, START, scratch / ("run-%d" % count[0]),
                             str(snapshot), reads=reads, patience=120, quiet=quiet, launcher=launcher, marks=marks)
            return run, faulty

        def quietly(function):
            """What a play raised, with nothing of it printed: a case that fails prints its run."""
            with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                try:
                    return function(), None
                except Exception as error:
                    return None, str(error)

        # A program that plays and turns as each of the two does is accepted by every case its role plays,
        # and the application's on a game the launcher calibrated by the three cases of that game's state.
        for role in ("launcher", "one", "saved"):
            names = list(SAVED) if role == "saved" else [
                name for name in module.CASES if name not in module.NOT_PLAYED.get(role, {})]
            run, _ = invocation(role, quiet=30)
            failed, error = quietly(lambda: module.play(run, names))
            expect(error is None, "the %s's role: its game is calibrated: %s" % (role, (error or "")[:900]))
            for name, why in (failed or {}).items():
                expect(False, "the %s's role: %s is accepted: %s" % (role, name, why[:900]))
            expect(not run.game.claimed(), "the %s's role: the desk's claim is given back" % role)
            # Whose calibration the game's is: saved under an owner by the launcher, and not by the application.
            expect(run.owned == (role != "one"), "the %s's role: the game's state is saved under an owner: %s" % (
                role, run.owned))
        expect(len(module.CASES) == 31 and len(module.LIVE) == 21,
               "thirty-one cases, twenty-one of them during Play")
        expect(list(module.NOT_PLAYED) == ["one"] and list(module.NOT_PLAYED["one"]) == ["end_deadline"],
               "one case is not played by one role")
        # A case that is not a role's, named by hand, says why.
        run, _ = invocation("one")
        failed, error = quietly(lambda: module.play(run, ["end_deadline"]))
        expect(error is None and "not played by this program" in (failed or {}).get("end_deadline", ""),
               "a case that is not the application's says so: %s" % (failed or error))
        # A case that is none.
        run, _ = invocation("launcher")
        _, error = quietly(lambda: module.play(run, ["calibrated"]))
        expect(error is not None and "no such case" in error, "a name that is no case is refused: %s" % error)

        # Only a stand-in's launch is sent the cases' marks. What the launches of an invocation found in
        # their input, kept by the stand-in: made as a program's invocation is made, no mark; made as this
        # test makes one, a mask's two marks. The case's verdict is not asked here: a mask that does not stand
        # can end before the command that has to land in it.
        def heard(marks):
            kept = scratch / ("heard-%d" % count[0])
            run, _ = invocation("launcher", quiet=30, marks=marks, input=str(kept))
            quietly(lambda: module.play(run, ["turned"]))
            return kept.read_text().splitlines() if kept.exists() else []

        plain, marked = heard(False), heard(True)
        expect(not [line for line in plain if line.startswith("#")],
               "an invocation made as a program's sends its launches no mark: %s" % plain[:6])
        expect("#mask-stands" in marked and "#mask-may-end" in marked and all(
            line in ("#mask-stands", "#mask-may-end") for line in marked if line.startswith("#")),
               "an invocation of this test's sends a mask's two marks: %s" % marked[:6])

        # The stand-in doing one thing wrong: the invocation's game is calibrated by the stand-in that does
        # nothing wrong, and the case is then played by the one that does.
        for fault, case, role, named, quiet in FAULTS:
            run, faulty = invocation(role, fault, quiet or 30)
            what = "%s in the %s's role" % (fault, role)
            if case == "calibrate":
                run.cli = faulty
                _, error = quietly(run.calibrate)
            else:
                _, error = quietly(run.calibrate)
                expect(error is None, "%s: the game is calibrated first: %s" % (what, (error or "")[:600]))
                if error is None:
                    _, error = quietly(run.settle)
                    expect(error is None, "%s: the game is settled first: %s" % (what, (error or "")[:600]))
                if error is not None:
                    quietly(run.release)
                    continue
                run.cli = faulty
                _, error = quietly(lambda: module.play_case(run, case))
            quietly(run.release)
            if error is None:
                expect(False, "%s: %s refuses it" % (what, case))
            else:
                expect(all(word in error for word in named),
                       "%s: %s refuses it for %s: %s" % (what, case, named, error[:600]))

        # A fault leaves the cases it has no part in alone: the refusals above are the fault's.
        for fault, case, role in (("stop_uncounted", "unchanged", "launcher"), ("panorama_masks", "superseded", "one"),
                                  ("digits_plays", "saved_again", "launcher")):
            run, faulty = invocation(role, fault, 30)
            _, error = quietly(run.calibrate)
            if error is None:
                run.cli = faulty
                _, error = quietly(lambda: module.play_case(run, case))
            quietly(run.release)
            expect(error is None, "%s leaves %s alone in the %s's role: %s" % (fault, case, role, (error or "")[:600]))

    print("%d invocations, %d failed expectations" % (count[0], len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
