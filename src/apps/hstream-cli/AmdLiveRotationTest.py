"""The desktop's Rotation control turns the stitched output of a running AMD Play.

A private recording of the two cameras is calibrated by ordinary Play with a saved rotation, so that the
launches here run the shared graph; the last case launches at no rotation, which is the default runner's, and
holds that runner's answer. Each case then plays the game, and stands in for the desktop with
`live_rotation_desk`: that process makes the calls the desktop makes (authorize, commit, roll back) and owns
the authorizations it writes, and the test sends the run the stitcher's epoch the desktop would send. As
under the desktop, the game is claimed by a process that outlives the runs, and each run is given its claim.
Requires HM_GAME_DIR, HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS, like the saved-rotation
test.

Every case runs, and the test fails at its end with the cases that failed: one run on the GPU says all of it.
Cases named after the three paths run alone, in the order they are listed here.
"""
from pathlib import Path
import hashlib
import json
import os
import re
import signal
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
import traceback

import yaml

from AmdOnePassCalibrationTest import check_restart, run, set_saved_scalar
from AmdProgramLifecycleTest import (
    SCOREBOARD_SELECTOR, board_pictures, clean_environment, dialogue, selector, verify_clip, video_stream,
    write_scoreboard_corners)

ROTATION = 2
SHARED_GRAPH = "HSTREAM_HIGH_BIT_DEPTH mode=forced-on"
CORNERS = "[[100, 100], [300, 100], [300, 180], [100, 180]]"
# The launch of AmdOnePassCalibrationTest.run, which calibrated the game.
OPTIONS = [
    "--options=stitching.control_point_matcher=akaze-hamming,"
    "stitching.control_point_filtering.epipolar_ransac=true,"
    "stitching.control_point_filtering.homography_consistency=true,"
    "pipeline.hmstitcher.calibration-frame-count=1,stitching.max_output_width=2048,"
    "stitching.rink_mask_frame_time=-00:00:01,telemetry.enabled=0,pipeline.hmplaycropper.show-scoreboard=0",
    "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey.yaml"]
EPOCH = "hmstitcher0 stitched-output-epoch="
# A playing stitcher announces nothing of a calibration for a rotation's mask. Its own line says each mask
# it made and how the mask's publication ended: OK for a mask that is saved, which is what a case waits for,
# and any other status for one that was refused, as a superseded one is.
MASK_MADE = "Rink-mask inference/publication: elapsed-ms="
MASK_PUBLISHED = re.compile(r"^Rink-mask inference/publication: elapsed-ms=\d+ status=OK$", re.M)
# The commit of a rotation that retires saved corners marks them so, and the mark stays after the mask's
# publication on both backends.
RETIRED = "stitched_output_pending_scoreboard_polygon_invalidated"


class Desk:
    """The desktop's side of a rotation: one process that authorizes, commits and rolls back."""

    def __init__(self, tool, game, env, claim=False):
        self.process = subprocess.Popen([tool, str(game)] + (["--claim"] if claim else []), env=env,
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        if claim:
            answer = self.process.stdout.readline().split()
            assert answer[:1] == ["claimed"] and len(answer) == 2, answer
            self.token = answer[1]

    def ask(self, command):
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()
        answer = self.process.stdout.readline().strip()
        assert answer and not answer.startswith("failed"), (command, answer)
        return answer

    def authorize(self, degrees, name):
        """The epoch the desktop would send, and whether an authorization was written for it."""
        answer = self.ask("authorize %s %s" % (degrees, name))
        return answer.split(" epoch=", 1)[1], answer.startswith("authorized ")

    def close(self, kill=False):
        if kill:
            self.process.kill()
        else:
            self.process.stdin.close()
        code = self.process.wait(timeout=10)
        self.process.stdout.close()
        return code


def frames(log):
    return sum(line.startswith("HSTREAM_AMD_FRAME ") for line in log)


def masks_made(log):
    return sum(line.startswith(MASK_MADE) and line.rstrip().endswith("status=OK") for line in log)


def mask_published(line):
    """A step's first part: the stitcher's line about a mask it made and published."""
    return MASK_PUBLISHED.match(line.rstrip("\n")) is not None


def said(log, text):
    return [line.rstrip("\n") for line in log if line.startswith(text)]


def announced_after_a_turn(log):
    """The calibration's records a run printed from the first epoch it admitted. A playing stitcher announces
    nothing of a calibration for a rotation's mask, so there are none. The records of a launch's own
    calibration come before the launch plays, and so before any epoch it can admit."""
    for index, line in enumerate(log):
        if line.startswith("HSTREAM_AMD_ROTATION status=admitted "):
            return [later.rstrip("\n") for later in log[index:] if later.startswith("HSTREAM_CALIBRATION ")]
    return []


def admission(log, degrees, name):
    """What the run said of the one epoch it admitted under `name`: the milliseconds its check of the game took,
    and the milliseconds it then waited before the stitcher was given the epoch."""
    records = said(log, "HSTREAM_AMD_ROTATION status=admitted degrees=%g authorization=%s " % (degrees, name))
    assert len(records) == 1, (name, said(log, "HSTREAM_AMD_ROTATION "))
    times = re.fullmatch(r".* checked-ms=(\d+) waited-ms=(\d+)", records[0])
    assert times, records
    return int(times[1]), int(times[2])


class Game:
    def __init__(self, directory):
        self.directory = directory
        self.state = directory / "_hockeymon"
        self.config = self.state / "config.yaml"
        self.mask = self.state / "rink_mask_0.png"

    def saved(self):
        return yaml.safe_load(self.config.read_text())

    def rotation(self):
        """The rotation of the output the saved mask is of."""
        output = self.saved()["rink"]["stitched_output_generation"]
        return float(re.search(r"\npost-stitch-rotate-degrees:(\S+)\n", output)[1])

    def pending(self):
        """What a live authorization that has not been published or taken back leaves in the settings."""
        return sorted(key for key in self.saved()["rink"]
                      if key.startswith("stitched_output_pending_") and key != RETIRED)

    def retired(self):
        """Whether a committed rotation retired this game's scoreboard corners, as the NVIDIA run leaves it."""
        return self.saved()["rink"].get(RETIRED)

    def corners(self):
        return self.saved()["rink"].get("scoreboard", {}).get("perspective_polygon")

    def picture(self):
        return hashlib.sha256(self.mask.read_bytes()).hexdigest()

    def claimed(self):
        return (self.state / "game-operation.yaml").exists()


def started_with(argument):
    """The process this test started with `argument`, and the processes that one started."""
    def children(pid):
        found = []
        try:
            for task in Path("/proc/%s/task" % pid).iterdir():
                found += [int(child) for child in (task / "children").read_text().split()]
        except OSError:  # A thread or a process that has ended.
            pass
        return found

    def arguments(pid):
        try:
            return Path("/proc/%d/cmdline" % pid).read_bytes().split(b"\0")
        except OSError:
            return []

    runs = [pid for pid in children("self") if argument.encode() in arguments(pid)]
    assert len(runs) == 1, ("Not one run was started with " + argument, runs)
    family = list(runs)
    for pid in family:
        family += children(pid)
    return family


def busiest_rectangle(picture, width=300, height=150, cell=10):
    """The `width` by `height` piece of a picture file whose levels vary most, as its four corners.

    A scoreboard drawn from it is unlike any even piece of Program's picture, and is the same wherever the
    same stitched frame is drawn from the same corners. The picture is read at a `cell`th of its size.
    """
    probe = subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "stream=width,height", "-of", "json",
         str(picture)], text=True, timeout=60)
    size = json.loads(probe)["streams"][0]
    columns, rows = int(size["width"]) // cell, int(size["height"]) // cell
    levels = subprocess.run(
        ["ffmpeg", "-nostdin", "-v", "error", "-i", str(picture), "-vf",
         "crop=%d:%d:0:0,scale=%d:%d:flags=area,format=gray" % (columns * cell, rows * cell, columns, rows),
         "-frames:v", "1", "-f", "rawvideo", "-"], stdout=subprocess.PIPE, check=True, timeout=120).stdout
    assert len(levels) == columns * rows, (len(levels), columns, rows)
    # Sums of the levels and of their squares over every rectangle from the picture's corner.
    sums = [[0] * (columns + 1) for _ in range(rows + 1)]
    squares = [[0] * (columns + 1) for _ in range(rows + 1)]
    for row in range(rows):
        for column in range(columns):
            level = levels[row * columns + column]
            sums[row + 1][column + 1] = sums[row][column + 1] + sums[row + 1][column] - sums[row][column] + level
            squares[row + 1][column + 1] = (
                squares[row][column + 1] + squares[row + 1][column] - squares[row][column] + level * level)
    wide, tall = width // cell, height // cell
    assert wide < columns and tall < rows, (size, width, height)

    def over(table, row, column):
        return (table[row + tall][column + wide] - table[row][column + wide] - table[row + tall][column]
                + table[row][column])

    spread, row, column = max(
        (over(squares, row, column) * wide * tall - over(sums, row, column) ** 2, row, column)
        for row in range(1, rows - tall) for column in range(1, columns - wide))
    assert spread > 0, "The picture is one level everywhere"
    left, top = column * cell, row * cell
    return [[left, top], [left + width, top], [left + width, top + height], [left, top + height]]


def line_starting(text):
    """A step's first part: the line itself, where it begins with `text`, for a step that reads it."""
    return lambda line: line if line.startswith(text) else None


def after_frames(count):
    """A step's first part: true at the `count`th pair reported from here on."""
    seen = [0]

    def match(line):
        if line.startswith("HSTREAM_AMD_FRAME "):
            seen[0] += 1
        return seen[0] >= count
    return match


