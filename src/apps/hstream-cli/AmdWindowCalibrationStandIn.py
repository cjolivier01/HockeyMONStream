#!/usr/bin/env python3
"""A program that takes the main window's line of a calibration as far as the window's calibration cases read
one (AmdWindowCalibrationCases.py): no GPU, no recording, no tool.

It is the prompts' stand-in (AmdPromptStandIn.py), which is the calibration's with what a prompt adds, with
what the window's line adds to a line of those cases:

  - the window writes its start as hours, minutes and seconds, and names no limit of time: the launch plays
    until it is told to stop, by the window's `q` on its input, and its last record counts the pairs it said;
  - the window names its settings on every line, and a program reads each of them before it takes the game
    or not at all: the application refuses, before it takes the game, a line that calibrates and names a key
    neither of its tables holds on that line. The tables are the start-up's own two, read from their headers
    by the test that starts this program (amd_sides/WindowTables.py) and told here; the keys a line names are
    its options' and the ones the parser makes of its typed words (amd_sides/WindowLine.py, launch_keys), so
    the window's `--output-label=` is the key `output.label`. The launcher reads no table;
  - the stitch's precision is each program's own: the application stitches at the precision the line's key
    names, says so where it makes an alignment (`HSTREAM_HIGH_BIT_DEPTH`), and the frame a rink mask keeps
    is of that precision; the launcher says no such record and keeps a ten-bit frame whatever the key says;

  - a line that calibrates a new game and names the cameras' sensors alone as the method ends in the stitching
    library's words for recordings whose sensors give no offset, which this program's recordings are, with
    the status of its role (`windows`), before anything of a calibration is made; either program;
  - the window gives every launch a directory of its own for the picture a paused run keeps for the
    scoreboard's layout, and either program takes a line that calibrates with it and keeps nothing there
    unless it is paused;
  - a launch with no limit of time takes a pause of the process, as a desktop sends one, while it calibrates
    and while it plays: the pause is acknowledged, nothing is said until its resume, and the resume is
    acknowledged. Where a pause that is sent while the launch calibrates is prepared is the role's own
    (`windows`, `paused`): the application reads its commands while its graph calibrates and prepares the
    pause at once; the launcher reads none until its calibration is complete and prepares it there, ahead of
    its restart's record. With the layout's variable a pause keeps a description alone in the variable's
    directory, which says in the role's words why there is no picture: the one for a pause ahead of the
    shown channel's first picture, the other behind it, by the line (the panorama's, or Program's);
  - a game's own settings name the time of its rink mask where the line does not: a mask of the first frame
    by the game's settings is made in the graph the line asks for, as one by the line's option is;
  - a launch whose line starts at the recording's beginning and is not paced is one whose graph the
    application keeps: its pairs begin with the last pair its stitcher took for the calibration, as the
    calibration's stand-in has it, whatever the window's start is written as;
  - a launch that is read in step (STAND_IN_READ_IN_STEP=1, AmdPauseCommandCases.play) stands behind each
    line it says until its case has read it, and has sent what the line made it send: its input then says how
    many of its lines have been read (`#read N`);
  - the window's forced line names its owner, and where the game is pending under that owner from the input
    stage, as the window's plan of a Restart leaves it, the calibration is made under that owner: by either
    program;
  - the cleaner's line for an owner (`--clean --clean-expected-invalidation-id=OWNER`), by which a case asks
    for the cleanup the window runs in its own process: where the game is pending under that owner, what
    its calibration left is removed, the settings lose what was made from it, the name of the stitched output
    and the scoreboard's corners chosen on it among that, and the state stays pending with its cleanup not
    marked; under another owner the line is refused in the stitching library's words;
  - a board in use whose corners nobody has chosen: Program asks for them at its first picture, at the
    selector's page (AmdScoreboardStandIn.py's), behind the record of its restart where the launch calibrated,
    and the launch stands there until the page is answered or the launch is stopped; the corners the page
    saves are the game's, and the record of the selection names the game's stitched output;
  - a managed run that records by the window's words (a manifest, the job's switch of the recording on, and
    the database's directory, which the window names last as the run's own): the play tracker's database is
    written there, one run with a sample for each pair the launch said; an archive of the line holds a picture
    for each of those pairs; and a run that reads a board with an archive on its line keeps the readings'
    timeline where the program is the application, which the launcher does not;
  - the failure analysis' binding: the application says a scope and a context under it for each graph it
    configures; the launcher reads no such variable;
  - a rotation by the line that is not the one the game's saved output is of, on a game that plays: the
    launch turns that output and calibrates nothing. The application drops the game's rink mask, its stitched
    still and its scoreboard's corners once it has the game, and names only the keys its two tables hold; the
    launcher leaves the three;
  - a game that holds a request to frame its saved alignment again, pending from the stage that frames: the
    view is framed in a pass of its own, which says the projection's and the canvas's stages and no solver's,
    makes the maps and the stitched output's name again and keeps the project, takes the request out of the
    game's settings and retires the corners of its board, four real ones that stood beside the request among
    them; the mask is made next. The application asks for a
    board's corners behind that as behind any calibration; with nobody to ask it refuses the launch before it
    takes the game;
  - the window's line with Render off has the render sink and the previews' windows and names no channel to
    show: no channel says a first picture, by either program, and the launch is otherwise the line's with
    Render on;
  - an interrupt at the open page of the scoreboard's selector: nothing is saved, and the launch ends as one
    ends at its recording's end, by either program: the pairs that were under way are played with no board,
    its channel shows its first picture, and its last record counts them;
  - the window's variable of its own process names the launch's parent: a launch whose parent is another
    process ends at once.

Told one fault, it does that one thing wrong: the cases' own test (AmdWindowCalibrationCaseTest.py) holds
each case to refusing the fault named beside it. One word it can be told is no fault: `asks_while_paused` is
a host's other pace. The solve of a program that prepares its pause while it calibrates goes on behind the
acknowledgment for as long as the process is not stopped, and with that word it comes to its first prompt
before the program has read the pause's resume: a case takes the launch in either order.

WINDOW_STAND_IN is JSON, the prompts' stand-in's own words (`application`, `fault`, `pace`, `answers`),
`tables` (the closed table's keys, the window's of both of its lines, and the window's of Program's alone) and
`windows` (the role's row of the window's cases' own answers).
"""

