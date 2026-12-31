#!/usr/bin/env python3
"""A program that takes the main window's line of a calibration as far as the window's calibration cases read
one (AmdWindowCalibrationCases.py): no GPU, no recording, no tool.

It is the prompts' stand-in (AmdPromptStandIn.py), which is the calibration's with what a prompt adds, with
what the window's line adds to a line of those cases:

  - the window writes its start as hours, minutes and seconds, and names no limit of time: the launch plays
    until it is told to stop, by the window's `q` on its input, and its last record counts the pairs it said;
  - the window names its settings on every line, and a program reads each of them before it takes the game
    or not at all: the application refuses, before it takes the game, a line that calibrates at eight bits by
    the precision's key, and a line that calibrates and names a key neither of its tables holds on that line.
    The tables are the start-up's own two, read from their headers by the test that starts this program
    (amd_sides/WindowTables.py) and told here; the keys a line names are its options' and the ones the parser
    makes of its typed words (amd_sides/WindowLine.py, launch_keys), so the window's `--output-label=` is the
    key `output.label`. The launcher calibrates at ten bits whatever the key says and reads no table.

  - a line that calibrates a new game and names the cameras' sensors alone as the method ends in the stitching
    library's words for recordings whose sensors give no offset, which this program's recordings are, with
    the status of its role (`windows`), before anything of a calibration is made; either program;
  - the window's forced line names its owner, and where the game is pending under that owner from the input
    stage, as the window's plan of a Restart leaves it, the calibration is made under that owner: by either
    program;
  - the cleaner's line for an owner (`--clean --clean-expected-invalidation-id=OWNER`), by which a case asks
    for the cleanup the window runs in its own process: where the game is pending under that owner, what
    its calibration left is removed, the settings lose what was made from it, and the state stays pending
    with its cleanup not marked; under another owner the line is refused in the stitching library's words.

Told one fault, it does that one thing wrong: the cases' own test (AmdWindowCalibrationCaseTest.py) holds
each case to refusing the fault named beside it.

WINDOW_STAND_IN is JSON, the prompts' stand-in's own words (`application`, `fault`, `pace`, `answers`),
`tables` (the closed table's keys, the window's of both of its lines, and the window's of Program's alone) and
`windows` (the role's row of the window's cases' own answers).
"""

import importlib.util
import json
import os
from pathlib import Path
import select
import sys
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
EIGHT_BITS = ("calibrating at eight bits: pipeline.hmstitcher.properties.high-bit-depth switches the stitch's ten "
              "bits off, and the application makes a calibration's stills and the frame its rink mask keeps at the "
              "stitch's precision; the AMD launcher calibrates at ten bits whatever the key says")


def seconds_of(start):
    """A start as the window writes one, in seconds."""
    if ":" not in str(start):
        return str(start)
    hours, minutes, seconds = str(start).split(":")
    return repr(int(hours) * 3600 + int(minutes) * 60 + float(seconds))


def told_to_stop():
    """Whether the launch's input holds the window's `q`."""
    ready, _, _ = select.select([sys.stdin], [], [], 0)
    return bool(ready) and sys.stdin.readline().strip() in ("q", "")


class Launch(prompts.Launch):
    def __init__(self, arguments, told):
        super().__init__(arguments, told)
        self.words = list(arguments)
        self.values["start-time"] = seconds_of(self.values.get("start-time", "0"))
        self.unlimited = "time-limit" not in self.values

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
            self.take()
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
        # The application reads the line's settings before it takes the game: a faulty one calibrates at
        # eight bits, or with a setting no table holds.
        if calibrates and self.options.get(PRECISION) in ("0", "false") and self.fault != "eight_bits_plays":
            return "refuse", (78, REFUSED % EIGHT_BITS)
        if calibrates and self.fault != "table_open":
            # The first key, by its text, that no table holds on this line: Program's, or the panorama's.
            key = tables.outside(self.told["tables"], window.launch_keys(self.words),
                                 "stitching-calibration-only" not in self.flags)
            if key:
                return "refuse", (78, REFUSED % (
                    "calibrating: the launch's options or overlay name %s, and a launch that calibrates %s "
                    "names only the settings its table opens (kOpenCalibrationSettings)" % (key, self.game.name)))
        return what, owner

    def run(self):
        if "clean" in self.flags:
            return self.clean()
        if not self.unlimited:
            return super().run()
        # A launch with no limit of time plays until it is told to stop: the pairs behind the first ones are
        # said here, one a pace, and the last record counts them all.
        said = base.say
        pairs = [0]
        start_ns = int(float(self.values["start-time"]) * 10**9)

        def pair(sequence):
            # A pair lies where the launch plays from: the window's start, and a period a pair behind it.
            said("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (sequence, start_ns + sequence * 16683333))

        def say(text):
            if text.startswith("HSTREAM_AMD_FRAME "):
                pairs[0] += 1
                return pair(int(text.split("sequence=")[1].split()[0]))
            if text.startswith("HSTREAM_AMD_COMPLETE "):
                if self.fault == "ends_by_itself":
                    return said(text)
                while not told_to_stop():
                    pair(pairs[0])
                    pairs[0] += 1
                    self.wait()
                counted = pairs[0] - (1 if self.fault == "fewer_pairs" else 0)
                return said("HSTREAM_AMD_COMPLETE frames=%d %s" % (counted, text.split(" ", 2)[2]))
            return said(text)

        base.say = say
        try:
            return super().run()
        finally:
            base.say = said


def main():
    told = json.loads(os.environ["WINDOW_STAND_IN"])
    return Launch(sys.argv[1:], told).run()


if __name__ == "__main__":
    sys.exit(main())