def main():
    cli, snapshot, desk_tool = (str(Path(arg).resolve()) for arg in sys.argv[1:4])
    only = sys.argv[4:]
    source = Path(os.environ["HM_GAME_DIR"]) / os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    cameras = yaml.safe_load((source / "_hockeymon/config.yaml").read_text())["game"]["videos"]
    with tempfile.TemporaryDirectory(prefix="amd-live-rotation-") as tmp:
        root = Path(tmp)
        game = Game(root / "turned-game")
        for side in ("left", "right"):
            for chapter in cameras[side]:
                path = source / chapter
                destination = game.directory / (
                    path.relative_to(source) if path.is_relative_to(source) else path.name)
                destination.parent.mkdir(parents=True, exist_ok=True)
                destination.symlink_to(path.resolve(strict=True))
        env = clean_environment()
        env.update(HM_GAME_DIR=str(root), HM_OUTPUT_WORK_DIR=str(root / "output"),
                   HSTREAM_USER_CONFIG_SNAPSHOT=snapshot)
        game.state.mkdir()
        game.config.write_text("stitching:\n  post_stitch_rotate_degrees: %s\n" % ROTATION)
        calibrated = run(cli, game.directory, start, env)
        assert check_restart(calibrated) > 0 and SHARED_GRAPH in calibrated, calibrated[-4000:]
        assert game.rotation() == ROTATION and not game.pending(), game.saved()["rink"]
        # The desktop owns the game while its runs play, and so can change the game's settings beside them.
        owner = Desk(desk_tool, game.directory, env, claim=True)
        env.update(HSTREAM_GAME_OPERATION_GAME=str(game.directory), HSTREAM_GAME_OPERATION_TOKEN=owner.token)

        def launch(*extra, sinks="FAKE", seconds=90):
            """A launch at the rotation the saved mask is of, long enough to be talked to."""
            return [cli, "-g", game.directory.name, "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks,
                    "--start-time=" + start, "-t=%d" % seconds, "--stitch-rotate-degrees=%g" % game.rotation(),
                    *OPTIONS, *extra]

        def played(result, steps, what):
            code, log, taken = result
            assert taken == len(steps), (what, "stopped at step", taken, "".join(log)[-5000:])
            assert code == 0, (what, code, "".join(log)[-5000:])
            assert SHARED_GRAPH in "".join(log), (what, "did not run the shared graph")
            assert not announced_after_a_turn(log), (
                what, "A turned run printed a calibration's record", announced_after_a_turn(log))
            return log

        def write_corners():
            game.config.write_text(
                set_saved_scalar(game.config.read_text(), ["rink", "scoreboard", "perspective_polygon"], CORNERS))

        summary, failures = {}, []

        def case(function):
            began = time.monotonic()
            try:
                summary[function.__name__] = function()
            except BaseException as error:  # A case that fails does not stop the others.
                failures.append(function.__name__)
                print("=== %s FAILED: %s" % (function.__name__, error), file=sys.stderr)
                traceback.print_exc()
            finally:
                print("=== %s took %.1f s; the saved mask is of %s degrees" % (
                    function.__name__, time.monotonic() - began, game.rotation()), file=sys.stderr, flush=True)

        def turned():
            """A rotation is committed while the run plays, and the run answers while the mask is made."""
            write_corners()
            before = game.picture()
            desk, state = Desk(desk_tool, game.directory, env), {}

            def turn(_):
                state["epoch"], authorized = desk.authorize(5, "a1")
                assert authorized, state
                return "@set-properties " + EPOCH + state["epoch"]

            def committed(_):
                desk.ask("commit a1")
                return "@seek 0 4"

            def pause(_):
                state["asked"] = time.monotonic()
                return "@process-pause 3"

            def prepared(line):
                assert not line.startswith(MASK_MADE), "The pause waited for the mask"
                if line.startswith("HSTREAM_PROCESS_PAUSE status=prepared generation=3"):
                    state["prepared"] = time.monotonic()
                    return True
                return False

            def turn_again(_):
                # Long enough for a frame of the changed output to reach an output, were a paused one to take it.
                time.sleep(1.5)
                return "@set-properties " + EPOCH + state["epoch"]

            refusal = "runtime command failed: hmstitcher0 stitched-output-epoch: "

            def refused_while_paused(line):
                assert "the stitched output is not turned while the run is paused" in line, line
                return "@process-resume 3"

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", turn),
                (lambda line: line == "runtime property " + EPOCH + state["epoch"] + "\n", committed),
                # The stitcher's worker is making the mask of the changed output. The run refuses a seek, takes
                # another property and is paused, each answered while the worker works.
                ("HSTREAM_SEEK status=failed generation=4 reason=rotation-pending", "@set-properties hmstitcher0 exposure=0.1"),
                ("runtime property hmstitcher0 exposure=0.1", pause),
                (prepared, None),
                # The mask is finished during the pause. The changed output's frames wait for the outputs, which
                # take none before the resume, and an epoch is refused until then.
                (mask_published, turn_again),
                (line_starting(refusal), refused_while_paused),
                ("HSTREAM_PROCESS_PAUSE status=resumed generation=3", None),
                # A frame of the changed output has left the stitcher: the run seeks again.
                ("HSTREAM_AMD_FRAME ", "@seek 0 5"),
                ("HSTREAM_SEEK status=ok generation=5 ", None),
                (after_frames(10), "@quit"),
            ]
            try:
                log = played(dialogue(launch(), env, steps), steps, "a committed rotation")
            finally:
                desk.close()
            text = "".join(log)
            assert text.index("HSTREAM_SEEK status=failed generation=4") < MASK_PUBLISHED.search(text).start(), \
                "The mask was made first"
            assert state["prepared"] - state["asked"] < 3, ("A pause during the mask pass waited", state)
            held = text[text.index("HSTREAM_PROCESS_PAUSE status=prepared generation=3"):text.index(refusal)]
            assert MASK_PUBLISHED.search(held) and "HSTREAM_AMD_FRAME " not in held, (
                "A paused output took a frame", held)
            assert game.rotation() == 5 and game.picture() != before, "The changed output's mask was not saved"
            assert not game.pending() and game.corners() is None, (game.pending(), game.corners())
            assert game.retired() is True, "The retired corners are not marked as the NVIDIA run marks them"
            assert game.saved()["stitching"]["post_stitch_rotate_degrees"] == ROTATION, "A live rotation was saved"
            assert not said(log, "HSTREAM_AMD_ROTATION status=dropped"), said(log, "HSTREAM_AMD_ROTATION ")
            checked, waited = admission(log, 5, "a1")
            assert checked + waited < 2000, ("The epoch's answer took", checked, waited)
            # The run was playing: the mask's reader held the output's mask, and no frame had a mask to read.
            assert waited < 200, ("An epoch asked of a playing run waited", waited)
            return dict(frames=frames(log), checked_ms=checked, waited_ms=waited,
                        pause_s=round(state["prepared"] - state["asked"], 3))

        def refused():
            """An epoch the game does not back, one that is not the last of its command, and one whose command
            cannot be applied, change nothing."""
            write_corners()
            before, rotation = game.picture(), game.rotation()
            desk, state = Desk(desk_tool, game.directory, env), {}

            def superseded(_):
                state["old"], _ = desk.authorize(7, "b1")
                state["new"], _ = desk.authorize(8, "b2")
                return "@set-properties " + EPOCH + state["old"]

            def rolled_back(line):
                assert "superseded" in line, line
                assert desk.ask("rollback b2") == "rolled-back b2 restored=b1"
                assert desk.ask("rollback b1") == "rolled-back b1 restored=none"
                state["first"], _ = desk.authorize(7, "b3")
                return "@set-properties %s%s;hmstitcher0 exposure=0.2" % (EPOCH, state["first"])

            def not_last(line):
                assert "the last of its command" in line, line
                assert desk.ask("rollback b3") == "rolled-back b3 restored=none"
                # An epoch the game backs, behind an assignment that cannot be applied: the run has admitted
                # the epoch by the time the command fails, and the stitcher is not given it.
                state["unapplied"], authorized = desk.authorize(7, "b4")
                assert authorized, state
                return "@set-properties hmstitcher0 exposure=much;%s%s" % (EPOCH, state["unapplied"])

            def forgotten(line):
                assert line.startswith("runtime command failed: hmstitcher0 exposure"), line
                assert desk.ask("rollback b4") == "rolled-back b4 restored=none"
                # A run that still held the epoch would refuse a seek, as it does while a rotation is pending.
                return "@seek 0 7"

            failure = "runtime command failed: hmstitcher0 stitched-output-epoch: "
            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", superseded),
                (line_starting(failure), rolled_back),
                (line_starting(failure), not_last),
                (line_starting("runtime command failed: "), forgotten),
                ("HSTREAM_SEEK status=ok generation=7 ", None),
                (after_frames(10), "@quit"),
            ]
            try:
                log = played(dialogue(launch(), env, steps), steps, "a refused rotation")
            finally:
                desk.close()
            assert game.rotation() == rotation and game.picture() == before and not game.pending(), game.saved()["rink"]
            assert game.corners() == yaml.safe_load(CORNERS), "A refused rotation did not leave the corners"
            assert MASK_MADE not in "".join(log) and not said(log, "HSTREAM_AMD_ROTATION "), "A refused epoch did something"
            assert "runtime property hmstitcher0 exposure=much" not in "".join(log), "An unusable value was applied"
            assert "runtime property hmstitcher0 exposure=0.2" not in "".join(log), "Part of a refused command was applied"
            return dict(frames=frames(log))

        def superseded():
            """A second rotation asked for while the first one's mask is on its way: the run ends on the second."""
            before = game.picture()
            desk, state = Desk(desk_tool, game.directory, env), {}

            def first(_):
                state["first"], _ = desk.authorize(7, "c1")
                return "@set-properties " + EPOCH + state["first"]

            def second(_):
                desk.ask("commit c1")
                # The desktop authorizes under the artifact lock, which a mask pass holds: this returns
                # before the first rotation's mask is published or after it, never during.
                state["second"], _ = desk.authorize(9, "c2")
                return "@set-properties " + EPOCH + state["second"]

            def both(_):
                desk.ask("commit c2")
                return None

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", first),
                (lambda line: line == "runtime property " + EPOCH + state["first"] + "\n", second),
                (lambda line: line == "runtime property " + EPOCH + state["second"] + "\n", both),
                (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == 9, None),
                (after_frames(10), "@quit"),
            ]
            try:
                log = played(dialogue(launch(), env, steps), steps, "a superseded rotation")
            finally:
                desk.close()
            assert game.rotation() == 9 and game.picture() != before and not game.pending(), game.saved()["rink"]
            dropped = said(log, "HSTREAM_AMD_ROTATION status=dropped pairs=")
            return dict(frames=frames(log), masks=masks_made(log),
                        dropped=int(dropped[0].rsplit("=", 1)[1]) if dropped else 0)

        def stopped():
            """A Stop while the mask is being made: the mask is published, and the pairs behind it are not played."""
            archive = root / "stopped.mp4"
            desk, state = Desk(desk_tool, game.directory, env), {}

            def turn(_):
                state["epoch"], _ = desk.authorize(11, "d1")
                return "@set-properties " + EPOCH + state["epoch"]

            def stop(_):
                desk.ask("commit d1")
                state["asked"] = time.monotonic()
                return "@quit"

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", turn),
                (lambda line: line == "runtime property " + EPOCH + state["epoch"] + "\n", stop),
            ]
            try:
                log = played(
                    dialogue(launch("--options=video_out.output_video_path=" + str(archive), sinks="ENCODE_FILE"),
                             env, steps), steps, "a stop during a rotation")
                took = time.monotonic() - state["asked"]
            finally:
                desk.close()
            text = "".join(log)
            assert MASK_PUBLISHED.search(text) and game.rotation() == 11 and not game.pending(), game.saved()["rink"]
            # The run's end reaches the outputs ahead of the pairs that waited behind the mask. None of them is
            # played, the archive ends at the last frame of the output the run was on, and they are counted.
            assert "HSTREAM_AMD_FRAME " not in text[MASK_PUBLISHED.search(text).start():], \
                "A pair behind the mask was played"
            lost = re.search(r"^HSTREAM_AMD_ROTATION status=dropped pairs=(\d+)$", text, re.M)
            assert lost and int(lost[1]) > 0, "The pairs behind the mask were not counted"
            complete = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) ", text, re.M)
            assert complete and int(complete[1]) >= 10 and int(complete[1]) == frames(log), text[-3000:]
            # The desktop ends a run that has not stopped after thirty seconds.
            assert took < 25, ("The stop took", took)
            streams = json.loads(subprocess.check_output(
                ["ffprobe", "-v", "error", "-show_streams", "-of", "json", str(archive)], text=True, timeout=20))
            verify_clip(archive, int(complete[1]),
                        audio=any(stream["codec_type"] == "audio" for stream in streams["streams"]))
            return dict(frames=int(complete[1]), dropped=int(lost[1]), stop_s=round(took, 1))

        def stitched():
            """Stitched playback turns its picture, and makes no mask: nothing is bound to its output."""
            before, rotation = game.picture(), game.rotation()
            desk, state = Desk(desk_tool, game.directory, env), {}

            def turn(_):
                state["epoch"], authorized = desk.authorize(13, "e1")
                assert authorized
                return "@set-properties " + EPOCH + state["epoch"]

            def committed(_):
                desk.ask("commit e1")
                return None

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", turn),
                (lambda line: line == "runtime property " + EPOCH + state["epoch"] + "\n", committed),
                (after_frames(10), "@quit"),
            ]
            try:
                code, log, taken = dialogue(launch("--stitching-calibration-only"), env, steps)
                assert taken == len(steps) and code == 0, (taken, code, "".join(log)[-5000:])
                # A mask made here would be a rotation's, which the stitcher does not announce: its own line
                # would say it. The launch's own records are another matter and are left alone.
                assert MASK_MADE not in "".join(log), "Stitched playback made a mask"
                assert "HSTREAM_CALIBRATION stage=rink-mask" not in "".join(log), "Stitched playback announced a mask"
                assert game.rotation() == rotation and game.picture() == before, "Stitched playback replaced the mask"
                # The authorization is the desktop's to take back when the run has ended.
                assert game.pending(), "The authorization was retired without a mask"
                assert desk.ask("rollback e1") == "rolled-back e1 restored=none"
            finally:
                desk.close()
            assert not game.pending(), game.pending()
            return dict(frames=frames(log))

        def unchanged():
            """The rotation the game already has needs no authorization, and makes nothing."""
            before, settings = game.picture(), game.saved()
            desk, state = Desk(desk_tool, game.directory, env), {}

            def turn(_):
                state["epoch"], authorized = desk.authorize("%g" % game.rotation(), "f1")
                assert not authorized, state
                return "@set-properties " + EPOCH + state["epoch"]

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", turn),
                (lambda line: line == "runtime property " + EPOCH + state["epoch"] + "\n", None),
                (after_frames(10), "@quit"),
            ]
            try:
                log = played(dialogue(launch(), env, steps), steps, "the same rotation")
            finally:
                desk.close()
            assert "HSTREAM_CALIBRATION " not in "".join(log), "The same rotation made a mask"
            assert game.picture() == before and game.saved() == settings, "The same rotation changed the game"
            return dict(frames=frames(log))

        def abandoned():
            """A desktop that ended in the middle of a rotation: the next launch puts the corners back."""
            write_corners()
            rotation = game.rotation()
            desk = Desk(desk_tool, game.directory, env)
            desk.authorize(15, "g1")
            desk.ask("commit g1")
            desk.close(kill=True)
            assert game.pending() and game.corners() is None, (game.pending(), game.corners())
            done = subprocess.run(launch(seconds=1), env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, text=True, timeout=600)
            log = done.stdout
            assert done.returncode == 0, (done.returncode, log[-4000:])
            assert "HSTREAM_CALIBRATION " not in log and SHARED_GRAPH in log, log[-4000:]
            assert not game.pending() and game.corners() == yaml.safe_load(CORNERS), (game.pending(), game.corners())
            assert game.rotation() == rotation
            return dict(frames=len(re.findall(r"^HSTREAM_AMD_FRAME ", log, re.M)))

        def rink_layer():
            """The preview's Rink layer takes the changed output's mask."""
            preview = dict(env, HSTREAM_AMD_PREVIEW_OFFSCREEN="1")
            desk, state = Desk(desk_tool, game.directory, env), {"loaded": 0, "applied": False}
            loaded = "HSTREAM_PREVIEW_OVERLAY channel=program rink-mask="

            def tinted(line):
                if line.startswith(loaded) and line.rstrip().endswith("status=loaded"):
                    state["loaded"] += 1
                if line.startswith("HSTREAM_PREVIEW_OVERLAYS status=applied generation=2 players=0 play=0 rink=1"):
                    state["applied"] = True
                return state["applied"] and state["loaded"] == 1

            def turn(_):
                state["epoch"], _ = desk.authorize(17, "h1")
                return "@set-properties " + EPOCH + state["epoch"]

            def committed(_):
                desk.ask("commit h1")
                return None

            def tinted_again(line):
                if line.startswith(loaded) and line.rstrip().endswith("status=loaded"):
                    state["loaded"] += 1
                return state["loaded"] == 2

            steps = [
                ("HSTREAM_PREVIEW channel=program status=ready generation=1 ", "@set-preview-overlays 2 0 0 1"),
                (tinted, turn),
                (lambda line: line == "runtime property " + EPOCH + state["epoch"] + "\n", committed),
                (mask_published, None),
                (tinted_again, None),
                (after_frames(5), "@quit"),
            ]
            try:
                log = played(
                    dialogue(launch("--ui-preview-windows=program:1001,stitched:1002", "--ui-preview-active=program",
                                    "--options=pipeline.hmaudio.enable=0", sinks="RENDER"), preview, steps),
                    steps, "the Rink layer across a rotation")
            finally:
                desk.close()
            assert game.rotation() == 17 and not game.pending(), game.saved()["rink"]
            assert "status=validation-failed" not in "".join(log), "".join(log)[-3000:]
            return dict(frames=frames(log), masks_on_device=state["loaded"])

        def recorded():
            """A recording keeps each output's geometry, and every frame under the one it was stitched as."""
            recordings, name = root / "recordings", "live-rotation"
            settings = "--options=pipeline.ds-playtracker.private-properties."
            desk, state = Desk(desk_tool, game.directory, env), {}

            def turn(_):
                state["epoch"], _ = desk.authorize(19, "i1")
                return "@set-properties " + EPOCH + state["epoch"]

            def committed(_):
                desk.ask("commit i1")
                return None

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", turn),
                (lambda line: line == "runtime property " + EPOCH + state["epoch"] + "\n", committed),
                (mask_published, None),
                (after_frames(10), "@quit"),
            ]
            try:
                log = played(
                    dialogue(launch(settings + "telemetry-db-dir=" + str(recordings),
                                    settings + "telemetry-game-id=" + name), env, steps),
                    steps, "a recorded rotation")
            finally:
                desk.close()
            assert game.rotation() == 19 and not game.pending(), game.saved()["rink"]
            database = recordings / (name + "_telemetry-1.db")
            connection = sqlite3.connect("file:%s?mode=ro" % database, uri=True)
            try:
                runs = connection.execute("SELECT completed, outcome, sample_count FROM runs").fetchall()
                geometries = connection.execute(
                    "SELECT geometry_id, revision, mask_sha256 FROM geometries ORDER BY geometry_id").fetchall()
                order = [row[0] for row in connection.execute("SELECT geometry_id FROM frames ORDER BY sample_id")]
            finally:
                connection.close()
            assert len(runs) == 1 and runs[0][0] == 1, runs
            assert len(geometries) == 2, [row[:2] for row in geometries]
            (first, launch_revision, launch_mask), (second, turned_revision, turned_mask) = geometries
            assert launch_revision.endswith("\n:") and "\npost-stitch-rotate-degrees:19\n" in turned_revision, geometries
            assert turned_revision.endswith("\n:i1") and launch_mask != turned_mask, geometries
            # Frames come under the launch's geometry and then under the turned one, with none back.
            assert order == sorted(order) and set(order) == {first, second}, order
            assert order.count(first) >= 10 and order.count(second) >= 10, (order.count(first), order.count(second))
            assert len(order) == runs[0][2] == frames(log), (len(order), runs, frames(log))
            return dict(frames=frames(log), before=order.count(first), after=order.count(second))

        def seek_camera():
            """A seek takes a recording's camera only where the recording is of the output the run is on then."""
            name = game.directory.name
            recordings = root / "seek-recordings"
            settings = "--options=pipeline.ds-playtracker.private-properties."
            # A recording names its detector's file once where that file is not the structural file's own: a
            # seek reads the person roles from it, and refuses a recording that names it twice.
            detector = "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"
            done = subprocess.run(
                launch(detector, settings + "telemetry-db-dir=" + str(recordings),
                       settings + "telemetry-game-id=" + name, seconds=2),
                env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                timeout=600)
            recorded_run = recordings / (name + "_telemetry-1.db")
            assert done.returncode == 0 and recorded_run.is_file(), (done.returncode, done.stdout[-4000:])
            published = game.directory / (name + "_telemetry-1.db")
            took = "HSTREAM_SEEK_TRACKER source=recording database=%s origin=recorded elapsed_ms=" % published
            passed = "HSTREAM_SEEK_TRACKER skipped=%s reason=it was recorded from another stitched output" % published
            desk, state = Desk(desk_tool, game.directory, env), {}

            def turn(_):
                state["epoch"], _ = desk.authorize(21, "j1")
                return "@set-properties " + EPOCH + state["epoch"]

            def committed(_):
                desk.ask("commit j1")
                return None

            steps = [
                # Half a second into the recording, on the output it was recorded from: its camera is taken.
                ("HSTREAM_AMD_FRAME sequence=10 ", "@seek 500000000 1"),
                (took, None),
                ("HSTREAM_SEEK status=ok generation=1 ", None),
                (after_frames(10), turn),
                (lambda line: line == "runtime property " + EPOCH + state["epoch"] + "\n", committed),
                (mask_published, None),
                # The same place once the output is turned: the recording is of another output.
                ("HSTREAM_AMD_FRAME ", "@seek 500000000 2"),
                (passed, None),
                ("HSTREAM_SEEK_TRACKER source=last-position", None),
                ("HSTREAM_SEEK status=ok generation=2 ", None),
                (after_frames(5), "@quit"),
            ]
            try:
                published.write_bytes(recorded_run.read_bytes())
                log = played(dialogue(launch(detector), env, steps), steps, "a seek across a rotation")
            finally:
                published.unlink(missing_ok=True)
                desk.close()
            assert game.rotation() == 21 and not game.pending(), game.saved()["rink"]
            return dict(frames=frames(log))

        def dropped():
            """Pairs the stitcher drops under a superseded publication are counted, and the archive holds the rest."""
            archive = root / "dropped.mp4"
            desk, state = Desk(desk_tool, game.directory, env), {}

            def first(_):
                state["first"], _ = desk.authorize(23, "k1")
                return "@set-properties " + EPOCH + state["first"]

            def committed(_):
                desk.ask("commit k1")
                return None

            def superseded_in_the_pass(_):
                # The stitcher's worker has read the stitched frame back and begins the inference, under the
                # artifacts' lock, which the desktop's own authorization would wait for. A newer one written
                # now has the first mask's publication refused as superseded. Its epoch is sent at once: the
                # run answers while the worker still holds the artifacts, as the desktop needs it to.
                state["second"] = desk.ask("supersede 25 k2").split(" epoch=", 1)[1]
                state["asked"] = time.monotonic()
                return "@set-properties " + EPOCH + state["second"]

            def both(_):
                state["answered"] = time.monotonic()
                desk.ask("commit k2")
                return None

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", first),
                (lambda line: line == "runtime property " + EPOCH + state["first"] + "\n", committed),
                ("HSTREAM_TIMING scope=calibration step=mask-readback ", superseded_in_the_pass),
                (lambda line: line == "runtime property " + EPOCH + state["second"] + "\n", both),
                (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == 25, None),
                (after_frames(10), "@quit"),
            ]
            try:
                log = played(
                    dialogue(launch("--options=video_out.output_video_path=" + str(archive), sinks="ENCODE_FILE"),
                             env, steps), steps, "a superseded publication")
            finally:
                desk.close()
            text = "".join(log)
            assert game.rotation() == 25 and not game.pending(), game.saved()["rink"]
            # The newer epoch was answered while the first mask was still being made, and within the three
            # seconds the desktop gives a command.
            answer, refusal = "runtime property " + EPOCH + state["second"] + "\n", "Field-mask publication superseded"
            assert refusal in text and text.index(answer) < text.index(refusal), "The newer epoch waited for the mask"
            assert state["answered"] - state["asked"] < 2, ("The newer epoch's answer took", state)
            lost = re.search(r"^HSTREAM_AMD_ROTATION status=dropped pairs=(\d+)$", text, re.M)
            assert lost and int(lost[1]) > 0, "No pair was dropped under the superseded publication"
            complete = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) ", text, re.M)
            assert complete and int(complete[1]) == frames(log), (complete and complete[1], frames(log))
            # The archive holds the frames that were stitched and decodes whole.
            streams = json.loads(subprocess.check_output(
                ["ffprobe", "-v", "error", "-show_streams", "-of", "json", str(archive)], text=True, timeout=20))
            lengths = {stream["codec_type"]: float(stream["duration"]) for stream in streams["streams"]}
            video = next(stream for stream in streams["streams"] if stream["codec_type"] == "video")
            assert int(video["nb_frames"]) == int(complete[1]), (video["nb_frames"], complete[1])
            subprocess.run(["ffmpeg", "-v", "error", "-xerror", "-i", str(archive), "-f", "null", "-"],
                           stdout=subprocess.DEVNULL, check=True, timeout=60)
            # Each picture is shown at its own pair's time, so the dropped pairs' time is a gap between two
            # pictures, and the sound goes on through it: picture and sound stay together after the gap. The
            # length a container gives its video track is another matter, and is reported.
            numerator, denominator = (int(part) for part in video["r_frame_rate"].split("/"))
            frame = denominator / numerator
            pairs = [int(re.search(r" time-ns=(\d+)", line)[1]) for line in said(log, "HSTREAM_AMD_FRAME ")]
            expected = [(pair - pairs[0]) / 1e9 for pair in pairs]
            packets = json.loads(subprocess.check_output(
                ["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "packet=pts_time,dts_time",
                 "-of", "json", str(archive)], text=True, timeout=20))["packets"]
            shown = sorted(float(packet["pts_time"]) for packet in packets)
            decoded = sorted(float(packet["dts_time"]) for packet in packets)
            assert len(shown) == len(expected) and all(abs(a - b) < 0.001 for a, b in zip(shown, expected)), (
                "A picture is not at its pair's time", shown, expected)

            def steps_of(times):
                return [round((b - a) / frame) for a, b in zip(times, times[1:])]

            assert sorted(set(steps_of(shown))) == [1, 1 + int(lost[1])], ("The dropped pairs left no gap", steps_of(shown))
            assert abs(lengths["audio"] - (expected[-1] + frame)) < 0.001, ("The sound does not end with the last picture",
                                                                           lengths, expected[-1] + frame)
            return dict(frames=int(complete[1]), dropped=int(lost[1]), lengths=lengths,
                        gap_after_picture=steps_of(shown).index(1 + int(lost[1])),
                        decode_times_have_the_gap=1 + int(lost[1]) in steps_of(decoded),
                        answer_s=round(state["answered"] - state["asked"], 3))

        def dropped_then_sought():
            """A seek after dropped pairs: the pairs dropped before it are still counted at the run's end."""
            desk, state = Desk(desk_tool, game.directory, env), {}

            def first(_):
                state["first"], _ = desk.authorize(1, "t1")
                return "@set-properties " + EPOCH + state["first"]

            def committed(_):
                desk.ask("commit t1")
                return None

            def superseded_in_the_pass(_):
                state["second"] = desk.ask("supersede 3 t2").split(" epoch=", 1)[1]
                return "@set-properties " + EPOCH + state["second"]

            def both(_):
                desk.ask("commit t2")
                return None

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", first),
                (lambda line: line == "runtime property " + EPOCH + state["first"] + "\n", committed),
                ("HSTREAM_TIMING scope=calibration step=mask-readback ", superseded_in_the_pass),
                (lambda line: line == "runtime property " + EPOCH + state["second"] + "\n", both),
                (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == 3, "@seek 0 9"),
                ("HSTREAM_SEEK status=ok generation=9 ", None),
                (after_frames(10), "@quit"),
            ]
            try:
                log = played(dialogue(launch(), env, steps), steps, "a seek after dropped pairs")
            finally:
                desk.close()
            text = "".join(log)
            assert game.rotation() == 3 and not game.pending(), game.saved()["rink"]
            assert "Field-mask publication superseded" in text, "The first publication was not superseded"
            lost = re.search(r"^HSTREAM_AMD_ROTATION status=dropped pairs=(\d+)$", text, re.M)
            assert lost and int(lost[1]) > 0, "The pairs dropped before the seek were not counted at the end"
            complete = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) ", text, re.M)
            assert complete and int(complete[1]) == frames(log), (complete and complete[1], frames(log))
            return dict(frames=int(complete[1]), dropped=int(lost[1]))

        def same_then_other(wait, first, second, name):
            desk, state = Desk(desk_tool, game.directory, env), {}

            def turn(_):
                state["first"], authorized = desk.authorize(first, name + "1")
                assert authorized, state
                return "@set-properties " + EPOCH + state["first"]

            def committed(_):
                desk.ask("commit %s1" % name)
                return None

            def same(_):
                # The desktop's own call for the angle the completed output has. Its authorization comes back
                # empty, and the desktop then sends the epoch without one.
                state["same"], authorized = desk.authorize(first, name + "2")
                assert not authorized, state
                return "@set-properties " + EPOCH + state["same"]

            def other(_):
                # The desktop authorizes the next change as soon as that command is answered, which is before a
                # frame of the unnamed epoch has reached the mask's reader.
                state["other"], authorized = desk.authorize(second, name + "3")
                assert authorized, state
                time.sleep(wait)
                return "@set-properties " + EPOCH + state["other"]

            def other_committed(_):
                desk.ask("commit %s3" % name)
                return None

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", turn),
                (lambda line: line == "runtime property " + EPOCH + state["first"] + "\n", committed),
                (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == first, None),
                (after_frames(10), same),
                (lambda line: line == "runtime property " + EPOCH + state["same"] + "\n", other),
                (lambda line: line == "runtime property " + EPOCH + state["other"] + "\n", other_committed),
                (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == second, None),
                (after_frames(10), "@quit"),
            ]
            try:
                log = played(dialogue(launch(), env, steps), steps, "the same rotation and then another")
            finally:
                desk.close()
            assert game.rotation() == second and not game.pending(), game.saved()["rink"]
            unnamed = said(log, "HSTREAM_AMD_ROTATION status=admitted degrees=%g authorization=none " % first)
            assert len(unnamed) == 1 and masks_made(log) == 2, (unnamed, said(log, MASK_MADE))
            return dict(frames=frames(log), masks=masks_made(log))

        def same_again():
            """The control set to the angle the output has, and to another at once: the run plays on."""
            return same_then_other(0.0, 4, 6, "n")

        def same_again_later():
            """The same, with the next epoch a moment after its authorization: frames without an authorization
            reach the mask's reader while that authorization is pending."""
            return same_then_other(0.4, 8, 10, "o")

        def at_start():
            """A rotation asked for as the run starts. The desktop writes its authorization into the game when
            its control is turned and sends the epoch behind it, and asks only that the run's process is there:
            the authorization can be pending when the run's first frame reaches the mask's reader, which reads
            that frame's mask from the game, and the epoch can find that frame inside the stitcher. The run
            turns: at once and a moment later, with the queue a stitched archive puts between the stitcher and
            the reader, and with the reader's first load made slow, where the epoch has to wait for it."""
            program, panorama = root / "start-program.mp4", root / "start-stitched.mp4"
            archives = ("--options=video_out.output_video_path=" + str(program),
                        "--options=pipeline.sink5.output-file=" + str(panorama),
                        "--options=pipeline.sink5.interpolation-method=default")

            def started(degrees, name, wait, *extra, sinks="FAKE", slow_ms=0):
                desk, state = Desk(desk_tool, game.directory, env), {}

                def turn(_):
                    state["epoch"], authorized = desk.authorize(degrees, name)
                    assert authorized, state
                    time.sleep(wait)
                    state["sent"] = time.monotonic()
                    return "@set-properties " + EPOCH + state["epoch"]

                def committed(_):
                    state["answered"] = time.monotonic() - state["sent"]
                    desk.ask("commit " + name)
                    return None

                steps = [
                    ("HSTREAM_AMD_PREPARATION state=ready", turn),
                    (lambda line: line == "runtime property " + EPOCH + state["epoch"] + "\n", committed),
                    (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == degrees, None),
                    (after_frames(10), "@quit"),
                ]
                # The stitching library's own test delay: each read of the saved mask holds its locks that long.
                slowed = dict(env, HM_TEST_FIELD_MASK_PRE_DECODE_DELAY_MS=str(slow_ms)) if slow_ms else env
                try:
                    log = played(dialogue(launch(*extra, sinks=sinks), slowed, steps), steps,
                                 "a rotation at the start of a run (%s)" % name)
                finally:
                    desk.close()
                assert game.rotation() == degrees and not game.pending(), (name, game.saved()["rink"])
                assert masks_made(log) == 1 and not said(log, "HSTREAM_AMD_ROTATION status=dropped"), (
                    name, said(log, MASK_MADE), said(log, "HSTREAM_AMD_ROTATION "))
                checked, waited = admission(log, degrees, name)
                return log, round(state["answered"], 3), checked, waited

            times = {}
            # The epoch right behind its authorization, as the desktop sends it, and a moment after it.
            for name, degrees, wait in (("u1", 3, 0.0), ("u2", 9, 0.3)):
                _, answered, checked, waited = started(degrees, name, wait)
                assert answered < 3, ("The desktop gives a command three seconds", name, answered, checked, waited)
                times[name] = dict(answer_s=answered, checked_ms=checked, waited_ms=waited)
            # With both archives: the frame leaves the stitcher into a queue, and the worker goes on.
            log, answered, checked, waited = started(17, "u3", 0.1, *archives, sinks="ENCODE_FILE,ENCODE_STITCHED_FILE")
            assert answered < 3, ("The desktop gives a command three seconds", "u3", answered, checked, waited)
            complete = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) ", "".join(log), re.M)
            assert complete and int(complete[1]) == frames(log), (complete and complete[1], frames(log))
            for archive in (program, panorama):
                streams = json.loads(subprocess.check_output(
                    ["ffprobe", "-v", "error", "-show_streams", "-of", "json", str(archive)], text=True, timeout=20))
                video = next(stream for stream in streams["streams"] if stream["codec_type"] == "video")
                assert int(video["nb_frames"]) == int(complete[1]), (archive.name, video["nb_frames"], complete[1])
            times["u3"] = dict(answer_s=answered, checked_ms=checked, waited_ms=waited)
            # The run's first frame held inside the stitcher and at the reader for a second and a half each,
            # with the epoch sent 0.3 s after `ready`: the stitcher is given the epoch once that frame has its
            # mask, and not while the frame is inside the stitcher or on its way.
            slow_ms = 1500
            _, answered, checked, waited = started(7, "u4", 0.3, slow_ms=slow_ms)
            assert waited >= slow_ms, ("The epoch did not wait for the run's first frame to read its mask", waited)
            times["u4"] = dict(answer_s=answered, checked_ms=checked, waited_ms=waited)

            def refused_waiting(name, degrees, words, slow_ms, mark, abort_after=None):
                """An epoch sent 0.3 s after `ready` into a run whose first frame is `slow_ms` in the stitcher
                and as long at the mask's reader. The epoch is refused with `words` while it waits, the stitcher
                is given nothing, and the desktop takes its authorization back. `mark` is an option of the
                launch's own, by which the run is found where it is to be aborted, `abort_after` seconds on."""
                before, rotation = game.picture(), game.rotation()
                desk, state = Desk(desk_tool, game.directory, env), {}

                def turn(_):
                    state["epoch"], authorized = desk.authorize(degrees, name)
                    assert authorized, state
                    time.sleep(0.3)
                    if abort_after:
                        state["abort"] = threading.Timer(
                            abort_after, lambda: os.kill(started_with(mark)[0], signal.SIGTERM))
                        state["abort"].start()
                    return "@set-properties " + EPOCH + state["epoch"]

                def taken_back(line):
                    assert words in line, line
                    assert desk.ask("rollback " + name) == "rolled-back %s restored=none" % name
                    return None

                steps = [
                    ("HSTREAM_AMD_PREPARATION state=ready", turn),
                    (line_starting("runtime command failed: hmstitcher0 stitched-output-epoch: "), taken_back),
                ] + ([] if abort_after else [(after_frames(10), "@quit")])
                try:
                    code, log, taken = dialogue(
                        launch(mark), dict(env, HM_TEST_FIELD_MASK_PRE_DECODE_DELAY_MS=str(slow_ms)), steps)
                finally:
                    if "abort" in state:
                        state["abort"].join()
                    desk.close()
                text = "".join(log)
                assert taken == len(steps), (name, "stopped at step", taken, text[-5000:])
                assert code == (143 if abort_after else 0) and SHARED_GRAPH in text, (name, code, text[-5000:])
                assert game.rotation() == rotation and game.picture() == before and not game.pending(), (
                    name, game.saved()["rink"])
                assert not masks_made(log) and not said(log, "HSTREAM_AMD_ROTATION "), (
                    name, "A refused epoch did something", said(log, MASK_MADE), said(log, "HSTREAM_AMD_ROTATION "))
                assert "runtime property " + EPOCH not in text, (name, "A refused epoch was acknowledged")
                return frames(log)

            # The wait has the run's deadline for an operation. With that at two seconds and the first load at
            # four, the epoch is refused by name when the deadline has run out, and the run plays on.
            times["u5"] = dict(frames=refused_waiting(
                "u5", 11, "the frames before it did not reach the rink mask's reader in time", 4000,
                "--options=runtime.amd.operation_timeout_ms=2000"))
            # A run that is aborted while the epoch waits: the epoch is refused, and neither set nor acknowledged
            # ahead of the run's end. The first load is three seconds here, and the signal comes 4.5 s after
            # `ready`, between the frame's leaving the stitcher and its mask.
            times["u6"] = dict(frames=refused_waiting(
                "u6", 13, "the Program graph has stopped", 3000,
                "--options=runtime.amd.operation_timeout_ms=30002", abort_after=4.2))
            return times

        def end_deadline():
            """A Stop behind a mask waits for the mask without a deadline, and for the rest of the run within one."""
            limit_ms = 3000
            short = "--options=runtime.amd.operation_timeout_ms=%d" % limit_ms
            ending = "HSTREAM_AMD_ROTATION status=ending"

            def stand_still():
                # The run's processes stopped for longer than the deadline: a wait that counts is late after it.
                family = started_with(short)
                for pid in family:
                    os.kill(pid, signal.SIGSTOP)
                time.sleep(limit_ms / 1000 + 1)
                for pid in family:
                    os.kill(pid, signal.SIGCONT)

            def stopped_behind(degrees, name, during_mask):
                desk, state = Desk(desk_tool, game.directory, env), {}

                def turn(_):
                    state["epoch"], _ = desk.authorize(degrees, name)
                    return "@set-properties " + EPOCH + state["epoch"]

                def committed(_):
                    desk.ask("commit " + name)
                    return None

                def stop(_):
                    # The worker has read the stitched frame back, and the model's seconds are ahead of it.
                    if during_mask:
                        state["still"] = threading.Timer(0.5, stand_still)
                        state["still"].start()
                    return "@quit"

                def mask_made(_):
                    if not during_mask:
                        stand_still()
                    return None

                steps = [
                    ("HSTREAM_AMD_FRAME sequence=10 ", turn),
                    (lambda line: line == "runtime property " + EPOCH + state["epoch"] + "\n", committed),
                    ("HSTREAM_TIMING scope=calibration step=mask-readback ", stop),
                    (ending, mask_made),
                ]
                try:
                    code, log, taken = dialogue(launch(short), env, steps)
                finally:
                    if "still" in state:
                        state["still"].join()
                    desk.close()
                text = "".join(log)
                assert SHARED_GRAPH in text and MASK_PUBLISHED.search(text), (name, text[-5000:])
                assert not announced_after_a_turn(log), (
                    name, "A turned run printed a calibration's record", announced_after_a_turn(log))
                assert game.rotation() == degrees and not game.pending(), game.saved()["rink"]
                return code, text, taken == len(steps)

            late = "Timed out draining streaming Program graph"
            # Stood still while the mask was being made: no deadline was counting, and the run ends as it should.
            code, text, told = stopped_behind(12, "p1", during_mask=True)
            assert late not in text, ("The wait for the mask had a deadline", text[-5000:])
            lost = re.search(r"^HSTREAM_AMD_ROTATION status=dropped pairs=(\d+)$", text, re.M)
            assert code == 0 and lost and int(lost[1]) > 0, (code, text[-5000:])
            assert told and MASK_PUBLISHED.search(text).start() < text.index(ending), (
                "The mask's end was not said", text[-5000:])
            # Stood still once the changed output's first frame has left the stitcher: the drain is late. The
            # stop can land after the drain where that takes no time at all, and is then tried again.
            for attempt, degrees in enumerate((14, 16, 18)):
                code, text, told = stopped_behind(degrees, "p%d" % (attempt + 2), during_mask=False)
                assert told, ("The mask's end was not said", text[-5000:])
                if code != 0:
                    assert late in text, text[-5000:]
                    return dict(dropped=int(lost[1]), attempts=attempt + 1)
            raise AssertionError("A drain that stood still for longer than its deadline was not reported")

        def archive_turned_twice():
            """With a stitched archive a queue stands between the stitcher and the mask's reader. A second
            rotation asked for as the first one's mask is published waits for the first one's frames."""
            program, panorama = root / "twice-program.mp4", root / "twice-stitched.mp4"
            desk, state = Desk(desk_tool, game.directory, env), {}

            def first(_):
                state["first"], _ = desk.authorize(20, "r1")
                return "@set-properties " + EPOCH + state["first"]

            def committed(_):
                desk.ask("commit r1")
                return None

            def second(_):
                # The desktop's authorization waits for the artifacts through the first mask, and lands here.
                state["second"], authorized = desk.authorize(22, "r2")
                assert authorized, state
                return "@set-properties " + EPOCH + state["second"]

            def both(_):
                desk.ask("commit r2")
                return None

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", first),
                (lambda line: line == "runtime property " + EPOCH + state["first"] + "\n", committed),
                (mask_published, second),
                (lambda line: line == "runtime property " + EPOCH + state["second"] + "\n", both),
                (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == 22, None),
                (after_frames(10), "@quit"),
            ]
            try:
                log = played(
                    dialogue(launch("--options=video_out.output_video_path=" + str(program),
                                    "--options=pipeline.sink5.output-file=" + str(panorama),
                                    # The scaling filter the streaming runner's own structural file names.
                                    "--options=pipeline.sink5.interpolation-method=default",
                                    sinks="ENCODE_FILE,ENCODE_STITCHED_FILE"), env, steps),
                    steps, "two rotations with a stitched archive")
            finally:
                desk.close()
            text = "".join(log)
            assert game.rotation() == 22 and not game.pending(), game.saved()["rink"]
            assert masks_made(log) == 2, said(log, MASK_MADE)
            complete = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) ", text, re.M)
            assert complete and int(complete[1]) == frames(log), (complete and complete[1], frames(log))
            for archive in (program, panorama):
                streams = json.loads(subprocess.check_output(
                    ["ffprobe", "-v", "error", "-show_streams", "-of", "json", str(archive)], text=True, timeout=20))
                video = next(stream for stream in streams["streams"] if stream["codec_type"] == "video")
                assert int(video["nb_frames"]) == int(complete[1]), (archive.name, video["nb_frames"], complete[1])
                subprocess.run(["ffmpeg", "-v", "error", "-xerror", "-i", str(archive), "-f", "null", "-"],
                               stdout=subprocess.DEVNULL, check=True, timeout=120)
            lost = re.search(r"^HSTREAM_AMD_ROTATION status=dropped pairs=(\d+)$", text, re.M)
            return dict(frames=int(complete[1]), dropped=int(lost[1]) if lost else 0)

        # The scoreboard overlay on, as the shipped settings have it: the launches above switch it off.
        overlay = "--options=pipeline.hmplaycropper.show-scoreboard=1"
        reselect = "@set-property playcropper0 scoreboard-reselect=1"

        def selector_open():
            """A rotation asked for while the scoreboard selector's page is open is refused by name. The page
            shows one stitched output and saves corners for that output alone, so the output is not turned
            under it. The page, the run and the game are as they were, and the run plays on."""
            write_corners()
            before, rotation = game.picture(), game.rotation()
            desk, state = Desk(desk_tool, game.directory, env), {}

            def opened(found):
                state["page"] = found
                code, body = selector(found, "/initial")
                assert code == 200 and json.loads(body)["points"] == yaml.safe_load(CORNERS), (code, body[:200])
                state["epoch"], authorized = desk.authorize(24, "w1")
                assert authorized, state
                return "@set-properties " + EPOCH + state["epoch"]

            def refused(line):
                assert "the stitched output is not turned while the scoreboard's corners are being chosen" in line, line
                assert desk.ask("rollback w1") == "rolled-back w1 restored=none"
                # The page is still there with the corners it started from, and takes its answer: the operator
                # keeps them.
                code, body = selector(state["page"], "/initial")
                assert code == 200 and json.loads(body)["points"] == yaml.safe_load(CORNERS), (code, body[:200])
                code, body = selector(state["page"], "/cancel", post=True)
                assert code == 200, (code, body[:200])
                return None

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", reselect),
                (SCOREBOARD_SELECTOR.search, opened),
                (line_starting("runtime command failed: hmstitcher0 stitched-output-epoch: "), refused),
                (after_frames(10), "@quit"),
            ]
            try:
                log = played(dialogue(launch(overlay), env, steps), steps, "a rotation under an open selector")
            finally:
                desk.close()
            text = "".join(log)
            assert game.rotation() == rotation and game.picture() == before and not game.pending(), game.saved()["rink"]
            assert game.corners() == yaml.safe_load(CORNERS), ("The corners changed", game.corners())
            assert not masks_made(log) and not said(log, "HSTREAM_AMD_ROTATION "), said(log, "HSTREAM_AMD_ROTATION ")
            assert "runtime property " + EPOCH not in text, "A refused epoch was acknowledged"
            assert "Scoreboard selection cancelled; keeping previous selection" in text, text[-3000:]
            return dict(frames=frames(log))

        epoch_refusal = "runtime command failed: hmstitcher0 stitched-output-epoch: "
        chosen = "the stitched output is not turned while the scoreboard's corners are being chosen"

        def epoch_answered(line):
            """A step's first part: the run's answer to an epoch, a refusal or its acknowledgement."""
            return line if line.startswith((epoch_refusal, "runtime property " + EPOCH)) else None

        def selection_and_epoch():
            """A rotation asked for beside a request for the scoreboard selector whose page is not open yet.
            In one command with the request the epoch is refused by name, and the command applies nothing: no
            page opens for it. As the command behind the request, written with it, the epoch is read while
            that request is pending: the request is acknowledged, the epoch is refused in the same words, and
            the page opens behind both, on the output the run is on. Once that page is answered the output is
            turned as at any other time."""
            write_corners()
            before = game.picture()
            to = 26
            desk, state = Desk(desk_tool, game.directory, env), {}
            asked = "runtime property playcropper0 scoreboard-reselect=1"

            def together(_):
                state["one"], authorized = desk.authorize(to, "z1")
                assert authorized, state
                return "@set-properties playcropper0 scoreboard-reselect=1;" + EPOCH + state["one"]

            def refused_together(line):
                assert line.startswith(epoch_refusal) and chosen in line, (
                    "An epoch in one command with a request for the selector was not refused by name", line)
                assert desk.ask("rollback z1") == "rolled-back z1 restored=none"
                state["two"], authorized = desk.authorize(to, "z2")
                assert authorized, state
                # Two commands in one write: the run reads the epoch straight behind the request.
                return reselect + "\n@set-properties " + EPOCH + state["two"]

            def behind_request(line):
                if line.startswith(asked):
                    state["acknowledged"] = True
                if SCOREBOARD_SELECTOR.search(line):
                    state["early"] = line
                return epoch_answered(line)

            def refused_behind(line):
                assert "early" not in state, ("The page opened before the epoch behind its request was read", state)
                assert state.get("acknowledged"), "The request ahead of the epoch was not acknowledged"
                assert line.startswith(epoch_refusal) and chosen in line, (
                    "An epoch behind a request whose page is not open yet was not refused by name", line)
                assert desk.ask("rollback z2") == "rolled-back z2 restored=none"
                return None

            def opened(found):
                code, body = selector(found, "/initial")
                assert code == 200 and json.loads(body)["points"] == yaml.safe_load(CORNERS), (code, body[:200])
                code, body = selector(found, "/cancel", post=True)
                assert code == 200, (code, body[:200])
                return None

            def turn(_):
                state["three"], authorized = desk.authorize(to, "z3")
                assert authorized, state
                return "@set-properties " + EPOCH + state["three"]

            def committed(line):
                assert line == "runtime property " + EPOCH + state["three"] + "\n", (
                    "An epoch behind an answered page was refused", line)
                desk.ask("commit z3")
                return None

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", together),
                (lambda line: line if line.startswith(("runtime command failed: ", "runtime property ")) else None,
                 refused_together),
                (behind_request, refused_behind),
                (SCOREBOARD_SELECTOR.search, opened),
                (lambda line: "Scoreboard selection cancelled" in line, None),
                (after_frames(3), turn),
                (epoch_answered, committed),
                (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
                (after_frames(10), "@quit"),
            ]
            try:
                log = played(dialogue(launch(overlay), env, steps, limit=240, quiet=60), steps,
                             "a rotation beside a request for the selector")
            finally:
                desk.close()
            text = "".join(log)
            assert len(said(log, epoch_refusal)) == 2 and text.count(chosen) == 2, said(log, "runtime command failed: ")
            # The command that held both applied neither: one request was taken and one page opened.
            assert len(said(log, asked)) == 1, said(log, "runtime property playcropper0 ")
            assert sum(bool(SCOREBOARD_SELECTOR.search(line)) for line in log) == 1, "A second page opened"
            assert game.rotation() == to and game.picture() != before and not game.pending(), game.saved()["rink"]
            assert masks_made(log) == 1 and game.corners() is None, (said(log, MASK_MADE), game.corners())
            checked, waited = admission(log, to, "z3")
            assert checked + waited < 2000, ("The epoch behind an answered page took", checked, waited)
            return dict(frames=frames(log), checked_ms=checked, waited_ms=waited)

        def unselected_at_start():
            """A rotation asked for as a run starts on a game whose scoreboard has no corners, with the overlay
            on. The cropper asks for the corners at its first picture, and until that picture has left it the
            output is not turned: the epoch at `ready` is refused by name while no page is open yet. The page
            then opens with no pair completed before it, an epoch behind it is refused in the same words, and
            once the page is answered the output is turned."""
            game.config.write_text(
                set_saved_scalar(game.config.read_text(), ["rink", "scoreboard", "perspective_polygon"], "~"))
            assert game.corners() is None, game.corners()
            before = game.picture()
            to = 28
            asking = {name: value for name, value in env.items()
                      if name not in ("HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH")}
            desk, state = Desk(desk_tool, game.directory, env), {}

            def at_ready(_):
                state["first"], authorized = desk.authorize(to, "v1")
                assert authorized, state
                state["sent"] = time.monotonic()
                return "@set-properties " + EPOCH + state["first"]

            def answer_then_page(line):
                found = SCOREBOARD_SELECTOR.search(line)
                if found:
                    assert "answer" in state, "The first picture's page opened before the epoch at `ready` was read"
                    return found
                if "answer" not in state and epoch_answered(line):
                    state["answer"], state["answered"] = line, time.monotonic() - state["sent"]
                    assert line.startswith(epoch_refusal) and chosen in line, (
                        "An epoch ahead of the first picture of a game without corners was not refused by name", line)
                    assert desk.ask("rollback v1") == "rolled-back v1 restored=none"
                return None

            def page_open(found):
                state["page"] = found
                code, body = selector(found, "/initial")
                assert code == 200, (code, body[:200])
                state["second"], authorized = desk.authorize(to, "v2")
                assert authorized, state
                return "@set-properties " + EPOCH + state["second"]

            def refused_open(line):
                assert line.startswith(epoch_refusal) and chosen in line, (
                    "An epoch behind the first picture's open page was not refused by name", line)
                assert desk.ask("rollback v2") == "rolled-back v2 restored=none"
                code, body = selector(state["page"], "/cancel", post=True)
                assert code == 200, (code, body[:200])
                return None

            def turn(_):
                state["third"], authorized = desk.authorize(to, "v3")
                assert authorized, state
                return "@set-properties " + EPOCH + state["third"]

            def committed(line):
                assert line == "runtime property " + EPOCH + state["third"] + "\n", (
                    "An epoch behind an answered first picture's page was refused", line)
                desk.ask("commit v3")
                return None

            steps = [
                ("HSTREAM_AMD_PREPARATION state=ready", at_ready),
                (answer_then_page, page_open),
                (epoch_answered, refused_open),
                (lambda line: "Scoreboard selection cancelled" in line, None),
                (after_frames(3), turn),
                (epoch_answered, committed),
                (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
                (after_frames(10), "@quit"),
            ]
            try:
                log = played(dialogue(launch(overlay), asking, steps, limit=300, quiet=120), steps,
                             "a rotation at the start of a game without corners")
            finally:
                desk.close()
            text = "".join(log)
            assert len(said(log, epoch_refusal)) == 2 and text.count(chosen) == 2, said(log, "runtime command failed: ")
            pages = [index for index, line in enumerate(log) if SCOREBOARD_SELECTOR.search(line)]
            assert len(pages) == 1 and not frames(log[:pages[0]]), ("The first picture's page", pages)
            assert game.rotation() == to and game.picture() != before and not game.pending(), game.saved()["rink"]
            assert masks_made(log) == 1 and game.corners() is None, (said(log, MASK_MADE), game.corners())
            checked, waited = admission(log, to, "v3")
            assert checked + waited < 2000, ("The epoch behind an answered page took", checked, waited)
            return dict(frames=frames(log), refused_s=round(state["answered"], 3), checked_ms=checked,
                        waited_ms=waited)

        def selected_after_turn():
            """The scoreboard's corners are chosen again on a turned output, in the run that turned it. The
            rotation retires the corners of the output the run leaves. While the output is being turned a
            request for a selection is refused by name. Asked again once the turned output plays, the page
            shows the turned output's snapshot, the corners saved there are reported for the turned output, and
            the board is drawn from the picture the cropper held: the archive's frames show it from there on, as
            an archive of the same pairs launched at the turned rotation with those corners shows it."""
            write_corners()
            to = 21
            snapshot = game.state / "s.png"
            before = hashlib.sha256(snapshot.read_bytes()).hexdigest()
            archive, reference = root / "selected-after-turn.mp4", root / "selected-after-turn-reference.mp4"
            recorded = "--options=video_out.output_video_path="
            desk, state = Desk(desk_tool, game.directory, env), {}
            loaded = "Loaded scoreboard perspective polygon from config reload"

            def turn(_):
                state["epoch"], authorized = desk.authorize("%g" % to, "x1")
                assert authorized, state
                return "@set-properties " + EPOCH + state["epoch"]

            def committed(_):
                desk.ask("commit x1")
                # The stitcher's worker is making the turned output's mask.
                return reselect

            def not_yet(line):
                assert "playcropper0 scoreboard-reselect: the stitched output is being turned" in line, line
                return None

            def opened(found):
                assert game.corners() is None, ("The rotation kept the old output's corners", game.corners())
                code, body = selector(found, "/initial")
                assert code == 200, (code, body[:200])
                state["draft"] = json.loads(body)
                code, picture = selector(found, "/image")
                assert code == 200 and picture == snapshot.read_bytes(), "The page does not show the game's snapshot"
                state["picture"] = hashlib.sha256(picture).hexdigest()
                state["output"] = game.saved()["rink"]["stitched_output_generation"]
                # The piece of the turned picture with the most contrast, twice as wide as high: a board drawn
                # from it is unlike the corner of Program's picture it covers.
                state["points"] = busiest_rectangle(snapshot)
                code, body = selector(found, "/save", points=state["points"])
                assert code == 200, (code, body[:200])
                return None

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", turn),
                (lambda line: line == "runtime property " + EPOCH + state["epoch"] + "\n", committed),
                (line_starting("runtime command failed: "), not_yet),
                (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
                (after_frames(10), reselect),
                (SCOREBOARD_SELECTOR.search, opened),
                (lambda line: loaded in line, None),
            ]
            try:
                # Four seconds of the recording, played to their end: the archive holds every pair of them.
                log = played(dialogue(launch(overlay, recorded + str(archive), sinks="ENCODE_FILE", seconds=4), env,
                                      steps, limit=400), steps, "a selection after a rotation")
            finally:
                desk.close()
            assert game.rotation() == to and not game.pending(), game.saved()["rink"]
            # The mask's pass saved the turned output's snapshot, and that is what the page showed.
            assert state["picture"] != before, "The page showed the snapshot of the output the run had left"
            assert "\npost-stitch-rotate-degrees:%g\n" % to in state["output"], state["output"]
            assert game.corners() == state["points"], ("The corners saved are not the ones chosen", game.corners())
            # The record names the run's output with every line of it. Another thread's line can stand
            # between two of them.
            record = "HSTREAM_SCOREBOARD_SELECTION status=committed generation="
            first = [index for index, line in enumerate(log) if line.startswith(record)]
            assert len(first) == 1, ("Not one committed record", len(first))
            wanted, at = (record + state["output"]).split("\n"), 0
            for line in log[first[0]:first[0] + len(wanted) + 10]:
                if at < len(wanted) and line.rstrip("\n") == wanted[at]:
                    at += 1
            assert at == len(wanted), ("The corners were not reported for the turned output", wanted[at:])
            assert len(said(log, "runtime property playcropper0 scoreboard-reselect=1")) == 1, "Not one request taken"
            assert not said(log, "HSTREAM_AMD_ROTATION status=dropped"), said(log, "HSTREAM_AMD_ROTATION ")
            # The same pairs launched at the turned rotation, which is the game's now, with the corners the
            # selection saved: every frame shows the board, and the selector is not asked.
            shown = subprocess.run(
                launch(overlay, recorded + str(reference), sinks="ENCODE_FILE", seconds=4), env=env,
                stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=600)
            assert shown.returncode == 0 and SHARED_GRAPH in shown.stdout and "/?token=" not in shown.stdout, (
                shown.returncode, shown.stdout[-4000:])
            # Where the board is drawn: the upper left of Program's picture, a tenth of its width and, for
            # corners twice as wide as high, half of that in height. A frame differs from the reference's frame
            # of the same number by the mean absolute level of that place, less its rim. Two encodings of one
            # board are within a few levels; the place without the board, or with the old output's, is far.
            video = video_stream(reference)
            board = int(video["width"]) // 10
            place = [(board - 16, board // 2 - 16, 8, 8)]
            ours, theirs = board_pictures(archive, place), board_pictures(reference, place)
            assert len(ours) == len(theirs) == frames(log), (len(ours), len(theirs), frames(log))
            apart = [sum(abs(a - b) for a, b in zip(mine[0], other[0])) / len(mine[0])
                     for mine, other in zip(ours, theirs)]
            near, far = 3.0, 8.0
            drawn = next((index for index, value in enumerate(apart) if value < near), len(apart))
            page_at = next(index for index, line in enumerate(log) if SCOREBOARD_SELECTOR.search(line))
            loaded_at = next(index for index, line in enumerate(log) if loaded in line)
            held = (frames(log[:page_at]), frames(log[:loaded_at]))
            result = dict(frames=frames(log), drawn_from=drawn, held=held, corners=state["points"],
                          proposed=state["draft"].get("points"),
                          nearest=round(max(apart[drawn:], default=0), 2),
                          other=round(min(apart[:drawn], default=0), 2),
                          around=[round(value, 1) for value in apart[max(0, held[0] - 3):held[1] + 16]])
            print(json.dumps(dict(selected_after_turn=result)), flush=True)
            # The cropper held one picture for the page: the pairs completed before the page are ahead of it,
            # and the board is on it or on the next.
            assert held[0] <= drawn <= held[1] + 1 and drawn < len(apart), result
            assert max(apart[drawn:]) < near and min(apart[:drawn]) > far, result
            del result["around"]
            return result

        def save_corners():
            """The launch's corners in the game, whatever wrote the key before. The selector saves its corners
            as a block of lines, which `write_corners` cannot replace."""
            if re.search(r"^\s*perspective_polygon:", game.config.read_text(), re.M):
                write_scoreboard_corners(game.config, yaml.safe_load(CORNERS))
            else:
                write_corners()

        # The run's word when it gives the stitcher its epoch once more, with corners chosen on its output.
        own = "hmstitcher: scoreboard corners given as its output epoch's own: "

        def reading_option():
            """The launch option of a run that reads the scoreboard: the lifecycle list's layout of one digit
            cell, and a thousand readings a second, which publish at every pair."""
            layout = root / "reading-layout.json"
            layout.write_text(json.dumps({"schema": "hstream-scoreboard-layout-v1", "name": "fixture",
                                          "size": [639, 320],
                                          "fields": {"home_score": {"number": {"digits": [[32, 32, 32, 48]]}}}}))
            return "--options=rink.scoreboard.readings.layout=%s,rink.scoreboard.readings.per_second=1000,rink.scoreboard.readings.log=true" % layout

        # The largest exposure, a gain of 2 ** 0.65: the stitcher then tones every frame, and says on each one
        # inside which corners it did not. The cropper keeps a frame from its reader unless those are the
        # reader's corners, so in a run launched with this a reading at a pair says what the stitcher did to
        # that pair's frame: it left the reader's corners untoned. The baseline's tone changes no pixel, and
        # a run launched with it reads every frame whatever the stitcher was given.
        toned = "--options=video_out.tone.exposure=1.3"
        published = "HSTREAM_SCOREBOARD_READING "
        # The cropper's words when it first keeps a frame from its reader, and when the reader reads again.
        waits = "Scoreboard readings wait for a frame the stitcher left untoned at their corners\n"
        resumed = re.compile(r"Scoreboard readings resume after (\d+) frames? the stitcher toned at their corners\n")

        def reader_waits(log, begin=0, end=None):
            """The lines of `log` from `begin` to `end` at which the cropper's reader began to wait, and the
            lines at which it read again, each with the number of frames it had passed over."""
            end = len(log) if end is None else end
            return ([index for index in range(begin, end) if log[index] == waits],
                    [(index, int(resumed.fullmatch(log[index])[1])) for index in range(begin, end)
                     if resumed.fullmatch(log[index])])

        def read_through_turn():
            """A run that reads the scoreboard through a layout is turned, with the overlay hidden and the
            stitcher's tone on. The reader reads the launch's corners at every pair until the turn, which says
            that the stitcher left them untoned at the launch's rotation. The turned output's epoch retires
            them: the cropper drops them at that output's first frame, and no reading is published from the
            turned output until corners are chosen on it. The picture the selector held was stitched before
            they were chosen and is toned whole: the cropper keeps it and the pairs stitched before the
            hand-over from its reader, and says for how many frames. The stitcher is given the chosen corners
            once, and its epoch with them, and the readings from then on are of frames it left untoned there.
            The turned output's own angle is then sent again, as the desktop sends it: an epoch without
            corners, under which the corners the stitcher was given are the only thing that leaves the board
            untoned. The reader reads on at every pair. The layout is the lifecycle list's one digit cell:
            what it reads here is nobody's board, and only whether a reading is published is held."""
            save_corners()
            to = 13 if game.rotation() != 13 else 15
            reading = reading_option()
            chosen = [[120, 110], [320, 110], [320, 190], [120, 190]]
            desk, state = Desk(desk_tool, game.directory, env), {}
            dropped = "Scoreboard overlay disabled by configured sentinel"
            loaded = "Loaded scoreboard perspective polygon from config reload"
            given = "hmstitcher: scoreboard corners to leave untoned: "

            def turn(_):
                state["epoch"], authorized = desk.authorize("%g" % to, "q1")
                assert authorized, state
                return "@set-properties " + EPOCH + state["epoch"]

            def committed(_):
                desk.ask("commit q1")
                return None

            def opened(found):
                assert game.corners() is None, ("The rotation kept the old output's corners", game.corners())
                code, body = selector(found, "/save", points=chosen)
                assert code == 200, (code, body[:200])
                return None

            def same(_):
                # The desktop's own call for the angle the completed output has. Its authorization comes back
                # empty, and the desktop then sends the epoch without one, and without corners.
                state["same"], authorized = desk.authorize("%g" % to, "q2")
                assert not authorized, state
                return "@set-properties " + EPOCH + state["same"]

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", turn),
                (lambda line: line == "runtime property " + EPOCH + state["epoch"] + "\n", committed),
                (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
                (after_frames(10), reselect),
                (SCOREBOARD_SELECTOR.search, opened),
                (lambda line: loaded in line, None),
                (after_frames(20), same),
                (lambda line: line == "runtime property " + EPOCH + state["same"] + "\n", None),
                (after_frames(30), "@quit"),
            ]
            try:
                log = played(dialogue(launch(reading, toned, seconds=20), env, steps, limit=400), steps,
                             "a rotation of a run that reads the scoreboard")
            finally:
                desk.close()
            assert game.rotation() == to and not game.pending() and game.corners() == chosen, game.saved()["rink"]

            def first(text, begin=0):
                return next((index for index in range(begin, len(log)) if log[index].startswith(text)), None)

            admitted = first("HSTREAM_AMD_ROTATION status=admitted ")
            # The stitcher puts out no frame of the turned output before it has made that output's mask, and
            # says so when it has: every pair of the output the run leaves is completed ahead of that line, and
            # every pair of the turned output behind it. The cropper's own line for the corners it drops comes
            # with the first of those, before anything can be read from it.
            masked = first(MASK_MADE, admitted or 0)
            dropped_at = first(dropped, masked or 0)
            loaded_at = first(loaded, dropped_at or 0)
            again = first("HSTREAM_AMD_ROTATION status=admitted degrees=%g authorization=none " % to, loaded_at or 0)
            assert None not in (admitted, masked, dropped_at, loaded_at, again), (
                admitted, masked, dropped_at, loaded_at, again)

            def between(text, begin, end):
                return sum(line.startswith(text) for line in log[begin:end])

            waiting, reading_again = reader_waits(log)
            pairs_before, before = between("HSTREAM_AMD_FRAME ", 0, masked), between(published, 0, masked)
            turned_pairs = between("HSTREAM_AMD_FRAME ", masked, loaded_at)
            quiet = between(published, masked, loaded_at)
            result = dict(frames=frames(log), pairs_before=pairs_before, read_before=before,
                          turned_pairs=turned_pairs, read_turned=quiet,
                          waited=[frames_over for _, frames_over in reading_again],
                          read_selected=between(published, loaded_at, again),
                          pairs_again=between("HSTREAM_AMD_FRAME ", again, len(log)),
                          read_again=between(published, again, len(log)))
            print(json.dumps(dict(read_through_turn=result)), flush=True)
            assert before == pairs_before >= 10, (
                "The launch's corners were not read at every pair of the output the run left", result)
            assert turned_pairs >= 10 and quiet == 0, (
                "A reading was published from the turned output before corners were chosen on it", result)
            # The reader waits once, from the picture the selector held to the first frame the stitcher left
            # untoned at the chosen corners, and publishes nothing meanwhile.
            selected = [index for index in waiting if loaded_at < index < again]
            read_from = [index for index, _ in reading_again if loaded_at < index < again]
            assert len(selected) == 1 and len(read_from) == 1 and selected[0] < read_from[0], (
                "The reader did not wait once, from the selection to the first frame left untoned at its corners",
                waiting, reading_again, result)
            assert between(published, loaded_at, read_from[0]) == 0, (
                "A reading was published from a frame stitched before the stitcher had the chosen corners", result)
            assert result["read_selected"] >= 10, ("The corners chosen on the turned output were not read", result)
            # Under the turned output's own angle the epoch names no corners. A stitcher that was not given
            # the chosen ones tones the board there, and the reader waits again.
            assert waiting == selected and result["pairs_again"] >= 30 and result["read_again"] >= 15, (
                "The corners chosen on the turned output were not read under that output's own angle: the "
                "stitcher tones the board there", waiting, result)
            # The stitcher is given the launch's corners in its settings, without a line. The one line is the
            # selection's, with the corners as the cropper wrote them, after the selection's record. The turned
            # output's epoch carries corners of its own, none, so the stitcher is given that epoch again with
            # the chosen ones, once, behind that line.
            handed = [index for index, line in enumerate(log) if line.startswith(given)]
            corners = ",".join("%f" % value for point in chosen for value in point) + "\n"
            assert len(handed) == 1 and log[handed[0]] == given + corners and handed[0] > loaded_at, (
                "The stitcher was not given the corners chosen on the turned output, once", [log[i] for i in handed])
            owned = [index for index, line in enumerate(log) if line.startswith(own)]
            assert len(owned) == 1 and log[owned[0]] == own + corners and owned[0] > handed[0], (
                "The stitcher was not given its epoch with the corners chosen on the turned output, once",
                [log[i] for i in owned])
            return result

        def board(directory):
            """The grey levels of the board a paused run's reader samples: the picture the run keeps at a pause
            of the stitched picture inside the cropper's corners (`scoreboard/PausedLayoutFrame`)."""
            described = json.loads((directory / "frame.json").read_text())
            assert "error" not in described and described.get("source") == "stitched", described
            levels = subprocess.run(
                ["ffmpeg", "-nostdin", "-v", "error", "-i", str(directory / "frame.png"), "-vf", "format=gray",
                 "-frames:v", "1", "-f", "rawvideo", "-"], stdout=subprocess.PIPE, check=True, timeout=60).stdout
            assert len(levels) == int(described["width"]) * int(described["height"]), (len(levels), described)
            return levels

        def untoned_after_turn():
            """The board a reader samples on a turned output is as the cameras gave it. The stitcher tones the
            panorama and leaves the scoreboard's corners untoned where a reader reads them. A rotation's epoch
            carries corners of its own, none, and the stitcher puts those before corners it is given: corners
            chosen on the turned output are given to it as that epoch's own. The launch's tone here is the
            largest exposure, a gain of 2 ** 0.65. A pause keeps the board the reader samples, the stitched
            picture inside the cropper's corners. One is kept once the pairs stitched before the selection
            have passed. The turned output's own angle is then sent again, an epoch without corners, under
            which the corners the stitcher was given are the only thing that leaves the board untoned, and a
            second board is kept. A third is kept after the exposure has been taken off the running stitcher:
            the three boards have the same levels, where a toned board would have them raised by the gain."""
            save_corners()
            to = 23 if game.rotation() != 23 else 25
            output = game.saved()["rink"]["stitched_output_generation"]
            width, height = (int(value) for value in re.search(r"\noutput-size:(\d+)x(\d+)\n", output).groups())
            # The middle of the stitched picture: the rink, at whatever angle the output is turned to.
            left, top = (width - 300) // 2, (height - 150) // 2
            chosen = [[left, top], [left + 300, top], [left + 300, top + 150], [left, top + 150]]
            kept = root / "untoned-after-turn"
            # The run publishes its paused board only into a directory that is its user's alone.
            kept.mkdir(mode=0o700, exist_ok=True)
            reading = dict(env, HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR=str(kept))
            gain = 2 ** 0.65
            desk, state = Desk(desk_tool, game.directory, env), {}
            loaded = "Loaded scoreboard perspective polygon from config reload"
            applied = "Loaded scoreboard perspective polygon\n"
            given = "hmstitcher: scoreboard corners to leave untoned: "
            plain = "runtime property hmstitcher0 exposure=0\n"

            def turn(_):
                state["epoch"], authorized = desk.authorize("%g" % to, "u1")
                assert authorized, state
                return "@set-properties " + EPOCH + state["epoch"]

            def committed(_):
                desk.ask("commit u1")
                return None

            def opened(found):
                assert game.corners() is None, ("The rotation kept the old output's corners", game.corners())
                code, body = selector(found, "/save", points=chosen)
                assert code == 200, (code, body[:200])
                return None

            def keep(name, generation):
                def resume(_):
                    state[name] = board(kept)
                    return "@process-resume %d" % generation
                return resume

            def same(_):
                # The desktop's own call for the angle the completed output has: the epoch it then sends has
                # no authorization and no corners.
                state["same"], authorized = desk.authorize("%g" % to, "u2")
                assert not authorized, state
                return "@set-properties " + EPOCH + state["same"]

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", turn),
                (lambda line: line == "runtime property " + EPOCH + state["epoch"] + "\n", committed),
                (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
                (after_frames(10), reselect),
                (SCOREBOARD_SELECTOR.search, opened),
                (lambda line: loaded in line, None),
                # The pairs stitched before the stitcher was given the chosen corners keep their tone. Sixty
                # pairs later the newest board is of a pair stitched after that.
                (after_frames(60), "@process-pause 1"),
                ("HSTREAM_PROCESS_PAUSE status=prepared generation=1", keep("exposed", 1)),
                ("HSTREAM_PROCESS_PAUSE status=resumed generation=1", same),
                (lambda line: line == "runtime property " + EPOCH + state["same"] + "\n", None),
                # Sixty pairs later the newest board is of a pair stitched under the epoch without corners.
                (after_frames(60), "@process-pause 2"),
                ("HSTREAM_PROCESS_PAUSE status=prepared generation=2", keep("given", 2)),
                ("HSTREAM_PROCESS_PAUSE status=resumed generation=2", "@set-properties hmstitcher0 exposure=0"),
                (plain, None),
                (after_frames(60), "@process-pause 3"),
                ("HSTREAM_PROCESS_PAUSE status=prepared generation=3", keep("plain", 3)),
                ("HSTREAM_PROCESS_PAUSE status=resumed generation=3", None),
                (after_frames(5), "@quit"),
            ]
            try:
                log = played(dialogue(launch(reading_option(), toned, seconds=30), reading, steps, limit=400), steps,
                             "a rotation of a run that reads a toned panorama")
            finally:
                desk.close()
            assert game.rotation() == to and not game.pending() and game.corners() == chosen, game.saved()["rink"]

            def level(levels):
                return sum(levels) / len(levels)

            exposed, own_angle, untouched = level(state["exposed"]), level(state["given"]), level(state["plain"])
            # What the same board would measure with the gain: each level raised by it, up to white.
            raised = level([min(255.0, value * gain) for value in state["plain"]])
            loaded_at = next(index for index, line in enumerate(log) if loaded in line)
            handed = [index for index, line in enumerate(log) if line.startswith(given)]
            owned = [index for index, line in enumerate(log) if line.startswith(own)]
            taken = [index for index in range(loaded_at, len(log)) if log[index] == applied]
            waiting, reading_again = reader_waits(log)
            result = dict(frames=frames(log), exposed=round(exposed, 2), given=round(own_angle, 2),
                          plain=round(untouched, 2), with_gain=round(raised, 2),
                          toned_pairs=frames(log[loaded_at:taken[0]]) if taken else None,
                          waited=[frames_over for _, frames_over in reading_again])
            print(json.dumps(dict(untoned_after_turn=result)), flush=True)
            assert raised - untouched > 12, ("The exposure does not show in the levels of this board", result)
            assert abs(exposed - untouched) < (raised - untouched) / 4, (
                "The board the reader samples after a selection on a turned output is toned", result)
            assert abs(own_angle - untouched) < (raised - untouched) / 4, (
                "The board the reader samples under the turned output's own angle is toned: the stitcher does "
                "not have the corners chosen on that output", result)
            # The reader waited once, for the pairs stitched before the hand-over, and not again.
            assert len(waiting) == 1 and len(reading_again) == 1 and waiting[0] < reading_again[0][0], (
                "The reader did not wait once, from the selection to the first frame left untoned at its corners",
                waiting, reading_again, result)
            # The stitcher was given the corners and then its epoch with them, and the cropper took the
            # corners once more from the first frame that names them.
            corners = ",".join("%f" % value for point in chosen for value in point) + "\n"
            assert len(handed) == 1 and len(owned) == 1 and loaded_at < handed[0] < owned[0], (
                "The stitcher was not given the chosen corners and then its epoch with them", handed, owned)
            assert log[handed[0]] == given + corners and log[owned[0]] == own + corners, (log[handed[0]], log[owned[0]])
            assert len(taken) == 1 and taken[0] > owned[0], (
                "The cropper did not take the chosen corners once more from the epoch's first frame", taken)
            return result

        def selected_then_turned():
            """Corners chosen during a run are the stitcher's from the run's next turn, and corners saved just
            ahead of a rotation are the stitcher's before the epoch is. The stitcher's tone is on, and a run
            that reads the scoreboard is asked for a selection on the launch's output, whose epoch names no
            corners: the corners the stitcher is given are the only thing that leaves the board untoned there.
            The cropper keeps the picture the selector held from its reader, and the reader then reads at
            every pair, which says that the stitcher left the chosen corners untoned. The run is asked for a
            second selection. With the page open the desk authorizes a rotation, the page is answered, and
            the epoch is sent again for every refusal until the run takes it, which is at its first turn
            after the selection has ended. The stitcher takes corners as belonging to the rotation it has
            when it is given them, so the run hands it the saved corners ahead of that epoch: the stitcher's
            line stands before the admission's record. Handed over at the run's turn after the epoch, they
            would be taken for the turned output's, and the run drops them there."""
            save_corners()
            to = 17 if game.rotation() != 17 else 19
            earlier = [[110, 105], [310, 105], [310, 185], [110, 185]]
            chosen = [[140, 120], [340, 120], [340, 200], [140, 200]]
            desk, state, run = Desk(desk_tool, game.directory, env), {"refused": 0}, []
            loaded = "Loaded scoreboard perspective polygon from config reload"
            given = "hmstitcher: scoreboard corners to leave untoned: "
            refused = ("runtime command failed: hmstitcher0 stitched-output-epoch: the stitched output is not turned "
                       "while the scoreboard's corners are being chosen")

            def chose_earlier(found):
                code, body = selector(found, "/save", points=earlier)
                assert code == 200, (code, body[:200])
                return None

            def opened(found):
                state["epoch"], authorized = desk.authorize("%g" % to, "n1")
                assert authorized, state
                code, body = selector(found, "/save", points=chosen)
                assert code == 200, (code, body[:200])
                return "@set-properties " + EPOCH + state["epoch"]

            def taken(line):
                if line.startswith(refused):
                    state["refused"] += 1
                    run[0].stdin.write("@set-properties " + EPOCH + state["epoch"] + "\n")
                    run[0].stdin.flush()
                    return False
                return line == "runtime property " + EPOCH + state["epoch"] + "\n"

            def committed(_):
                desk.ask("commit n1")
                return None

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", reselect),
                (SCOREBOARD_SELECTOR.search, chose_earlier),
                (lambda line: loaded in line, None),
                (after_frames(30), reselect),
                (SCOREBOARD_SELECTOR.search, opened),
                (taken, committed),
                (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
                (after_frames(5), "@quit"),
            ]
            try:
                log = played(dialogue(launch(reading_option(), toned, seconds=20), env, steps, limit=400,
                                      started=run.append), steps, "a selection saved just ahead of a rotation")
            finally:
                desk.close()
            assert game.rotation() == to and not game.pending() and game.corners() is None, game.saved()["rink"]
            admitted = [index for index, line in enumerate(log)
                        if line.startswith("HSTREAM_AMD_ROTATION status=admitted ")]
            handed = [index for index, line in enumerate(log) if line.startswith(given)]
            pages = [index for index, line in enumerate(log) if SCOREBOARD_SELECTOR.search(line)]
            reloads = [index for index, line in enumerate(log) if loaded in line]
            assert len(pages) == 2 and len(reloads) == 2 and reloads[0] < pages[1], (pages, reloads)
            # From the first selection's save to the second page: the launch's output, at the corners chosen first.
            waiting, reading_again = reader_waits(log, reloads[0], pages[1])
            read_earlier = sum(line.startswith(published) for line in log[reloads[0]:pages[1]])
            result = dict(frames=frames(log), refused=state["refused"],
                          waited=[frames_over for _, frames_over in reading_again], read_selected=read_earlier,
                          lines_between=admitted[0] - handed[-1] if admitted and handed else None)
            print(json.dumps(dict(selected_then_turned=result)), flush=True)

            def words(points):
                return given + ",".join("%f" % value for point in points for value in point) + "\n"

            # The launch's output names no corners of its own. A stitcher that was not given the chosen ones
            # leaves the launch's untoned and tones these: the reader waits until the second selection.
            assert len(waiting) == 1, (
                "The reader did not wait once for a frame left untoned at the corners chosen on the launch's output",
                waiting, reading_again, result)
            assert len(reading_again) == 1 and waiting[0] < reading_again[0][0] and read_earlier >= 15, (
                "The corners chosen on the launch's output were not read: the stitcher did not leave them untoned",
                waiting, reading_again, result)
            assert sum(line.startswith(published) for line in log[reloads[0]:reading_again[0][0]]) == 0, (
                "A reading was published from a frame stitched before the stitcher had the chosen corners", result)
            assert len(admitted) == 1, said(log, "HSTREAM_AMD_ROTATION ")
            assert len(handed) == 2 and log[handed[0]] == words(earlier) and reloads[0] < handed[0] < pages[1], (
                "The stitcher was not given the corners chosen on the launch's output", [log[i] for i in handed])
            assert log[handed[1]] == words(chosen) and handed[1] < admitted[0], (
                "The stitcher was not given the saved corners ahead of the epoch", [log[i] for i in handed], result)
            # The launch's output has an epoch without corners of its own: the stitcher keeps it.
            assert not said(log, own), ("The launch's epoch was given again with the saved corners", said(log, own))
            return result

        def captured_in_mask():
            """A capture of the preview asked for while a rotation's mask is being made is answered with the
            picture the window shows, while the mask is still being made: the run is as quiet as it gets
            once every frame the stitcher has put out has been taken."""
            preview = dict(env, HSTREAM_AMD_PREVIEW_OFFSCREEN="1")
            to, picture = 19, root / "captured-in-mask.png"
            desk, state = Desk(desk_tool, game.directory, env), {}
            answer = "runtime preview frame channel=program path=%s width=" % picture

            def turn(_):
                state["epoch"], authorized = desk.authorize("%g" % to, "y1")
                assert authorized, state
                return "@set-properties " + EPOCH + state["epoch"]

            def committed(_):
                desk.ask("commit y1")
                return None

            def capture(_):
                state["asked"] = time.monotonic()
                return "@capture-preview-frame program %s" % picture

            def answered(line):
                assert not line.startswith(MASK_MADE), "The capture waited for the mask"
                if line.startswith(answer):
                    state["answered"] = time.monotonic() - state["asked"]
                    return True
                return False

            steps = [
                ("HSTREAM_PREVIEW channel=program status=ready generation=1 ", None),
                (after_frames(10), turn),
                (lambda line: line == "runtime property " + EPOCH + state["epoch"] + "\n", committed),
                # The worker has read the stitched frame back, and the model's seconds are ahead of it.
                ("HSTREAM_TIMING scope=calibration step=mask-readback ", capture),
                (answered, None),
                (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
                (after_frames(5), "@quit"),
            ]
            try:
                log = played(
                    dialogue(launch("--ui-preview-windows=program:1001,stitched:1002", "--ui-preview-active=program",
                                    "--options=pipeline.hmaudio.enable=0", sinks="RENDER"), preview, steps),
                    steps, "a capture during a rotation's mask")
            finally:
                desk.close()
            text = "".join(log)
            assert game.rotation() == to and not game.pending(), game.saved()["rink"]
            assert text.index(answer) < text.index(MASK_MADE), "The capture was answered after the mask"
            assert picture.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n", "The capture wrote no picture"
            assert "Timed out waiting for the Program outputs before a capture" not in text, text[-3000:]
            return dict(frames=frames(log), answered_s=round(state["answered"], 3))

        def captured_when_paused():
            """A capture of the preview asked of a paused run whose rotation's mask was finished during the
            pause is answered with the picture the window shows. The changed output's first frame waits for
            the resume, since a paused output takes none, and the capture does not wait for it."""
            preview = dict(env, HSTREAM_AMD_PREVIEW_OFFSCREEN="1")
            to, picture = 21, root / "captured-when-paused.png"
            desk, state = Desk(desk_tool, game.directory, env), {}
            answer = "runtime preview frame channel=program path=%s width=" % picture
            prepared_pause = "HSTREAM_PROCESS_PAUSE status=prepared generation=7"

            def turn(_):
                state["epoch"], authorized = desk.authorize("%g" % to, "x1")
                assert authorized, state
                return "@set-properties " + EPOCH + state["epoch"]

            def committed(_):
                desk.ask("commit x1")
                return None

            def prepared(line):
                assert not line.startswith(MASK_MADE), "The pause waited for the mask"
                return line.startswith(prepared_pause)

            def capture(_):
                # Long enough for a frame of the changed output to reach an output, were a paused one to take it.
                time.sleep(1.5)
                state["asked"] = time.monotonic()
                return "@capture-preview-frame program %s" % picture

            def answered(line):
                if line.startswith(answer):
                    state["answered"] = time.monotonic() - state["asked"]
                    return True
                return False

            steps = [
                ("HSTREAM_PREVIEW channel=program status=ready generation=1 ", None),
                (after_frames(10), turn),
                (lambda line: line == "runtime property " + EPOCH + state["epoch"] + "\n", committed),
                # The worker has read the stitched frame back, and the model's seconds are ahead of it.
                ("HSTREAM_TIMING scope=calibration step=mask-readback ", "@process-pause 7"),
                (prepared, None),
                # The mask is finished during the pause, and the changed output's first frame waits for the
                # outputs. Nothing the capture could wait for comes before the resume.
                (mask_published, capture),
                (answered, "@process-resume 7"),
                ("HSTREAM_PROCESS_PAUSE status=resumed generation=7", None),
                (lambda line: line.startswith("HSTREAM_AMD_FRAME ") and game.rotation() == to, None),
                (after_frames(5), "@quit"),
            ]
            try:
                log = played(
                    dialogue(launch("--ui-preview-windows=program:1001,stitched:1002", "--ui-preview-active=program",
                                    "--options=pipeline.hmaudio.enable=0", sinks="RENDER"), preview, steps,
                             limit=240, quiet=60),
                    steps, "a capture in a paused run whose mask was finished")
            finally:
                desk.close()
            text = "".join(log)
            assert game.rotation() == to and not game.pending(), game.saved()["rink"]
            assert state["answered"] < 5, ("A capture asked of a paused run waited", state["answered"])
            held = text[text.index(prepared_pause):text.index(answer)]
            assert MASK_PUBLISHED.search(held) and "HSTREAM_AMD_FRAME " not in held, (
                "A paused output took a frame", held)
            assert picture.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n", "The capture wrote no picture"
            assert "Timed out waiting for the Program outputs before a capture" not in text, text[-3000:]
            return dict(frames=frames(log), answered_s=round(state["answered"], 3))

        def automatic_mask():
            """A mask of the first frame the stitcher comes to, not of a selected time: the changed output's
            mask is made from the frame being stitched, and the game keeps no frame for it."""
            auto = "--options=stitching.rink_mask_frame_time=auto"

            def selection():
                return (game.saved()["rink"].get("mask_frame") or {}).get("selection", "auto")

            # The saved mask is of a selected time. This launch makes the automatic one first.
            made = subprocess.run(launch(auto, seconds=1), env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, text=True, timeout=600)
            assert made.returncode == 0 and selection() == "auto", (made.returncode, selection(), made.stdout[-4000:])
            before, rotation = game.picture(), game.rotation()
            desk, state = Desk(desk_tool, game.directory, env), {}

            def turn(_):
                state["epoch"], authorized = desk.authorize(rotation + 3, "s1")
                assert authorized, state
                return "@set-properties " + EPOCH + state["epoch"]

            def committed(_):
                desk.ask("commit s1")
                return None

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", turn),
                (lambda line: line == "runtime property " + EPOCH + state["epoch"] + "\n", committed),
                (mask_published, None),
                (after_frames(10), "@quit"),
            ]
            try:
                log = played(dialogue(launch(auto), env, steps), steps, "a rotation of an automatic mask")
            finally:
                desk.close()
            assert game.rotation() == rotation + 3 and game.picture() != before and not game.pending(), game.saved()["rink"]
            assert selection() == "auto", game.saved()["rink"].get("mask_frame")
            assert "step=mask-reload " not in "".join(log), "An automatic mask was made from a kept frame"
            return dict(frames=frames(log))

        def default_runner():
            """The default runner has no rotation during Play: it refuses the epoch, and the run goes on."""
            flat = [cli, "-g", game.directory.name, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
                    "--start-time=" + start, "--stitch-rotate-degrees=0", *OPTIONS]
            # No rotation is that runner's output. The launch makes its mask first, as a launch at another
            # rotation than the saved mask's does, and drops the corners with the old one.
            made = subprocess.run(flat + ["-t=1"], env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, text=True, timeout=600)
            assert made.returncode == 0 and game.rotation() == 0, (made.returncode, made.stdout[-4000:])
            write_corners()
            before = game.picture()
            desk, state = Desk(desk_tool, game.directory, env), {}

            def turn(_):
                state["epoch"], authorized = desk.authorize(3, "m1")
                assert authorized, state
                return "@set-properties " + EPOCH + state["epoch"]

            def taken_back(_):
                # What the desktop does with a refused command.
                assert desk.ask("rollback m1") == "rolled-back m1 restored=none"
                return None

            steps = [
                ("HSTREAM_AMD_FRAME sequence=10 ", turn),
                ("runtime command failed: ", taken_back),
                (after_frames(10), "@quit"),
            ]
            try:
                code, log, taken = dialogue(flat + ["-t=90"], env, steps)
            finally:
                desk.close()
            text = "".join(log)
            assert taken == len(steps) and code == 0, (taken, code, text[-5000:])
            assert SHARED_GRAPH not in text, "An unrotated launch without a recording ran the shared graph"
            assert "runtime property " + EPOCH not in text and "HSTREAM_CALIBRATION " not in text, text[-3000:]
            assert game.rotation() == 0 and game.picture() == before and not game.pending(), game.saved()["rink"]
            assert game.corners() == yaml.safe_load(CORNERS), "A refused rotation did not leave the corners"
            return dict(frames=frames(log))

        # The last case leaves the saved mask unrotated: the others launch at the saved mask's rotation, and
        # would then run on the default runner.
        cases = (turned, refused, superseded, stopped, stitched, unchanged, abandoned, rink_layer, recorded,
                 seek_camera, dropped, dropped_then_sought, same_again, same_again_later, at_start, end_deadline,
                 archive_turned_twice, selector_open, selection_and_epoch, unselected_at_start, selected_after_turn,
                 read_through_turn, untoned_after_turn, selected_then_turned, captured_in_mask, captured_when_paused,
                 automatic_mask, default_runner)
        unknown = set(only) - {function.__name__ for function in cases}
        assert not unknown, ("No such case", sorted(unknown))
        for function in cases:
            if not only or function.__name__ in only:
                case(function)
        assert owner.close() == 0 and not game.claimed(), "The game's claim was not released"
        print(json.dumps(summary), flush=True)
        assert not failures, failures


if __name__ == "__main__":
    main()