import importlib.util
import json
import os
from pathlib import Path
import queue
import sqlite3
import sys
import threading
import time
import uuid

import yaml

import AmdCalibrationStandIn as base
import AmdPromptStandIn as prompts
import AmdScoreboardStandIn as scoreboard


def beside(name, directory):
    """A module of a directory beside this file."""
    spec = importlib.util.spec_from_file_location(name, Path(__file__).parent / directory / (name + ".py"))
    loaded = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(loaded)
    return loaded


window = beside("WindowLine", "amd_sides")
tables = beside("WindowTables", "amd_sides")

PRECISION = "pipeline.hmstitcher.properties.high-bit-depth"
METHOD = "stitching.sync_method"
NO_OFFSET = ("FAILED_PRECONDITION: IMU correlation is weak or constant; use audio or record shared rig movement")
REFUSED = "The AMD application does not yet support %s (hm::application::StartUp)"
# The record of the stitch's precision, by the mode the line's key names, and the two formats a rink mask's
# frame is kept in.
PRECISION_SAID = {
    "0": "mode=forced-off enabled=0 sources=0 unknown=0 minimum-source-bit-depth=0",
    "false": "mode=forced-off enabled=0 sources=0 unknown=0 minimum-source-bit-depth=0",
    "1": "mode=forced-on enabled=1 sources=0 unknown=0 minimum-source-bit-depth=0",
    "true": "mode=forced-on enabled=1 sources=0 unknown=0 minimum-source-bit-depth=0",
}
OF_THE_CAMERAS = "mode=auto enabled=1 sources=2 unknown=0 minimum-source-bit-depth=10"
TEN_BITS, EIGHT_BITS = "half4-bits", "rgba8"
# The settings of the window's line that this program reads beside the calibration's.
ROTATION = "stitching.post_stitch_rotate_degrees"
DATABASE = "pipeline.ds-playtracker.private-properties.telemetry-db-dir"
RECORDS = "hstream_ui.job.capture_telemetry"
BOARD = "rink.scoreboard."
STILL = "s.png"
ZEROS = [[0, 0]] * 4
# The canvas of a view framed again under Auto crop, which is the content's crop: smaller than the corners a
# page saved on the view it replaces reach, and so small that no player is tracked on it.
AUTO_CROPPED = (447, 90)
RESTARTED = "HSTREAM_CALIBRATION stage=playback-restart status=complete"
READY = "HSTREAM_PREVIEW channel="
PERIOD_NS = 16683333


def seconds_of(start):
    """A start as the window writes one, in seconds."""
    if ":" not in str(start):
        return str(start)
    hours, minutes, seconds = str(start).split(":")
    return repr(int(hours) * 3600 + int(minutes) * 60 + float(seconds))


# The variable a launch that is read in step finds (AmdPauseCommandCases.py, IN_STEP).
IN_STEP = "STAND_IN_READ_IN_STEP"


class Input:
    """The input of a launch with no limit of time, read on a thread of its own: the commands its case sends,
    in their order, and, for a launch that is read in step, how many of the launch's lines its case has read."""

    def __init__(self):
        self.commands, self.read, self.closed = queue.Queue(), 0, False
        threading.Thread(target=self.take, daemon=True).start()

    def take(self):
        for line in sys.stdin:
            line = line.strip()
            if line.startswith("#read "):
                self.read = int(line.split()[1])
            elif line:
                self.commands.put(line)
        self.closed = True
        self.commands.put("q")

    def next(self, wait=0.0):
        """The next command, or nothing where none has come within `wait` seconds. An input that has ended
        says the window's `q`."""
        try:
            return self.commands.get(timeout=wait) if wait else self.commands.get_nowait()
        except queue.Empty:
            return None


class Standing:
    """The output of a launch that is read in step: behind each line it has said, the launch stands until its
    case has read that line."""

    def __init__(self, output, read):
        self.output, self.read, self.said = output, read, 0

    def write(self, text):
        self.said += text.count("\n")
        return self.output.write(text)

    def flush(self):
        self.output.flush()
        while self.read.read < self.said and not self.read.closed:
            time.sleep(0.0002)


class Selector:
    """What the selector's page asks of the launch that opened it (AmdScoreboardStandIn.Page)."""

    def __init__(self, launch):
        self.launch, self.snapshot = launch, launch.state / STILL

    def draft(self):
        return dict(message="Review the corners, then save the selection.", points=[])

    def take(self, points):
        # The page refuses a corner outside the picture it shows: the canvas of the view the launch framed,
        # where it framed one.
        launch = self.launch
        width, height = launch.framed or scoreboard.CANVAS
        if any(not (0 <= x < width and 0 <= y < height) for x, y in points):
            return False
        # The corners saved are the ones the operator chose. A faulty program saves none, or others.
        if launch.fault == "page_unsaved":
            return True
        saved = launch.saved()
        chosen = [[2, 2], [8, 2], [8, 6], [2, 6]] if launch.fault == "page_elsewhere" else points
        saved.setdefault("rink", {}).setdefault("scoreboard", {})["perspective_polygon"] = chosen
        launch.write(saved)
        return True

    def declined(self):
        pass


