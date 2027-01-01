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
    its calibration left is removed, the settings lose what was made from it, and the state stays pending
    with its cleanup not marked; under another owner the line is refused in the stitching library's words.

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
import sys
import threading
import time
import uuid

import AmdCalibrationStandIn as base
import AmdPromptStandIn as prompts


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


class Launch(prompts.Launch):
    def __init__(self, arguments, told):
        super().__init__(arguments, told)
        self.words = list(arguments)
        self.values["start-time"] = seconds_of(self.values.get("start-time", "0"))
        self.unlimited = "time-limit" not in self.values
        # The input of a launch with no limit of time (run), whether the launch's calibration has been said
        # complete, whether its restart's first record has been reached, and whether the channel it shows has
        # said its first picture.
        self.input = None
        self.calibrated = self.restarting = self.shown = False
        # The application reads its commands while its graph calibrates; the launcher reads none until its
        # calibration is complete. A faulty program has the other's place.
        self.reads_while_it_calibrates = self.application != (self.fault == "pause_other_place")
        # At the host's other pace (asks_while_paused): the pause whose resume has not been read yet, and
        # whether the solve has come to a prompt since.
        self.resume_owed, self.has_asked = None, False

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
        described = dict(version=1, generation=str(generation), error=words[1 if playing else 0])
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
        super().mask(saved)
        # The frame a mask of a selected time keeps, in the format of the stitch that made it, under the name
        # the game's record gives it. A faulty program keeps it in the other format, or names a frame it does
        # not hold.
        eight = self.eight_bits() != (self.fault == "kept_in_the_other_format")
        name = uuid.uuid4().hex + uuid.uuid4().hex
        saved["rink"]["mask_frame"]["input_id"] = name
        if self.fault != "kept_frame_missing":
            store = self.state / "rink-mask-input" / name
            store.mkdir(parents=True)
            (store / "manifest.yaml").write_text("format: %s\n" % (EIGHT_BITS if eight else TEN_BITS))

    def plan(self, saved):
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
        if not self.application:
            return what, owner
        calibrates = what in ("solve", "mask")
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

    def run(self):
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
                sequence, start_ns + elsewhere + ((begins[0] or 0) + sequence) * 16683333))

        def say(text):
            if text.startswith("HSTREAM_AMD_FRAME "):
                pairs[0] += 1
                sequence = int(text.split("sequence=")[1].split()[0])
                if begins[0] is None:
                    begins[0] = int(text.split("time-ns=")[1].split()[0]) // base.PERIOD - sequence
                return pair(sequence)
            if text.startswith("HSTREAM_PREVIEW channel=") and " status=ready " in text:
                self.shown = True
            if text.startswith("HSTREAM_AMD_COMPLETE "):
                if self.fault == "ends_by_itself":
                    return said(text)
                # Whatever the launch made, it plays from here on, and this loop takes its commands.
                self.calibrated = True
                paused = None
                while True:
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
                return said("HSTREAM_AMD_COMPLETE frames=%d %s" % (counted, text.split(" ", 2)[2]))
            return said(text)

        base.say = say
        try:
            status = super().run()
        finally:
            base.say = said
            sys.stdout = output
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