class Launch(prompts.Launch):
    def __init__(self, arguments, told):
        super().__init__(arguments, told)
        self.words = list(arguments)
        self.values["start-time"] = seconds_of(self.values.get("start-time", "0"))
        self.unlimited = "time-limit" not in self.values
        root = os.environ.get("HM_CONFIG_ROOT")
        self.baseline = yaml.safe_load((Path(root) / "baseline.yaml").read_text()) if root else {}
        self.turns = self.selected = False
        # Whether the launch was interrupted at its scoreboard's page and ends as at its recording's end.
        self.stopped_at_page = False
        self.scopes, self.invocation = 0, uuid.uuid4().hex
        # Whether the launch frames a saved view again before it makes its mask, and whether a faulty one left
        # the replaced view's corners in the game's file behind that; and the canvas of the view it framed.
        self.reframes = self.retires_late = False
        self.framed = None
        # The input of a launch with no limit of time (run), whether the launch's calibration has been said
        # complete, whether its restart's first record has been reached, and whether the channel it shows has
        # said its first picture.
        self.input = None
        self.calibrated = self.restarting = self.shown = False
        # What a faulty program says where no pair belongs (run).
        self.pair_ahead = None
        # The application reads its commands while its graph calibrates; the launcher reads none until its
        # calibration is complete. A faulty program has the other's place.
        self.reads_while_it_calibrates = self.application != (self.fault == "pause_other_place")
        # At the host's other pace (asks_while_paused): the pause whose resume has not been read yet, and
        # whether the solve has come to a prompt since.
        self.resume_owed, self.has_asked = None, False

    def setting(self, saved, key):
        """A setting as the launch resolves it: by the line's own word, else as the game's settings name it,
        else as the baseline does."""
        if key in self.options:
            return self.options[key]
        for document in (saved, self.baseline):
            node = document
            for part in key.split("."):
                node = node.get(part) if isinstance(node, dict) else None
            if node is not None:
                return node
        return None

    def shown_first(self):
        """The channel the launch shows first. The window with Render off names none among its previews'
        windows (`--ui-preview-active=none`): such a launch shows no channel until one is selected, and none
        says a first picture. A faulty program shows Program's all the same."""
        channel = super().shown_first()
        if channel == "none":
            return "program" if self.fault == "shows_when_off" else None
        return channel

    def reads_a_board(self, saved):
        """Whether the launch reads its board with a layout: the rink's own is none for a game without a
        catalog."""
        layout = self.setting(saved, BOARD + "readings.layout")
        return bool(layout) and layout != "@rink"

    def asks_for_corners(self):
        """Whether Program asks for its board's corners at its first picture: a board that is drawn or read,
        corners nobody has chosen, and somebody to ask."""
        if "stitching-calibration-only" in self.flags or self.fault == "no_page":
            return False
        saved = self.saved()
        if self.setting(saved, BOARD + "display") == "none" and not self.reads_a_board(saved):
            return False
        corners = ((saved.get("rink") or {}).get("scoreboard") or {}).get("perspective_polygon")
        # A faulty program that frames a view again leaves the corners of the view it replaced in the game's
        # file until its page is answered, and asks all the same.
        if corners and corners != ZEROS and not self.retires_late:
            return False
        return os.environ.get("HM_NO_SCOREBOARD") != "1" and os.environ.get("HSTREAM_PROGRAM_BATCH") != "1"

    def select(self, said, under=None):
        """The selector's page, at the first picture: announced, and stood at until its operator answers or the
        launch is stopped, however long that takes. The record of the selection names the game's stitched
        output. `under` is what a faulty program does once the page is announced; and a faulty program gives
        its operator a deadline, and ends."""
        self.selected = True
        (self.state / STILL).write_bytes(scoreboard.snapshot(*scoreboard.CANVAS))
        page = scoreboard.Page(Selector(self))
        try:
            for _ in range(2 if self.fault == "page_twice" else 1):
                sys.stdout.flush()
                sys.stderr.write("Scoreboard corners are not configured. Open this private, expiring URL:\n"
                                 "  %s/?token=%s\n" % (page.origin, page.token))
                sys.stderr.flush()
            if under:
                under()
            opened = time.monotonic()
            while page.answer is None:
                # The launch's stop is looked for while the page stands.
                self.wait()
                time.sleep(0.005)
                if self.fault == "page_deadline" and time.monotonic() - opened > 0.2:
                    said("hstream-cli: DEADLINE_EXCEEDED: Scoreboard selection timed out")
                    self.give_back()
                    os._exit(1)
        except base.Stopped:
            # A selection that a stop ends saves nothing; a faulty program saves corners all the same.
            if self.fault == "stop_saves_corners":
                Selector(self).take([[1, 1], [9, 1], [9, 5], [1, 5]])
            # Either program ends a run that is interrupted at its page as it ends one at its recording's
            # end: the page closes, the pairs that were under way are played with no board, and the launch
            # ends well. A faulty one plays on as if nobody had stopped it.
            self.interrupted = False
            self.stopped_at_page = self.fault != "stop_ignored"
            return
        finally:
            page.close()
        said("Loaded scoreboard perspective polygon from config reload")
        if self.fault != "no_commit_record":
            output = (self.saved().get("rink") or {}).get("stitched_output_generation", "none")
            said("HSTREAM_SCOREBOARD_SELECTION status=committed generation=%s" % (
                "another output" if self.fault == "commit_other_output" else output))

    def bound(self, said):
        """The shared configurator's two records of a graph the application configures, under the failure
        analysis' binding. A faulty application says none, another binding, a count with a gap, or a context
        that does not read; a faulty launcher says them."""
        binding = os.environ.get(window.BINDING)
        if not binding or self.application == (self.fault == "binds_other") or self.fault == "binding_unsaid":
            return
        self.scopes += 2 if self.fault == "scope_skips" and self.scopes else 1
        named = dict(version=1, binding="0" * 64 if self.fault == "binding_other" else binding,
                     invocation=self.invocation, generation=self.scopes)
        said("HSTREAM_FAILURE_SCOPE " + json.dumps(dict(named, native_stage=0, instances=1)))
        said("HSTREAM_FAILURE_CONTEXT " + ("invalid" if self.fault == "context_invalid" else
                                           json.dumps(dict(named, context=dict(calibration_only=False)))))

    def reframe(self, saved):
        """A saved view framed again, in a pass of its own: the projection's and the canvas's stages, the maps,
        their record and the stitched output's identity made again, the project kept, the request taken out of
        the game's settings and the board's corners retired with the output they were chosen on. A faulty
        program also says a solver's stage, keeps the maps, keeps the request, or keeps the corners."""
        self.reframes = False
        if self.fault == "reframe_solves":
            self.record("features", "started", "working")
            self.record("features", "complete", "done")
        for stage in ("projection", "canvas"):
            self.record(stage, "started", "working")
            self.record(stage, "complete", "done")
        if self.fault != "reframe_keeps_maps":
            for name in base.MAPS:
                (self.state / name).write_text("%s of the view framed again\n" % name)
            (self.state / "stitching_generation_id").write_text(uuid.uuid4().hex)
            # The maps' record names the canvas of the view: under Auto crop the content's crop.
            auto = ((saved.get("stitching") or {}).get("projection_framing") or {}).get("auto_crop") is True
            self.framed = AUTO_CROPPED if auto else scoreboard.CANVAS
            (self.state / "stitching_canvas_provenance").write_text(
                "version=2\ncanvas-width=%d\ncanvas-height=%d\n" % self.framed)
        calibration = saved["hstream_ui"]["stitching_calibration"]
        if self.fault != "reframe_keeps_request":
            calibration.pop("reframe", None)
        board = (saved.get("rink") or {}).get("scoreboard")
        self.retires_late = self.fault == "reframe_retires_late"
        if isinstance(board, dict) and "perspective_polygon" in board and (
                self.fault not in ("reframe_keeps_corners", "reframe_retires_late")):
            board["perspective_polygon"] = None
        (self.state / base.MASK).unlink(missing_ok=True)

    def take(self):
        super().take()
        # A launch that turns the saved output: the application's configurator drops the game's rink mask, its
        # stitched still and its scoreboard's corners once it has the game; the launcher leaves the three. A
        # faulty program does what the other one does, or makes a map again.
        if self.fault == "play_takes_the_owner" and self.planned == "play":
            # A faulty program gives a game it only plays an owner of its own.
            saved = self.saved()
            saved["hstream_ui"]["stitching_calibration"]["invalidation_id"] = str(uuid.uuid4())
            self.write(saved)
        if not self.turns:
            return
        if self.application != (self.fault == "turn_keeps_other"):
            for name in (base.MASK, STILL):
                (self.state / name).unlink(missing_ok=True)
            saved = self.saved()
            board = (saved.get("rink") or {}).get("scoreboard")
            if isinstance(board, dict) and "perspective_polygon" in board:
                board["perspective_polygon"] = None
            self.write(saved)
        if self.fault == "turn_remaps":
            (self.state / base.MAPS[0]).write_text("%s of a turn\n" % base.MAPS[0])

    def commanded(self):
        # A launch with no limit of time reads its input itself (run): the calibration's stand-in, which
        # plays a limited run's commands, reads none of it.
        return not self.unlimited and super().commanded()

    def mask_time(self):
        # The line's own word for the mask's time, else the game's own settings' where they name the first
        # frame. A faulty program reads the line alone.
        if "stitching.rink_mask_frame_time" not in self.options and self.fault != "mask_time_of_the_line":
            if (self.saved().get("stitching") or {}).get("rink_mask_frame_time") == "auto":
                return "auto"
        return super().mask_time()

    # A pause of the process, in a launch with no limit of time.
    def kept_for_the_layout(self, generation):
        """What a pause keeps in the directory the layout's variable names: a description alone, with the
        role's words for why there is no picture. A faulty program keeps nothing, keeps the other place's
        words, keeps a picture nobody could have, or names a source."""
        directory = os.environ.get(window.LAYOUT_FRAMES)
        if not directory or self.fault == "pause_keeps_nothing":
            return
        words = self.told["windows"]["paused"]["stitched" if "stitching-calibration-only" in self.flags else "program"]
        playing = self.shown != (self.fault == "pause_other_words")
        # A description names the pause it is kept at; a faulty program names another.
        named = "7" if self.fault == "pause_other_number" else str(generation)
        described = dict(version=1, generation=named, error=words[1 if playing else 0])
        if self.fault == "pause_names_a_source":
            described["source"] = "stitched"
        if self.fault == "pause_keeps_a_picture":
            (Path(directory) / "frame.png").write_text("a picture nobody could have\n")
        (Path(directory) / "frame.json").write_text(json.dumps(described))

    def pause(self, generation):
        """A pause of the process: acknowledged, and nothing more is done until its resume, which is
        acknowledged too. A faulty program says that the pause failed, or acknowledges a resume twice."""
        if self.fault == "pause_fails":
            base.say("runtime process pause failed: paced pipeline did not quiesce")
        self.kept_for_the_layout(generation)
        base.say("HSTREAM_PROCESS_PAUSE status=prepared generation=%s" % generation)
        # A faulty program says a pair inside a pause it prepared before its playback.
        if self.fault == "first_pause_says_a_pair" and self.pair_ahead is not None:
            self.pair_ahead()
        if self.fault == "asks_while_paused" and not self.has_asked:
            # The solve goes on, and the input is read again once it has asked a prompt (serve).
            self.resume_owed = generation
            return
        while True:
            line = self.input.next(0.005)
            if line == "q":
                raise base.Stopped(0)
            if line and line.split()[0] == "@process-resume":
                break
        for _ in range(2 if self.fault == "resume_twice" else 1):
            base.say("HSTREAM_PROCESS_PAUSE status=resumed generation=%s" % line.split()[1])

    def serve(self):
        """The commands the launch's input holds now, taken: a pause of the process. Whatever else a case
        sends while a launch calibrates is not this stand-in's to play."""
        while self.input is not None:
            if self.resume_owed is not None and not self.has_asked:
                return
            line = self.input.next()
            if line is None:
                return
            if line.split()[0] == "@process-pause":
                self.pause(line.split()[1])
            elif line.split()[0] == "@process-resume" and self.resume_owed is not None:
                self.resume_owed = None
                base.say("HSTREAM_PROCESS_PAUSE status=resumed generation=%s" % line.split()[1])
            elif line == "q":
                raise base.Stopped(0)

    def ask(self, prompt, directory):
        self.has_asked = True
        return super().ask(prompt, directory)

    def wait(self):
        super().wait()
        if self.reads_while_it_calibrates and not self.calibrated:
            self.serve()

    def record(self, stage, status, message):
        if stage == "playback-restart" and not self.restarting:
            # Behind the calibration's completion and ahead of the restart's first record: a pause that was
            # sent while the launch calibrated, and that its program did not read there, is prepared here.
            self.restarting = True
            self.serve()
        if (stage, status) == ("calibration", "complete"):
            self.calibrated = True
        super().record(stage, status, message)

    def clean(self):
        """The cleaner's line for an owner. Returns the status."""
        saved = self.saved()
        calibration = (saved.get("hstream_ui") or {}).get("stitching_calibration") or {}
        if calibration.get("status") != "pending" or calibration.get("invalidation_id") != self.expected_owner():
            base.say(("" if self.application else "hstream-cli: ") + "ABORTED: Stitching invalidation was superseded")
            return 1
        self.take()
        removed = 0
        # A faulty cleaner removes nothing, marks the cleanup itself, or ends with a failed status.
        if self.fault != "cleaner_keeps":
            for name in base.ALIGNMENT + [base.MASK, "stitching_generation_id"]:
                if (self.state / name).exists():
                    (self.state / name).unlink()
                    removed += 1
            # What the settings hold that was made from the calibration: the cameras' offsets and the name of
            # the stitched output.
            (saved.get("game") or {}).get("stitching", {}).pop("frame_offsets", None)
            (saved.get("rink") or {}).pop("stitched_output_generation", None)
            # And the scoreboard's corners, which were chosen on that output: the canonical key null and the
            # cropper's own key gone, as the stitching library's cleanup writes them. A faulty cleaner leaves
            # them in the file.
            if self.fault != "cleaner_keeps_corners":
                saved.setdefault("rink", {}).setdefault("scoreboard", {})["perspective_polygon"] = None
                ((saved.get("pipeline") or {}).get("hmplaycropper") or {}).pop("scoreboard-perspective-polygon", None)
        if self.fault == "cleaner_marks":
            calibration["artifacts_invalidated"] = True
        self.write(saved)
        self.give_back()
        base.say('Removed %d stitch artifact file(s) from "%s"' % (removed, self.game))
        return 1 if self.fault == "cleaner_fails" else 0

    def eight_bits(self):
        """Whether the launch stitches at eight bits: the application where the line's key says so. A faulty
        application stitches at ten bits whatever the key says, and a faulty launcher at the key's eight."""
        named = self.options.get(PRECISION) in ("0", "false")
        if self.application:
            return named and self.fault != "precision_ignored"
        return named and self.fault == "launcher_at_eight"

    def solve(self, saved, owner):
        # The application says the precision of its stitch with a graph it configures; the launcher says no
        # such record. A faulty application says none, or the cameras' own where the key forces one.
        if self.application and self.fault != "precision_unsaid":
            said = PRECISION_SAID.get(self.options.get(PRECISION), OF_THE_CAMERAS)
            if self.fault in ("precision_ignored", "precision_of_the_cameras"):
                said = OF_THE_CAMERAS
            base.say("HSTREAM_HIGH_BIT_DEPTH " + said)
        elif not self.application and self.fault == "launcher_at_eight":
            base.say("HSTREAM_HIGH_BIT_DEPTH " + PRECISION_SAID["0"])
        return super().solve(saved, owner)

    def mask(self, saved):
        if self.reframes:
            self.reframe(saved)
        super().mask(saved)
        # The frame a mask of a selected time keeps, in the format of the stitch that made it, under the name
        # the game's record gives it. A faulty program keeps it in the other format, or names a frame it does
        # not hold.
        eight = self.eight_bits() != (self.fault == "kept_in_the_other_format")
        # The stitched still, which is made with the mask.
        (self.state / STILL).write_bytes(scoreboard.snapshot(*scoreboard.CANVAS))
        name = uuid.uuid4().hex + uuid.uuid4().hex
        saved["rink"]["mask_frame"]["input_id"] = name
        if self.fault != "kept_frame_missing":
            store = self.state / "rink-mask-input" / name
            store.mkdir(parents=True)
            (store / "manifest.yaml").write_text("format: %s\n" % (EIGHT_BITS if eight else TEN_BITS))

    def plan(self, saved):
        # A game that holds a request to frame its saved alignment again, pending from the stage that frames:
        # the launch frames the view and makes its mask, under the request's owner, which its line names.
        state = (saved.get("hstream_ui") or {}).get("stitching_calibration") or {}
        if state.get("reframe") and state.get("status") == "pending" and state.get("stale_from") == "canvas":
            owner = state["reframe"].get("desired_owner")
            if self.expected_owner() != owner:
                return "refuse", (78 if self.application else 1, "ABORTED: Stitching invalidation was superseded")
            nobody = os.environ.get("HM_NO_SCOREBOARD") == "1" or os.environ.get("HSTREAM_PROGRAM_BATCH") == "1"
            board = "stitching-calibration-only" not in self.flags and not (
                self.setting(saved, BOARD + "display") == "none" and not self.reads_a_board(saved))
            # The application refuses a board without corners behind a view edit where nobody is asked; a
            # faulty one refuses it where its operator is, as before the page behind a view edit was opened.
            # A board that is read with a layout would end the launch at its first picture with nobody to
            # ask: that launch is the scoreboard's own question's to refuse, in its sentence.
            if self.application and board and nobody and self.reads_a_board(saved):
                return "refuse", (78, REFUSED % (
                    "a launch that would end at its first picture: the launch draws or reads a scoreboard, %s has "
                    "no corners for it, and the scoreboard's selection would end there (%s)" % (
                        self.game.name, scoreboard.UNSELECTED)))
            if self.application and board and (nobody or self.fault == "view_board_refused"):
                return "refuse", (78, REFUSED % (
                    "a scoreboard without corners behind a view framed again, with nobody to ask: the launch "
                    "draws or reads a scoreboard (%s)" % self.game.name if nobody else
                    "selecting the scoreboard's corners behind a view framed again: the launch draws or reads a "
                    "scoreboard (%s)" % self.game.name))
            self.reframes = True
            what = "mask"
        else:
            what, owner = super().plan(saved)
        if what in ("refuse", "stuck"):
            return what, owner
        # The window's forced line names its owner. Where the game is pending under that owner from the input
        # stage, the desktop's Restart has staged the calibration, and the launch makes it under that owner. A
        # faulty program makes an owner of its own for it.
        calibration = (saved.get("hstream_ui") or {}).get("stitching_calibration") or {}
        named = self.expected_owner()
        if (what == "solve" and "force-reconfigure" in self.flags and named
                and calibration.get("invalidation_id") == named and calibration.get("status") == "pending"
                and calibration.get("stale_from") == "input"):
            owner = str(uuid.uuid4()) if self.fault == "restart_owner_replaced" else named
        # The sensors alone, where the launch synchronizes: these recordings' sensors give no offset, and
        # either program ends in the library's words. A faulty one says nothing of it, ends with another
        # status, or synchronizes by the sound and calibrates.
        if what == "solve" and self.options.get(METHOD) == "imu" and self.fault != "sensors_calibrates":
            status = self.told["windows"]["sensors_status"] + (1 if self.fault == "sensors_status" else 0)
            # The game is taken, the cameras are synchronized, and the launch ends there: with a record of a
            # calibration that failed where the role says one, which a faulty program leaves out or says twice.
            # A faulty program also leaves the game under an owner of its own, or leaves maps behind.
            self.take()
            if self.fault == "sensors_takes_the_owner":
                state = saved.setdefault("hstream_ui", {}).setdefault("stitching_calibration", {})
                state["invalidation_id"] = str(uuid.uuid4())
                self.write(saved)
            if self.fault == "sensors_leaves_maps":
                (self.state / "stitching_generation_id").write_text("maps nobody made\n")
            self.give_back()
            if self.fault == "sensors_silent":
                return "refuse", (status, "")
            records = (1 if self.told["windows"]["sensors_record"] else 0) + (
                {"sensors_no_record": -1, "sensors_record_twice": 1}.get(self.fault, 0))
            for _ in range(max(records, 0)):
                base.say("HSTREAM_CALIBRATION stage=calibration status=failed message=" + NO_OFFSET)
            return "refuse", (status, ("hstream-cli: " if not self.application else "") + NO_OFFSET)
        # A rotation by the line that is not the one the game's saved output is of, on a game that plays: the
        # launch turns that output and calibrates nothing.
        named_angle = self.options.get(ROTATION)
        has = float((saved.get("stitching") or {}).get("post_stitch_rotate_degrees") or 0)
        self.turns = what == "play" and named_angle is not None and float(named_angle) != has
        boxes = self.options.get("pipeline.hmplaycropper.plot-player-tracking") == "true"
        if not self.application:
            # The launcher's own Program runner draws no players' boxes, and says so before it calibrates; its
            # shared graph, which a launch that records or turns its output plays on, draws them. A faulty
            # launcher plays the line.
            shared = (self.options.get(RECORDS) == "true" and DATABASE in self.options) or (
                named_angle is not None and float(named_angle) != 0)
            if (boxes and not shared and "stitching-calibration-only" not in self.flags
                    and self.fault != "boxes_play"):
                return "refuse", (1, "hstream-cli: AMD Program does not yet support diagnostic drawing: "
                                     "pipeline.hmplaycropper.plot-player-tracking")
            return what, owner
        if boxes and self.fault == "named_refused":
            return "refuse", (78, REFUSED % "drawing the players' boxes on a launch that calibrates")
        calibrates = what in ("solve", "mask")
        if self.turns and self.fault == "turn_layout_refused" and os.environ.get(window.LAYOUT_FRAMES):
            # The layout's variable is kept on a launch that turns the saved output. A faulty application
            # refuses it there.
            return "refuse", (78, REFUSED % (
                "the picture a paused run keeps for the scoreboard's layout (%s) on a launch that turns the saved "
                "output" % window.LAYOUT_FRAMES))
        if self.turns:
            # A launch that only turns names the keys of the two tables, as one that calibrates does. A faulty
            # application holds it to the calibration's table alone, and refuses the window's first key.
            key = tables.outside(self.told["tables"], window.launch_keys(self.words),
                                 "stitching-calibration-only" not in self.flags)
            if self.fault == "turn_closed_table":
                key = next((name for name in window.launch_keys(self.words)
                            if name not in self.told["tables"]["closed"]), None)
            if key:
                return "refuse", (78, REFUSED % (
                    "turning the stitched output: the launch's options or overlay name %s, and a launch that "
                    "turns the saved output of %s names only the settings its two tables open "
                    "(kOpenCalibrationSettings, kWindowCalibrationSettings)" % (key, self.game.name)))
        # The application reads the line's settings before it takes the game. A faulty one refuses a line
        # that calibrates at eight bits by the precision's key, which a calibration is made at as at ten.
        if calibrates and self.options.get(PRECISION) in ("0", "false") and self.fault == "eight_bits_refused":
            return "refuse", (78, REFUSED % "calibrating at eight bits")
        # A faulty one refuses a line that calibrates for the scoreboard layout's variable, which the window
        # gives every launch.
        if calibrates and self.fault == "layout_refused" and os.environ.get(window.LAYOUT_FRAMES):
            return "refuse", (78, REFUSED % (
                "the picture a paused run keeps for the scoreboard's layout (%s) on a launch that calibrates "
                "first" % window.LAYOUT_FRAMES))
        if calibrates:
            # The first key, by its text, that no table holds on this line: Program's, or the panorama's.
            key = tables.outside(self.told["tables"], window.launch_keys(self.words),
                                 "stitching-calibration-only" not in self.flags)
            if key:
                return "refuse", (78, REFUSED % (
                    "calibrating: the launch's options or overlay name %s, and a launch that calibrates %s "
                    "names only the settings its two tables open (kOpenCalibrationSettings, "
                    "kWindowCalibrationSettings)" % (key, self.game.name)))
        return what, owner

    def managed(self):
        return bool(os.environ.get("HSTREAM_JOB_MANIFEST"))

    def record_run(self, pairs):
        """The play tracker's database of a managed run that records by the window's words: in the directory the
        line names last, the run's own, where the finalizer finds it. One run, complete at the stream's end, with
        a sample for each pair the launch said, at that pair's time from the first, and Program's camera from
        the first frame with players: none for a run that tracked nobody. A faulty program leaves a sample out,
        closes its run as failed, or records a camera with no player."""
        directory = self.options.get(DATABASE)
        if (not self.managed() or self.options.get(RECORDS) != "true" or not directory
                or "stitching-calibration-only" in self.flags or self.fault == "telemetry_unrecorded"):
            return
        Path(directory).mkdir(parents=True, exist_ok=True)
        samples = pairs - 1 if self.fault == "telemetry_short" else pairs
        failed = self.fault == "telemetry_failed"
        connection = sqlite3.connect(str(Path(directory) / (self.game.name + "_telemetry.db")))
        try:
            connection.executescript(
                "CREATE TABLE runs(game_id TEXT, completed INTEGER, outcome TEXT, sample_count INTEGER);"
                "CREATE TABLE frames(sample_id INTEGER PRIMARY KEY, pts_ns INTEGER);"
                "CREATE TABLE tracks(sample_id INTEGER);"
                "CREATE TABLE cameras(sample_id INTEGER, role TEXT);"
                "CREATE TABLE config_events(kind TEXT, artifact_contents TEXT);")
            connection.execute("INSERT INTO runs VALUES (?, ?, ?, ?)", (
                self.game.name, 0 if failed else 1, "failed" if failed else "end-of-stream", samples))
            tracked = self.framed != AUTO_CROPPED
            for pair in range(samples):
                connection.execute("INSERT INTO frames VALUES (?, ?)", (pair + 1, pair * PERIOD_NS))
                if tracked:
                    connection.execute("INSERT INTO tracks VALUES (?)", (pair + 1,))
                if tracked or self.fault == "camera_without_players":
                    connection.execute("INSERT INTO cameras VALUES (?, 'program')", (pair + 1,))
            connection.execute("INSERT INTO config_events VALUES ('run-configuration', 'schema: stand-in')")
            connection.commit()
        finally:
            connection.close()

    def archived(self, pairs):
        """The archives the playback wrote hold a picture for each pair the launch said. A faulty program's
        hold one fewer."""
        output = Path(os.environ["HM_OUTPUT_WORK_DIR"]) / self.game.name
        for path in sorted(output.glob("*_output*.m*")) if output.is_dir() else []:
            path.write_text("%d pictures\n" % (pairs - 1 if self.fault == "archive_short" else pairs))

    def timeline(self, pairs):
        """The readings' timeline of a managed run that reads a board and writes an archive, where the launch's
        settings keep one: the application keeps it, a first line that names the game and then the readings;
        the launcher keeps none. A faulty application keeps none, or a line that does not read; a faulty
        launcher keeps one."""
        saved = self.saved()
        keeps = str(self.setting(saved, BOARD + "readings.record")).lower() == "true"
        archives = any(sink.startswith("ENCODE_") for sink in self.sinks())
        if not (self.managed() and archives and keeps and self.reads_a_board(saved)):
            return
        if self.application == (self.fault in ("no_timeline", "launcher_keeps_timeline")):
            return
        output = Path(os.environ["HM_OUTPUT_WORK_DIR"]) / self.game.name
        output.mkdir(parents=True, exist_ok=True)
        lines = [json.dumps(dict(schema="hstream-scoreboard-timeline-v1", game_id=self.game.name))]
        lines += [json.dumps(dict(schema="hstream-scoreboard-reading-v1", time_ns=pair * PERIOD_NS))
                  for pair in range(0, pairs, 20)]
        if self.fault == "timeline_unread":
            lines.append("a reading nobody can read")
        (output / (self.game.name + "_scoreboard.jsonl")).write_text("\n".join(lines) + "\n")

    def run(self):
        # The window's variable of its own process names the launch's parent.
        parent = os.environ.get("HSTREAM_UI_PARENT_PID")
        if parent and int(parent) != os.getppid():
            base.say("hstream-cli: FAILED_PRECONDITION: HSTREAM_UI_PARENT_PID names a process that is not the "
                     "launch's parent")
            return 1
        # A faulty program keeps a picture for the layout's editor, which a paused run alone does.
        if self.fault == "layout_frame_kept" and os.environ.get(window.LAYOUT_FRAMES):
            (Path(os.environ[window.LAYOUT_FRAMES]) / "frame.png").write_text("a picture nobody paused for\n")
        if "clean" in self.flags:
            return self.clean()
        if not self.unlimited:
            return super().run()
        # A launch with no limit of time plays until it is told to stop: the pairs behind the first ones are
        # said here, one a pace, and the last record counts them all. Its input is read on a thread of its own;
        # a launch that is read in step stands behind each line it says.
        self.input = Input()
        output = sys.stdout
        if os.environ.get(IN_STEP) == "1" and self.fault != "out_of_step":
            sys.stdout = Standing(output, self.input)
        said = base.say
        pairs = [0]
        # The pair the launch's records begin with, counted from the pair at the window's start: the
        # calibration's stand-in's own, which is the last pair a kept graph's stitcher took.
        begins = [None]
        start_ns = int(float(self.values["start-time"]) * 10**9)

        def pair(sequence):
            # A pair lies where the launch plays from: the window's start, and a period a pair behind it. A
            # faulty program plays from a second later.
            elsewhere = 10**9 if self.fault == "first_pair_elsewhere" else 0
            said("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (
                sequence, start_ns + elsewhere + ((begins[0] or 0) + sequence) * PERIOD_NS))

        early = [0]

        def first_picture():
            # Program asks for its board's corners at its first picture, once: ahead of the channel's first
            # picture and of every pair. A faulty program says a pair, or its channel's picture, first.
            if self.selected or not self.asks_for_corners():
                return
            if self.fault == "pair_before_page":
                pair(0)
                early[0] = 1
            if self.fault == "ready_before_page" and self.shown_first():
                said(READY + "%s status=ready generation=1 message=First GPU frame presented "
                     "resolution=1280x720" % self.shown_first())

            def pair_under_the_page():
                # A faulty program says its first pair while the page stands.
                pair(0)
                early[0] = 1

            self.select(said, pair_under_the_page if self.fault == "pair_under_page" else None)

        def pair_ahead():
            # A faulty program's first pair, said where none belongs: the pairs behind it count on from it.
            pair(0)
            early[0] = 1

        self.pair_ahead = pair_ahead

        def say(text):
            if text.startswith(RESTARTED) and self.fault == "graph_kept_said":
                # A faulty application says the record of a graph it calibrated in and kept, where its
                # calibration was made in passes.
                said("HSTREAM_TIMING scope=calibration step=restart ms=0.0 detail=kept")
            if text.startswith(RESTARTED) and self.fault == "page_before_restart":
                first_picture()
            if text.startswith("HSTREAM_CALIBRATION stage=input status=started"):
                # The first graph the launch configures, where it calibrates.
                self.bound(said)
            if text.startswith(READY) and " status=ready " in text:
                first_picture()
                # The channel the launch shows has its first picture: what a pause keeps from here on.
                self.shown = True
                if self.fault == "ready_before_page" and self.selected:
                    return None
            if text.startswith("HSTREAM_AMD_FRAME "):
                if not pairs[0]:
                    # The graph that plays.
                    first_picture()
                    # A faulty program plays no pair behind a stop at its page.
                    if self.stopped_at_page and self.fault == "stop_plays_nothing":
                        return None
                    # A faulty program says a stage of a calibration on a launch that makes none.
                    if self.fault == "stage_unmade" and self.planned == "play":
                        said("HSTREAM_CALIBRATION stage=rink-mask status=complete message=done")
                    self.bound(said)
                    pairs[0] = early[0]
                pairs[0] += 1
                sequence = int(text.split("sequence=")[1].split()[0])
                if begins[0] is None:
                    begins[0] = int(text.split("time-ns=")[1].split()[0]) // base.PERIOD - sequence
                return pair(sequence + early[0])
            if text.startswith("HSTREAM_AMD_COMPLETE "):
                if self.fault == "ends_by_itself":
                    return said(text)
                # Whatever the launch made, it plays from here on, and this loop takes its commands: the
                # window's `q`, and a pause of the process with its resume. A launch that was stopped at its
                # page plays no more.
                self.calibrated = True
                paused = None
                while not self.stopped_at_page:
                    line = self.input.next(0.005 if paused else 0.0)
                    if line == "q":
                        break
                    if line and line.split()[0] == "@process-pause":
                        paused = line.split()[1]
                        if self.fault == "pause_fails":
                            said("runtime process pause failed: paced pipeline did not quiesce")
                        self.kept_for_the_layout(paused)
                        said("HSTREAM_PROCESS_PAUSE status=prepared generation=%s" % paused)
                    elif line and line.split()[0] == "@process-resume":
                        paused = None
                        for _ in range(2 if self.fault == "resume_twice" else 1):
                            said("HSTREAM_PROCESS_PAUSE status=resumed generation=%s" % line.split()[1])
                    if paused and self.fault != "pause_says_pairs":
                        continue
                    pair(pairs[0])
                    pairs[0] += 1
                    self.wait()
                counted = pairs[0] - (1 if self.fault == "fewer_pairs" else 0)
                # A run on the canvas of an Auto crop tracks no player.
                tracks = "track-observations=0" if self.framed == AUTO_CROPPED else text.split(" ", 2)[2]
                return said("HSTREAM_AMD_COMPLETE frames=%d %s" % (counted, tracks))
            return said(text)

        base.say = say
        try:
            status = super().run()
        finally:
            base.say = said
            sys.stdout = output
        if status == 0:
            self.archived(pairs[0])
            self.record_run(pairs[0])
            self.timeline(pairs[0])
        if self.fault == "saved_pending" and status == 0:
            # A faulty program plays and leaves the calibration it made as pending.
            saved = self.saved()
            state = (saved.get("hstream_ui") or {}).get("stitching_calibration")
            if state:
                state["status"] = "pending"
                self.write(saved)
        return status


def main():
    told = json.loads(os.environ["WINDOW_STAND_IN"])
    return Launch(sys.argv[1:], told).run()


if __name__ == "__main__":
    sys.exit(main())
