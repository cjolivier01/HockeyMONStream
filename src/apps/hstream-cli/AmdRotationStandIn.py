#!/usr/bin/env python3
"""A program that plays a game and turns its stitched output as far as the rotation's cases read one
(AmdRotationCases.py), and the desk that stands in for the desktop: no GPU, no recording, no tool.

As the program it takes a launch's command line and environment, reads the game's saved state, decides what
the launch makes as each of the two programs decides it (ROTATION_STAND_IN says which role it plays: the AMD
launcher's, or the one application's), says the records of that, writes into the game what a calibration
and a rotation leave there, plays pairs, and answers the commands a desktop writes to a run: the stitcher's
epoch, a seek, a pause, the preview's layers, a capture, a stop. A rotation's mask takes a moment in which
no pair is played, as the stitcher's worker's does. Told one fault, it does that one thing wrong: the cases'
own test (AmdRotationCaseTest.py) holds each case to refusing the fault named beside it.

As the desk (its role is `desk`) it takes the game's directory and the commands of
`//src/libs/program:live_rotation_desk`, one a line, and writes into the game's settings what the desktop's
calls write: an authorization, its commit, which retires the corners, its rollback, and an authorization
written beside whatever the stitcher is doing.

The two programs differ as the cases' table says (AmdRotationCases.ANSWERS). The launcher checks an epoch
against the game before its stitcher is given it, refuses one during a pause, one that is not the last of
its command, one a newer authorization superseded and one of another angle in a run that replays a
recording, holds one back until the run's first frame has its mask, refuses a seek while a turn is pending
in its own words, lets a mask finish behind a Stop, and makes the mask of a launch at another rotation under
a calibration it reserves. The application sets the epoch its command names, gives its stitcher back the
epoch it had and ends the run by name where the run replays a recording, refuses a seek while a turn is
pending in the application's words, ends a run that is stopped in a mask, and has its configurator drop a
saved output of another rotation, on the panorama's line too. It keeps a command that gives its stitcher an
epoch at its input, with the lines behind it, while a frame is on its way that still has its rink mask to
read from the game: the run's first, and the first of a changed output; and hands it on at the run's
deadline for an operation at the latest, with one line that says so.

ROTATION_STAND_IN is JSON: `role` (`launcher`, `one` or `desk`), `fault` (a name or null), `pace` (seconds
between two pairs), `mask` (seconds a rotation's mask takes), `mask_before_page` (an application whose
stitcher comes to a pair with a kept epoch before the first picture's page holds it: the mask is made while
that page's selection begins, and the page is announced behind it; no fault), and `input` (a file: a run
keeps there every line of its input).
"""

import json
import math
import os
from pathlib import Path
import queue
import re
import signal
import struct
import sys
import threading
import time
import uuid

import yaml

# The selector's page is the scoreboard stand-in's: one page server for both twins.
from AmdScoreboardStandIn import Page

SOLVE = ["input", "orientation", "features", "matching", "optimizer", "projection", "canvas"]
PNG = b"\x89PNG\r\n\x1a\n"
NO_CORNERS = "0,0,0,0,0,0,0,0"
RETIRED = "stitched_output_pending_scoreboard_polygon_invalidated"
KEPT_CORNERS = "stitched_output_pending_completed_scoreboard_polygon"
FRAME_NS = 16683333
TURNED_UNDER_A_REPLAY = ("The stitched output is not turned while a recording is replayed: its detections are of "
                         "the output it was recorded from")
ALIGNMENT = "the stand-in's alignment\n"
# The application's gate for an epoch's command (amd_sides/EpochGate.h): the line it says where the command
# has waited the run's deadline for an operation for a frame to read its rink mask; and the mask reader's
# error for a frame of the output the run was launched on that finds another output's mask saved, which ends
# the run.
KEPT_TO_THE_DEADLINE = ("The AMD application gives its stitcher an epoch that waited %d ms for a frame to read its "
                        "rink mask, at the operation's deadline (runtime.amd.operation_timeout_ms)")
MASK_OF_ANOTHER_OUTPUT = ("ERROR from dsfieldmask0: FAILED_PRECONDITION: Field mask does not match the current "
                          "stitched-output generation")
# The stitcher's line for a mask whose publication another authorization owns, as its worker says it; and the
# application's where a run that writes no archive is stopped and its stream's end does not come.
SUPERSEDED = "Field-mask publication superseded"
NO_END_OF_STREAM = "Display-only pipeline did not post EOS before shutdown; stopping without output finalization"
# The scoreboard's selector in a run that is turned: the launcher's words for an epoch while the corners are
# being chosen and for a request while the output is being turned; the selector's for a Save at a page
# that opened on another stitched output than the run is on, and for one at a page the game's scoreboard
# has changed under, as a rotation's commit changes it, which retires the corners; and the application's
# handler's for one command that holds the request beside another assignment.
CHOOSING = "the stitched output is not turned while the scoreboard's corners are being chosen"
BEING_TURNED = "playcropper0 scoreboard-reselect: the stitched output is being turned"
OUTPUT_CHANGED = "Stitched output changed while the scoreboard selector was open; reopen it on the current canvas"
BOARD_CHANGED = "The game scoreboard changed. Reopen the selector to review the current layout and corners."
NO_ROLLBACK = "runtime command failed: property has no rollback snapshot: playcropper0.scoreboard-reselect"
SUGGESTED = "Suggested scoreboard corners. Review or adjust them, then save."
RESELECT = "playcropper0 scoreboard-reselect=1"
# A run that reads the scoreboard through a layout: its reading's record, the cropper's lines when it drops
# its corners, when its reader begins to wait for a frame the stitcher left untoned at them and when it reads
# again, and the run's two lines when it hands the stitcher corners chosen at a page.
READING = "HSTREAM_SCOREBOARD_READING time-ns=%d home_score=-"
DROPPED_CORNERS = "Scoreboard overlay disabled by configured sentinel"
READER_WAITS = "Scoreboard readings wait for a frame the stitcher left untoned at their corners"
READER_RESUMES = "Scoreboard readings resume after %d frame%s the stitcher toned at their corners"
UNTONED = "hmstitcher: scoreboard corners to leave untoned: "
EPOCHS_OWN = "hmstitcher: scoreboard corners given as its output epoch's own: "
SHARED_GRAPH = "HSTREAM_HIGH_BIT_DEPTH mode=forced-on"


def say(text):
    sys.stdout.write(text + "\n")
    sys.stdout.flush()


def number(angle):
    """An angle as a stitched output's name and an epoch hold it: seventeen significant digits at most."""
    return "%.17g" % angle


def shortest(angle):
    """An angle as a sentence says it: the shortest text that reads back."""
    text = repr(float(angle))
    return text[:-2] if text.endswith(".0") else text


def output_name(angle):
    return "hstream-stitched-output-v1\nhugin-bytes:%d\n%spost-stitch-rotate-degrees:%s\noutput-size:2048x1024\n" % (
        len(ALIGNMENT), ALIGNMENT, number(angle))


def rotation_of(name):
    found = re.search(r"\npost-stitch-rotate-degrees:(\S+)\n", name or "")
    return float(found[1]) if found else None


def epoch_text(angle, authorization, corners=""):
    text = "%d:%s" % (len(authorization), authorization)
    if corners:
        text += "%d:%s" % (len(corners), corners)
    return text + number(angle)


def read_epoch(text):
    """An epoch's angle, authorization and corners, or nothing for a value that is none."""
    try:
        size, rest = text.split(":", 1)
        authorization, rest = rest[:int(size)], rest[int(size):]
        corners = ""
        if ":" in rest:
            size, rest = rest.split(":", 1)
            corners, rest = rest[:int(size)], rest[int(size):]
        return float(rest), authorization, corners
    except ValueError:
        return None


def six_digits(angle):
    """The angle a stitcher is given for a configured one: the float at six significant digits."""
    return float("%.6g" % struct.unpack("f", struct.pack("f", angle))[0])


def process_identity():
    return "%d:%d:the-stand-ins-boot" % (os.getpid(), int(time.time()))


def process_runs(identity):
    try:
        os.kill(int(str(identity).split(":")[0]), 0)
        return True
    except (OSError, ValueError):
        return False


class Saved:
    """A game's saved state as the stand-ins keep it."""

    def __init__(self, game):
        self.game = Path(game)
        self.state = self.game / "_hockeymon"
        self.config = self.state / "config.yaml"
        self.mask, self.still = self.state / "rink_mask_0.png", self.state / "s.png"
        self.identity = self.state / "stitching_generation_id"

    def read(self):
        return (yaml.safe_load(self.config.read_text()) or {}) if self.config.exists() else {}

    def write(self, saved):
        self.state.mkdir(parents=True, exist_ok=True)
        pending = self.config.with_name(".config-%d" % os.getpid())
        pending.write_text(yaml.safe_dump(saved, sort_keys=False))
        pending.replace(self.config)


# ---- The desk ----

def desk(arguments):
    saved = Saved(arguments[0])
    claim = saved.state / "game-operation.yaml"
    if arguments[1:] == ["--claim"]:
        token = uuid.uuid4().hex
        claim.write_text(yaml.safe_dump(dict(owner=token, revision=1, cancel_requested=False)))
        say("claimed " + token)
    issued = {}
    for line in sys.stdin:
        words = line.split()
        game = saved.read()
        rink = game.setdefault("rink", {})
        completed = rotation_of(rink.get("stitched_output_generation"))
        if words[:1] == ["authorize"] and len(words) == 3:
            angle, name = float(words[1]), words[2]
            if angle == completed and "stitched_output_pending_generation" not in rink:
                # Nothing has to be made: the desktop sends the epoch without an authorization.
                say("unauthorized epoch=" + epoch_text(angle, ""))
                continue
            before = {key: rink[key] for key in ("stitched_output_pending_generation",
                                                 "stitched_output_pending_authorization_id",
                                                 "stitched_output_pending_owner_process") if key in rink}
            rink["stitched_output_pending_generation"] = output_name(angle)
            rink["stitched_output_pending_authorization_id"] = name
            rink["stitched_output_pending_owner_process"] = process_identity()
            corners = (rink.get("scoreboard") or {}).get("perspective_polygon")
            changed = int(bool(corners) and angle != completed)
            issued[name] = dict(angle=angle, before=before)
            saved.write(game)
            say("authorized %s changed=%d epoch=%s" % (name, changed, epoch_text(angle, name, NO_CORNERS)))
        elif words[:1] == ["supersede"] and len(words) == 3:
            angle, name = float(words[1]), words[2]
            rink["stitched_output_pending_generation"] = output_name(angle)
            rink["stitched_output_pending_authorization_id"] = name
            rink["stitched_output_pending_owner_process"] = process_identity()
            issued[name] = dict(angle=angle, before={})
            saved.write(game)
            say("superseded %s epoch=%s" % (name, epoch_text(angle, name, NO_CORNERS)))
        elif words[:1] == ["commit"] and len(words) == 2 and words[1] in issued:
            # The backend took the rotation: the corners of the output the run leaves are retired, and kept
            # for a rollback and for the launch that settles an abandoned rotation.
            if rink.get("stitched_output_pending_authorization_id") == words[1]:
                corners = (rink.get("scoreboard") or {}).get("perspective_polygon")
                if corners and any(any(point) for point in corners):
                    rink[KEPT_CORNERS] = corners
                    rink.setdefault("scoreboard", {})["perspective_polygon"] = None
                    rink[RETIRED] = True
                    saved.write(game)
            say("committed " + words[1])
        elif words[:1] == ["rollback"] and len(words) == 2 and words[1] in issued:
            name = words[1]
            if rink.get("stitched_output_pending_authorization_id") != name:
                say("failed ABORTED: Live output authorization is no longer pending")
                continue
            for key in ("stitched_output_pending_generation", "stitched_output_pending_authorization_id",
                        "stitched_output_pending_owner_process"):
                rink.pop(key, None)
            before = issued[name]["before"]
            rink.update(before)
            if not before:
                if KEPT_CORNERS in rink:
                    rink.setdefault("scoreboard", {})["perspective_polygon"] = rink.pop(KEPT_CORNERS)
                rink.pop(RETIRED, None)
            saved.write(game)
            say("rolled-back %s restored=%s" % (name, before.get("stitched_output_pending_authorization_id", "none")))
        else:
            say("failed unknown command or authorization: " + line.strip())
    if claim.exists() and arguments[1:] == ["--claim"]:
        claim.unlink()
    return 0


# ---- The program ----

class Refused(Exception):
    def __init__(self, status, words):
        super().__init__(words)
        self.status, self.words = status, words


class Launch:
    def __init__(self, arguments, told):
        self.told = told
        self.fault = told.get("fault")
        self.application = told["role"] == "one"
        self.pace, self.mask_seconds = told.get("pace", 0.004), told.get("mask", 0.25)
        self.options, self.flags, self.values = {}, set(), {}
        index = 0
        while index < len(arguments):
            word = arguments[index]
            if word == "-g":
                index += 1
                self.values["game"] = arguments[index]
            elif word.startswith("--options="):
                for item in word[len("--options="):].split(","):
                    key, _, value = item.partition("=")
                    self.options[key] = value
            elif word.startswith("--") and "=" in word:
                key, _, value = word[2:].partition("=")
                self.values[key] = value
            elif word.startswith("-t="):
                self.values["time-limit"] = word[3:]
            elif word.startswith("--"):
                self.flags.add(word[2:])
            index += 1
        self.saved = Saved(Path(os.environ["HM_GAME_DIR"]) / self.values["game"])
        self.sinks = self.values.get("enable-sinks", "FAKE").split(",")
        self.panorama = "stitching-calibration-only" in self.flags
        # The launch replays a recording, whose frames are of the output the launch plays.
        self.replays = "require-telemetry-replay" in self.flags
        self.stop = None
        self.restarted = False
        signal.signal(signal.SIGTERM, self.terminated)
        signal.signal(signal.SIGINT, self.terminated)

    def terminated(self, number_, _):
        self.stop = 128 + number_

    # What the launch asks for.
    def angle(self, game):
        if "stitch-rotate-degrees" in self.values:
            # The option's number with six decimals, as both option tables write it into the settings.
            return float("%f" % float(self.values["stitch-rotate-degrees"]))
        for key in ("stitching.post_stitch_rotate_degrees", "pipeline.hmstitcher.post-stitch-rotate-degrees"):
            if key in self.options:
                return 0.0 if self.options[key] in ("null", "~") else float(self.options[key])
        return float((game.get("stitching") or {}).get("post_stitch_rotate_degrees") or 0)

    def mask_time(self):
        return self.options.get("stitching.rink_mask_frame_time", "-00:00:01")

    def refuse(self, launcher_words, application_words=None, launcher_status=1, code="FAILED_PRECONDITION"):
        """A refusal of the launch: the launcher's own words and status, or the application's start-up's."""
        if self.application:
            raise Refused(78, "The AMD application does not yet support %s (hm::application::StartUp)" % (
                application_words or "a launch the AMD launcher refuses: " + launcher_words))
        raise Refused(launcher_status, "hstream-cli: %s: %s" % (code, launcher_words))

    # What the game holds.
    def new_mask(self, angle):
        """The mask of an output: the same picture each time it is made for that output, as a mask made
        again from the frame a game kept is."""
        self.saved.mask.write_bytes(PNG + ("a mask of %s degrees\n" % number(angle)).encode())
        # The stitched still is the output's own picture: another for another rotation.
        if self.fault != "still_unturned" or not self.saved.still.exists():
            self.saved.still.write_bytes(PNG + ("a stitched still of %s degrees\n" % number(angle)).encode())

    def publish(self, game, angle):
        """A mask's publication: the output's name, the mask's frame, and nothing of an authorization left
        but the mark of corners it retired."""
        rink = game.setdefault("rink", {})
        rink["stitched_output_generation"] = output_name(angle)
        rink["stitched_output_persisted_rotation_degrees"] = angle
        rink["mask_frame"] = dict(selection=self.mask_time())
        for key in [key for key in rink if key.startswith("stitched_output_pending_") and key != RETIRED]:
            if key == KEPT_CORNERS and self.fault == "corners_kept":
                rink.setdefault("scoreboard", {})["perspective_polygon"] = rink[key]
            rink.pop(key)
        if self.fault == "no_retired_mark":
            rink.pop(RETIRED, None)
        self.new_mask(angle)

    def drop(self, game, angle):
        """A saved output of another rotation, dropped: its name, its mask's frame, its corners and its files;
        and the record of the rotation the next mask is made for."""
        rink = game.setdefault("rink", {})
        for key in ("stitched_output_generation", "stitched_output_persisted_rotation_degrees", "mask_frame", RETIRED):
            rink.pop(key, None)
        if self.fault != "corners_stay":
            rink.setdefault("scoreboard", {})["perspective_polygon"] = None
        game.setdefault("stitching", {})["generated_field_mask_post_stitch_rotate_degrees"] = angle
        if self.fault == "angle_saved":
            game["stitching"]["post_stitch_rotate_degrees"] = angle
        for stale in (self.saved.mask, self.saved.still):
            if stale.exists():
                stale.unlink()

    def wait(self, seconds):
        """A moment of a calibration's work, which a signal ends."""
        until = time.monotonic() + seconds
        while True:
            if self.stop:
                raise Refused(self.stop, "hstream-cli: CANCELLED: Stitching calibration cancelled")
            if time.monotonic() >= until:
                return
            time.sleep(0.005)

    def record(self, stage, status, message="working"):
        say("HSTREAM_CALIBRATION stage=%s status=%s message=%s" % (stage, status, message))
        self.wait(0.005)

    def restart(self):
        self.restarted = True
        self.record("calibration", "complete", "Stitching calibration complete")
        # The launcher says that its playback starts; the application does not.
        if self.application == (self.fault == "others_restart"):
            self.record("playback-restart", "started", "Starting playback")
        self.record("playback-restart", "complete", "Playback restarted")

    def mask_pass(self, game, angle):
        """A mask's pass of a launch: the record of the rotation the mask is made for is written before it."""
        game.setdefault("stitching", {})["generated_field_mask_post_stitch_rotate_degrees"] = angle
        self.saved.write(game)
        self.record("rink-mask", "started")
        self.wait(0.15)
        self.record("rink-mask", "complete", "done")
        self.publish(game, angle)
        # A state saved under an owner says the mask complete again, where a stopped launch left it pending.
        state = (game.get("hstream_ui") or {}).get("stitching_calibration") or {}
        if state.get("invalidation_id"):
            state["rink_mask_status"] = "complete"
            state.pop("artifacts_invalidated", None)
        self.saved.write(game)

    def prepare(self):
        """What the launch makes before it plays, and what it says of that."""
        angle = self.prepare_game()
        # The launcher reserves the completed calibration of a saved game before its stitched playback: its
        # reservation writes the game's settings again, and binds one setting where the game does not hold
        # it yet. The application leaves such a game's settings the bytes they were: its configurator writes
        # them again with the document it read, as at every playback.
        if self.panorama and not self.restarted and self.application == (self.fault == "panorama_binds"):
            game = self.saved.read()
            game.setdefault("stitching", {}).setdefault("auto_input_lens_frozen", True)
            if self.fault == "panorama_writes_more":
                game["stitching"]["blend_mode"] = "alpha"
            self.saved.write(game)
        # The launcher says the records of a calibration's end and of its playback for every stitched
        # playback, one that calibrated nothing included; the application says none for such a one.
        if self.panorama and not self.restarted and self.application == (self.fault == "stitched_restart_other"):
            self.restart()
        return angle

    def prepare_game(self):
        """What the launch makes before it plays: nothing, a calibration, or a mask alone; or a refusal."""
        game = self.saved.read()
        angle = self.angle(game)
        rink = game.setdefault("rink", {})
        stitching = game.setdefault("stitching", {})
        state = (game.get("hstream_ui") or {}).get("stitching_calibration") or {}
        # Whether the game's calibration is saved under an owner: the launcher's is, and a desktop's.
        owned = bool(state.get("invalidation_id"))
        # A rotation under one of the stitcher's own keys that is not the launch's.
        for key, value in self.options.items():
            if re.fullmatch(r"pipeline\.hmstitcher\.(properties|private-properties)\.(post[-_])?stitch[-_]rotate[-_]"
                            r"degrees", key) and float(value) != angle:
                self.refuse("Set the stitched output's rotation with stitching.post_stitch_rotate_degrees or "
                            "pipeline.hmstitcher.post-stitch-rotate-degrees: %s asks for another rotation, where "
                            "the AMD runners do not read it" % key, code="INVALID_ARGUMENT")
        # A desktop that ended in the middle of a rotation: the launch puts the corners back.
        if "stitched_output_pending_generation" in rink and self.fault != "abandoned_kept" and not process_runs(
                rink.get("stitched_output_pending_owner_process", "0")):
            if KEPT_CORNERS in rink:
                rink.setdefault("scoreboard", {})["perspective_polygon"] = rink[KEPT_CORNERS]
            for key in [key for key in rink if key.startswith("stitched_output_pending_")]:
                rink.pop(key)
            self.saved.write(game)
        new = not self.saved.identity.exists()
        forced = "force-reconfigure" in self.flags
        saved_angle = rotation_of(rink.get("stitched_output_generation"))
        record = stitching.get("generated_field_mask_post_stitch_rotate_degrees")
        makes_mask = not self.panorama
        # The launcher goes by the saved output's name; the application's configurator by its record first. A
        # faulty program goes by the other's rule.
        if self.application != (self.fault == "record_other_way"):
            turns = not new and (record != angle if record is not None else angle != 0) or (
                saved_angle is not None and saved_angle != angle)
        else:
            turns = saved_angle is not None and saved_angle != angle
        masks = makes_mask and not new and not turns and (
            not self.saved.mask.exists() or rink.get("mask_frame", {}).get("selection") != self.mask_time())
        # An angle that six digits do not hold: the launcher refuses where a mask would be made for it, the
        # application on every line.
        if six_digits(angle) != angle and self.fault != "digits_plays" and (
                self.application or (makes_mask and (new or forced or turns or masks))):
            self.refuse(
                "A rink mask is not made for a stitched output rotated by %s degrees: the NVIDIA application gives "
                "its stitcher an angle of six significant digits, %s for this one, and plays no other with any game. "
                "Set the rotation to %s degrees or another angle of six digits. Stitched playback without an ice "
                "mask plays this one" % (shortest(angle), shortest(six_digits(angle)), shortest(six_digits(angle))),
                "turning the stitched output by an angle of more than six digits: the launch's rotation is %s "
                "degrees, and the application's stitcher is given an angle of six significant digits, %s for this "
                "one, as NVIDIA's is: set the rotation to %s degrees or another angle of six digits" % (
                    shortest(angle), shortest(six_digits(angle)), shortest(six_digits(angle))))
        if turns and not forced:
            if "require-telemetry-replay" in self.flags:
                if self.fault == "refusal_writes":
                    self.drop(game, angle)
                    self.saved.write(game)
                self.refuse("Historical telemetry requires its original completed calibration",
                            "a replay the line requires of a launch that turns the stitched output",
                            code="INVALID_ARGUMENT")
            if self.options.get("stitching.rink_mask_input.max_raw_bytes") == "0":
                limits = "stitching.rink_mask_input requires positive byte limits"
                if not self.application and not stitching.get("auto_input_lens_frozen"):
                    # The launcher's reservation has written the one setting it binds, where the game did not
                    # hold it yet; its refusal behind the reservation says the calibration's failure record.
                    stitching["auto_input_lens_frozen"] = True
                    self.saved.write(game)
                if self.application == (self.fault == "reserved_other"):
                    say("HSTREAM_CALIBRATION stage=calibration status=failed message=INVALID_ARGUMENT: " + limits)
                self.refuse(limits,
                            "calibrating: the launch's options or overlay name stitching.rink_mask_input."
                            "max_raw_bytes", code="INVALID_ARGUMENT")
            unowned_refuses = not self.application
            if self.fault == "unowned_other":
                unowned_refuses = not unowned_refuses
            if makes_mask and not owned and unowned_refuses:
                self.refuse(
                    "This launch's stitched output is rotated by %s degrees, and the game's rink mask was saved for "
                    "one rotated by %s. The mask is made again only for a game that records its completed "
                    "calibration: play this one at %s degrees, or calibrate it again with --force-reconfigure "
                    "(Clean Stitching in the desktop)" % (
                        shortest(angle), shortest(saved_angle or 0), shortest(saved_angle or 0)))
        # A replay that plays names its recording, which lies in the game.
        if self.replays and not (self.saved.game / self.options.get("telemetry.reuse.database", "none")).is_file():
            self.refuse("Historical telemetry database %s is not in the game" % self.options.get(
                "telemetry.reuse.database"), code="NOT_FOUND")
        if new or forced:
            for stage in SOLVE:
                self.record(stage, "started")
                self.record(stage, "complete", "done")
            if not (forced and self.fault == "forced_keeps_maps"):
                self.saved.state.mkdir(parents=True, exist_ok=True)
                self.saved.identity.write_text(uuid.uuid4().hex)
            if not self.application:
                calibration = game.setdefault("hstream_ui", {}).setdefault("stitching_calibration", {})
                calibration.update(status="complete", rink_mask_status="complete",
                                   invalidation_id=state.get("invalidation_id") or str(uuid.uuid4()))
            stitching["generated_field_mask_post_stitch_rotate_degrees"] = angle
            # A calibrated game's settings have the scoreboard's corners, chosen or not.
            rink.setdefault("scoreboard", {}).setdefault("perspective_polygon", None)
            if makes_mask:
                self.mask_pass(game, angle)
            else:
                self.saved.write(game)
            self.restart()
        elif turns:
            leaves = not self.application
            if self.fault == "panorama_other":
                leaves = not leaves
            if not makes_mask and leaves:
                # The launcher's stitched playback at another rotation leaves the game as it is.
                return angle
            if not self.application and makes_mask:
                say("hstream-cli: This launch's stitched output is rotated by %s degrees and the game's rink mask "
                    "was made for %s: making the mask again." % (shortest(angle), shortest(saved_angle)))
                if self.fault != "stop_not_pending":
                    game.setdefault("hstream_ui", {}).setdefault("stitching_calibration", {})[
                        "rink_mask_status"] = "pending"
            elif self.application and saved_angle is not None and saved_angle != angle and record == angle:
                say("Dropping the saved rink mask: it is of another rotation of the stitched output than this "
                    "launch's")
            # A state saved under an owner: the application's configurator marks the mask pending before the
            # mask's pass too, with the artifacts it dropped; a game that saves no state gets none.
            marks = self.application and makes_mask and owned
            if self.fault == "owned_stop_complete":
                marks = False
            if marks:
                game["hstream_ui"]["stitching_calibration"].update(rink_mask_status="pending",
                                                                    artifacts_invalidated=True)
            if self.application and makes_mask and self.fault == "state_written" and not owned:
                game.setdefault("hstream_ui", {})["stitching_calibration"] = dict(
                    status="complete", rink_mask_status="pending")
            if self.fault != "stopped_keeps_mask":
                self.drop(game, angle)
            self.saved.write(game)
            if makes_mask:
                if self.fault == "maps_replaced":
                    self.saved.identity.write_text(uuid.uuid4().hex)
                self.record("rink-mask", "started")
                self.wait(0.15)
                self.record("rink-mask", "complete", "done")
                self.publish(game, angle)
                if not self.application:
                    game["hstream_ui"]["stitching_calibration"]["rink_mask_status"] = "complete"
                elif marks:
                    game["hstream_ui"]["stitching_calibration"]["rink_mask_status"] = "complete"
                    game["hstream_ui"]["stitching_calibration"].pop("artifacts_invalidated")
                if owned and self.fault == "owned_state_lost":
                    game["hstream_ui"]["stitching_calibration"]["invalidation_id"] = str(uuid.uuid4())
                self.saved.write(game)
                self.restart()
        elif masks:
            self.mask_pass(game, angle)
            self.restart()
        elif self.fault == "again_calibrates":
            self.record("rink-mask", "started")
            self.record("rink-mask", "complete", "done")
        return angle

    def run(self):
        try:
            angle = self.prepare()
        except Refused as refused:
            say(refused.words)
            return refused.status
        return Playback(self, angle).play()


class Playback:
    """A run that plays pairs and answers its desktop."""

    def __init__(self, launch, angle):
        self.launch, self.fault, self.application = launch, launch.fault, launch.application
        self.saved = launch.saved
        self.launch_angle = angle
        # The output the run is on: its angle and the authorization it was turned under.
        self.angle, self.authorization = angle, ""
        # The epoch the stitcher was given last, and the mask that is being made: for which epoch, and when
        # it is finished.
        self.given, self.job, self.begun, self.finishes = None, None, False, 0.0
        # Whether the stitcher drops the pairs it is given, and the epoch whose publication was refused: it
        # drops until another epoch than that one reaches it.
        self.dropping, self.refused = False, None
        # The words the run ends with by name, where it does.
        self.failed = None
        self.paused = False
        # The pairs that are under way in the application's graph when a pause is acknowledged: where
        # Program's picture has no output they come out during the pause, the ones past the stitcher at once
        # and the ones behind its worker behind a mask that is being made.
        self.past, self.under_way = 0, 0
        self.frames, self.pair, self.dropped = 0, 0, 0
        self.times, self.geometries, self.order = [], [], []
        self.rink_layer = False
        self.masks = 0
        # Whether the mask that is being made stands until the cases say it may end (their two marks).
        self.stands = False
        # The scoreboard's selector: the page that is open and the output it opened on, a request that waits
        # for the next pair, and whether the first picture of a game without corners still owes its page: the
        # overlay on, somebody to ask, and no corners.
        self.page, self.page_output, self.requested, self.requested_at = None, None, False, 0.0
        # The board each picture shows, for an archive's text: the corners in force and the output they are of,
        # or none. Corners saved at a page are drawn from the picture the cropper held: the next one.
        self.boards, self.saved_at = [], 0
        # A reader: the launch reads the board through a layout and logs its readings. The stitcher tones the
        # panorama where the launch's exposure is above nought, and leaves the corners it was given untoned:
        # the launch's, for the launch's output, and none under a turned output's epoch until it is handed the
        # ones chosen there. The pairs stitched before a hand-over are still on their way to the cropper.
        self.reads = (bool(launch.options.get("rink.scoreboard.readings.layout")) and
                      launch.options.get("rink.scoreboard.readings.log") == "true" and not launch.panorama)
        self.tones = float(launch.options.get("video_out.tone.exposure", "0")) > 0
        self.untoned, self.on_the_way = self.corners(), 0
        self.waiting, self.passed, self.drop_owed, self.applies = False, 0, False, False
        # The corners the last page saved, and whether a page has been answered.
        self.chosen, self.closed_a_page = None, False
        self.overlay = (launch.options.get("pipeline.hmplaycropper.show-scoreboard") == "1" and
                        not launch.panorama)
        unattended = os.environ.get("HM_NO_SCOREBOARD") == "1" or os.environ.get("HSTREAM_PROGRAM_BATCH") == "1"
        self.first_page = (launch.options.get("pipeline.hmplaycropper.show-scoreboard") == "1" and
                           not launch.panorama and not unattended and self.corners() is None)
        self.snapshot = self.saved.state / "s.png"
        # A case that writes into the run's input at `ready` says so: the first picture's page waits for that
        # line, however late this reader has it.
        self.awaits_input = os.environ.get("ROTATION_INPUT_AT_READY") == "1"
        self.heard = threading.Event()
        self.commands = queue.Queue()
        # The line that stands first in the run's input, where it is kept, and since when: the application
        # keeps a command that gives its stitcher an epoch, and the lines behind it, until the mask's reader
        # holds the mask of the output the run is on. `read_output` is the angle of the last picture that
        # reached the reader: none before the run's first.
        self.head, self.kept_since, self.read_output = [], None, None
        # The run's first frame was inside the stitcher when its epoch came, and is played on the launch's
        # output ahead of the turn; and a frame of that output that finds the turned output's mask saved, at
        # a reader that stands behind the stitched archive's queue, which ends the run.
        self.first_owed, self.reader_fails = False, False
        # `mask_before_page` (a program that is told so, and no fault): the output the first picture's
        # selection began on, while the page it opens is still to be announced.
        self.selecting = None
        threading.Thread(target=self.read, daemon=True).start()
        limit = float(launch.values.get("time-limit", "0.25"))
        self.limit = max(1, int(math.ceil(limit * 60)))
        self.timeout = float(launch.options.get("runtime.amd.operation_timeout_ms", "30000")) / 1000
        self.slow = float(os.environ.get("HM_TEST_FIELD_MASK_PRE_DECODE_DELAY_MS", "0")) / 1000
        self.began = time.monotonic()
        self.geometry(angle, "")

    def read(self):
        for line in sys.stdin:
            if self.launch.told.get("input"):
                with open(self.launch.told["input"], "a") as heard:
                    heard.write(line)
            self.commands.put(line.rstrip("\n"))
            self.heard.set()
        self.commands.put(None)
        self.heard.set()

    # The scoreboard's selector.
    def corners(self):
        return (self.saved.read().get("rink", {}).get("scoreboard") or {}).get("perspective_polygon")

    def choosing(self):
        """Whether the corners are being chosen: a page is open, a request waits for its picture, or the
        first picture of a game without corners has not left the cropper."""
        return self.page is not None or self.requested or self.first_page

    def draft(self):
        corners = self.corners()
        points = yaml.safe_load(corners) if isinstance(corners, str) else corners or []
        message = "Review the corners, then save the selection."
        if not points and self.launch.told.get("proposes"):
            # The selector proposes corners for a game that has none, where its model is there.
            points, message = [[60, 30], [260, 30], [260, 110], [60, 110]], SUGGESTED
        if not corners and self.fault == "draft_of_old_output":
            # A faulty selector starts from the corners the launcher's own test writes, which a turn retired.
            points = [[100, 100], [300, 100], [300, 180], [100, 180]]
        return dict(message=message, points=points)

    def take(self, points):
        """The page's Save: the selector saves corners for the game's scoreboard and the stitched output its
        page opened on. It refuses, each in its sentence, where the game's corners are no more the ones the
        page opened on, as behind a rotation's commit, and where the run has been turned since."""
        self.save_refusal = None
        if self.fault != "save_taken_turned":
            if self.corners() != self.page_corners:
                self.save_refusal = BOARD_CHANGED
            elif (self.angle, self.authorization) != self.page_output:
                self.save_refusal = OUTPUT_CHANGED
        if self.save_refusal and self.fault == "save_refused_otherwise":
            # A faulty selector refuses the Save in another sentence.
            self.save_refusal = OUTPUT_CHANGED if self.save_refusal == BOARD_CHANGED else BOARD_CHANGED
        if self.save_refusal:
            return False
        game = self.saved.read()
        game.setdefault("rink", {}).setdefault("scoreboard", {})["perspective_polygon"] = points
        self.saved.write(game)
        self.chosen = points
        return True

    def declined(self):
        pass

    def hand_over(self):
        """The corners chosen at a page, handed to a stitcher that leaves the board untoned: as corners, and
        where the run's output was turned under an authorization, whose epoch carries corners of its own, with
        that epoch again. Each program says its two lines in its own order. The pairs stitched before are
        toned at those corners."""
        if not (self.reads and self.tones):
            return
        corners = self.chosen
        text = ",".join("%f" % value for point in corners for value in point)
        lines = [UNTONED + text] + ([EPOCHS_OWN + text] if self.authorization else [])
        if self.application != (self.fault == "handed_other_order"):
            lines.reverse()
        for line in lines * (2 if self.fault == "handed_twice" else 1):
            say(line)
        if self.fault != "never_handed":
            self.untoned = corners
        self.on_the_way = 0 if self.fault == "no_wait" else 3
        # The cropper takes the corners once more from the first frame whose epoch names them.
        self.applies = bool(self.authorization) and self.fault != "never_applied"

    def keep_board(self):
        """A pause under the layout's variable keeps the board the reader samples: the stitched picture inside
        the cropper's corners, as its levels; raised by the exposure's gain where the stitcher toned it."""
        directory, corners = os.environ.get("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR"), self.corners()
        if not directory or not self.reads or corners is None:
            return
        toned = self.tones and not (self.untoned == corners and self.on_the_way == 0)
        if self.fault == "board_toned":
            toned = self.tones
        gain = 2 ** 0.65 if toned else 1.0
        levels = [min(255, int(value * gain)) for value in (40, 80, 120, 160, 100, 90, 140, 60)]
        Path(directory, "frame.json").write_text(json.dumps(dict(source="stitched", width=4, height=2)))
        Path(directory, "frame.png").write_text(json.dumps(levels))

    def read_board(self):
        """What the cropper's reader makes of the picture it was just handed: a reading, where the stitcher
        left the reader's corners untoned on it or tones nothing; else it waits, and says so once."""
        corners = self.corners()
        if self.drop_owed:
            # The turned output's first picture: the cropper drops the corners of the output the run left.
            self.drop_owed = False
            say(DROPPED_CORNERS)
        if not self.reads:
            return
        if corners is None:
            if self.fault == "reads_unchosen" and self.authorization:
                say(READING % (self.pair * FRAME_NS))
            return
        readable = not self.tones or (self.untoned == corners and self.on_the_way == 0)
        if self.on_the_way:
            self.on_the_way -= 1
        if not readable:
            if not self.waiting:
                self.waiting, self.passed = True, 0
                say(READER_WAITS)
            self.passed += 1
            return
        if self.applies:
            self.applies = False
            say("Loaded scoreboard perspective polygon")
        if self.waiting:
            self.waiting = False
            say(READER_RESUMES % (self.passed, "" if self.passed == 1 else "s"))
        say(READING % (self.pair * FRAME_NS))

    def open_page(self):
        self.requested = self.first_page = False
        # The picture the cropper asks over has been through the mask's reader.
        self.read_output = self.angle
        self.page_output = (self.angle, self.authorization)
        self.page_corners = self.corners()
        # The selector shows the snapshot it began on, whatever becomes of the game's under its page; and a
        # mask the stitcher's worker was making when the page opened is finished under it.
        self.page_picture = self.snapshot.read_bytes() if self.snapshot.exists() else None
        self.page_job = self.job is not None and self.begun
        self.page = Page(self)
        sys.stderr.write("Scoreboard corners are not configured. Open this private, expiring URL:\n"
                         "  %s/?token=%s\n" % (self.page.origin, self.page.token))
        sys.stderr.flush()

    # A faulty program that writes, with the mask it makes behind a Save its selector refused, the record of
    # the rotation that mask was made for.
    records_mask = False
    # Whether the run's selector refused a Save: a faulty program's archive is then not the run's.
    refused_a_save = False

    def close_page(self):
        """The page's answer. A Save the selector refused because the game changed under its page is a
        selection that was not made: the run says so with the selector's sentence and goes on as behind a
        Cancel. A faulty program's cropper fails with that sentence, which ends its run: its status."""
        answer, page, self.page = self.page.answer, self.page, None
        page.close()
        self.closed_a_page = True
        refusal = getattr(self, "save_refusal", None) or OUTPUT_CHANGED
        if (answer == ("refused",) and self.fault == "refusal_ends_run") or (
                answer == ("cancel",) and self.fault == "cancel_ends"):
            say("ERROR from playcropper0: " + refusal)
            if self.job is not None:
                # On its way out the run makes and publishes the mask of the epoch its stitcher was given.
                self.begin_job()
                time.sleep(max(0.0, self.finishes - time.monotonic()))
                self.finish_job()
            self.cut_archives_short()
            return 13
        if answer == ("refused",):
            self.refused_a_save = True
            if self.fault == "refused_mask_first" and self.job is not None:
                # A faulty program makes the turned output's mask ahead of what it says of the refusal.
                self.begin_job()
                time.sleep(max(0.0, self.finishes - time.monotonic()))
                self.finish_job()
            if self.fault == "refusal_says_failure":
                # A faulty program's cropper says its failure with the selector's sentence, and plays on.
                say("ERROR from playcropper0: " + refusal)
            if self.fault == "refusal_cancel_first":
                # A faulty program says that it keeps its selection ahead of why.
                say("Scoreboard selection cancelled; keeping previous selection")
            if self.fault != "refusal_unsaid":
                say("Scoreboard selection not saved: " + refusal)
            if self.fault != "refusal_cancel_first":
                say("Scoreboard selection cancelled; keeping previous selection")
            self.records_mask = self.fault == "refused_end_records"
            return None
        if answer == ("save",):
            say("Loaded scoreboard perspective polygon from config reload")
            # The corners are reported for the stitched output the run is on, with every line of its name.
            named = output_name(self.launch_angle if self.fault == "committed_other_output" else self.angle)
            say("HSTREAM_SCOREBOARD_SELECTION status=committed generation=" + named)
            self.saved_at = self.frames + (5 if self.fault == "board_late" else 0)
            self.hand_over()
        else:
            say("Scoreboard selection cancelled; keeping previous selection")
        return None

    def geometry(self, angle, authorization):
        revision = output_name(angle) + ":" + authorization
        if not self.geometries or self.geometries[-1][1] != revision:
            mask = self.saved.mask.read_bytes().hex() if self.saved.mask.exists() else "none"
            self.geometries.append([len(self.geometries) + 1, revision, mask])

    # The pending turn.
    def pending(self):
        return self.job is not None or self.dropping

    def first_frame_at(self):
        """When the run's first frame has its mask: its load is made slow inside the stitcher and at the
        mask's reader."""
        return self.began + 2 * self.slow

    def give(self, text):
        """The stitcher is given an epoch: nothing to make for the output it is on, a mask for another."""
        angle, authorization, _ = read_epoch(text)
        self.given = (angle, authorization)
        if (angle, authorization) == (self.angle, self.authorization):
            return
        if self.launch.panorama or (angle == self.angle and not authorization):
            # Stitched playback binds nothing to its output, and the angle the output has, sent again without
            # an authorization, makes nothing: the next frame names it.
            if self.launch.panorama and self.fault == "panorama_masks":
                say("Rink-mask inference/publication: elapsed-ms=250 status=OK")
            if self.launch.panorama and self.fault == "panorama_retires":
                game = self.saved.read()
                for key in [key for key in game.get("rink", {}) if key.startswith("stitched_output_pending_")]:
                    game["rink"].pop(key)
                self.saved.write(game)
            if not self.launch.panorama and self.fault == "tones_under_same":
                # A stitcher that was never given the chosen corners tones the board under the output's own
                # angle, whose epoch names none.
                self.untoned = None
            self.angle, self.authorization = angle, authorization
            self.geometry(angle, authorization)
            return
        if self.application and authorization and self.first_page and self.page is None and self.selecting is None:
            # An application's stitcher that is given an epoch ahead of the run's first picture, which only
            # one without its gate is: the turned output's epoch carries corners of its own, none, and the
            # cropper takes them for a board that is switched off, so the first picture's page, which the
            # launch owed, is asked of nobody. With the gate the epoch's command is kept until that picture
            # has reached the cropper: its page is open by then, or its selection has begun.
            self.first_page = False
        if self.job is None and not self.dropping:
            self.start_job()

    def start_job(self):
        """A mask is to be made for the epoch the stitcher was given last: its worker begins at the next pair."""
        self.job = self.given
        self.dropping = False
        self.begun = False

    def begin_job(self):
        """The stitcher's worker comes to the pair behind the epoch: it reads the stitched frame back, and the
        model's seconds are ahead of it."""
        if self.begun:
            return
        self.begun = True
        self.finishes = time.monotonic() + self.launch.mask_seconds
        if self.launch.mask_time() != "auto" or self.fault == "auto_reloads":
            say("HSTREAM_TIMING scope=calibration step=mask-reload ms=3")
        say("HSTREAM_TIMING scope=calibration step=mask-readback ms=2")
        if self.fault == "calibration_announced":
            say("HSTREAM_CALIBRATION stage=rink-mask status=started message=working")

    def finish_job(self):
        """The worker comes to its mask's publication: refused where a newer authorization superseded it."""
        angle, authorization = self.job
        game = self.saved.read()
        rink = game.setdefault("rink", {})
        self.job = None
        if authorization and rink.get("stitched_output_pending_authorization_id") != authorization:
            if self.fault == "taken_back_infers":
                # A faulty stitcher runs the model before it asks whose publication it is.
                say("HSTREAM_TIMING scope=calibration step=rink-infer ms=%d" % int(self.launch.mask_seconds * 1000))
            say(SUPERSEDED)
            # The stitcher drops the pairs it is given until a newer epoch reaches it.
            self.dropping, self.refused = True, (angle, authorization)
            if self.given != self.refused:
                self.drop_pairs()
                self.start_job()
            return
        self.launch.publish(game, angle)
        # A turned output's epoch carries corners of its own, none: the stitcher tones that output whole, and
        # the cropper drops its corners at that output's first picture.
        if (angle, authorization) != (self.angle, self.authorization) and authorization:
            self.drop_owed = self.reads or self.overlay
            self.untoned = None
        if self.fault == "rotation_saved":
            game.setdefault("stitching", {})["post_stitch_rotate_degrees"] = angle
        if self.records_mask:
            # Its next launch at that rotation plays the mask and makes none.
            game.setdefault("stitching", {})["generated_field_mask_post_stitch_rotate_degrees"] = angle
        self.saved.write(game)
        self.masks += 1
        say("HSTREAM_TIMING scope=calibration step=rink-infer ms=%d" % int(self.launch.mask_seconds * 1000))
        if not (self.fault == "one_mask" and self.masks > 1):
            say("Rink-mask inference/publication: elapsed-ms=%d status=OK" % int(self.launch.mask_seconds * 1000))
        self.angle, self.authorization = angle, authorization
        self.geometry(angle, authorization)
        if self.rink_layer and self.fault != "rink_not_followed":
            say("HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=%s status=loaded" % self.saved.mask)
        if self.given != (angle, authorization):
            self.start_job()

    def committed_under_the_page(self):
        """Whether the faulty mask that is made under an open page is published now: once the desk has
        committed the rotation, which retires the game's corners. A publication ahead of that commit would
        retire the authorization first, the commit would then retire no corners, and a case would refuse
        this fault for the corners it finds and not for the mask under the page: which of the two it said
        went by how soon the desk answered. A rotation nobody commits is published ten seconds behind its
        mask's own time."""
        if (self.saved.read().get("rink") or {}).get(RETIRED):
            return True
        return time.monotonic() >= self.finishes + 10

    def drop_pairs(self, count=3):
        self.pair += count
        if self.fault != "drop_uncounted":
            self.dropped += count

    # The application's gate for an epoch's command.
    @staticmethod
    def gives_an_epoch(line):
        return line.startswith(("@set-properties ", "@set-property ")) and "hmstitcher0 stitched-output-epoch=" in line

    def unread(self):
        """Whether a frame is on its way that still has its rink mask to read from the game: the run's first,
        and the first of a changed output. A turn whose mask is still being made, or was superseded, is not
        waited for; stitched playback reads no mask, and a run that replays a recording ends where its epoch
        is set."""
        if self.launch.panorama or self.launch.replays or self.job is not None or self.dropping:
            return False
        return self.read_output != self.angle

    def next_command(self):
        """The line of the run's input that is acted on next; queue.Empty where none is yet. The application
        keeps a line that gives its stitcher an epoch while a frame has its mask to read, and the lines
        behind it with it, and hands it on at the run's deadline for an operation with its one line."""
        if not self.head:
            self.head.append(self.commands.get_nowait())
        line = self.head[0]
        if (self.application and line is not None and self.gives_an_epoch(line) and self.fault == "epoch_at_once"
                and self.unread() and "ENCODE_STITCHED_FILE" in self.launch.sinks):
            # A faulty application has no gate: its stitcher is given the epoch while the run's first frame
            # is on its way through the stitched archive's queue, and that frame finds the turned output's
            # mask saved. Without that queue the worker carries the frame itself, and the run is turned
            # ahead of its first pair, as a run was before the gate where its command came ahead of that
            # pair.
            self.reader_fails = True
        if (self.application and line is not None and self.gives_an_epoch(line) and self.fault == "answer_at_once"
                and self.unread()):
            # A faulty application has no gate either, in a run whose first frame comes to the game's
            # artifacts ahead of the stitcher's worker: the frame reads its own mask, the run turns behind
            # it, and nothing but the answer's time says that the epoch did not wait.
            self.first_owed = self.frames == 0
        if (self.application and line is not None and self.gives_an_epoch(line) and
                self.fault not in ("epoch_at_once", "answer_at_once")):
            if self.unread():
                now = time.monotonic()
                if self.kept_since is None:
                    self.kept_since = now
                if now - self.kept_since < self.timeout:
                    raise queue.Empty
                if self.fault != "deadline_unsaid":
                    sys.stderr.write(KEPT_TO_THE_DEADLINE % int((now - self.kept_since) * 1000) + "\n")
                    sys.stderr.flush()
                # Handed on with the frame unread: it is played on the launch's output where the stitcher's
                # worker carries it to the reader itself, and finds the turned output's mask where the
                # stitched archive's queue stands between the two.
                if "ENCODE_STITCHED_FILE" in self.launch.sinks:
                    self.reader_fails = True
                else:
                    self.first_owed = self.frames == 0
            self.kept_since = None
        return self.head.pop()

    # The commands.
    def refuse_epoch(self, words):
        say("runtime command failed: hmstitcher0 stitched-output-epoch: " + words)

    def admit(self, text):
        """The launcher's check of an epoch against the game before its stitcher is given it. True where the
        epoch was admitted."""
        angle, authorization, _ = read_epoch(text)
        if self.paused:
            self.refuse_epoch("the stitched output is not turned while the run is paused")
            return False
        if self.choosing() and self.fault != "epoch_under_page":
            # The page shows one stitched output and saves corners for that output alone.
            self.refuse_epoch(CHOOSING)
            return False
        if self.launch.replays and angle != self.launch_angle and self.fault != "replay_turned":
            # A run that replays a recording produces the recording's output and no other.
            self.refuse_epoch(TURNED_UNDER_A_REPLAY)
            if self.fault == "replay_ends":
                self.failed = TURNED_UNDER_A_REPLAY
            return False
        game = self.saved.read()
        pending = game.get("rink", {}).get("stitched_output_pending_authorization_id")
        if authorization and pending != authorization and self.fault != "stale_taken":
            self.refuse_epoch("ABORTED: Live output epoch authorization was superseded")
            return False
        # An epoch waits until the run's first frame has its mask.
        waited = 0.0
        if self.fault != "no_gate":
            asked = time.monotonic()
            while time.monotonic() < self.first_frame_at():
                if self.launch.stop:
                    self.refuse_epoch("the Program graph has stopped")
                    return False
                if time.monotonic() - asked > self.timeout:
                    self.refuse_epoch("the frames before it did not reach the rink mask's reader in time")
                    return False
                time.sleep(0.01)
            waited = time.monotonic() - asked
            # The frame the epoch waited for is played on the launch's output ahead of the turn.
            self.first_owed = waited > 0 and self.frames == 0
        if self.fault != "admitted_missing":
            say("HSTREAM_AMD_ROTATION status=admitted degrees=%g authorization=%s checked-ms=3 waited-ms=%d" % (
                angle, authorization or "none", int(waited * 1000)))
        return True

    def set_properties(self, command):
        assignments = [part.strip() for part in command.split(" ", 1)[1].split(";") if part.strip()]
        epochs = [index for index, part in enumerate(assignments)
                  if part.startswith("hmstitcher0 stitched-output-epoch=")]
        # An assignment that cannot be applied fails its whole command.
        for part in assignments:
            element, _, value = part.partition("=")
            if element.endswith(" exposure"):
                try:
                    float(value)
                except ValueError:
                    say("runtime command failed: %s: not a number: %s" % (element, value))
                    if self.fault == "unusable_applied":
                        say("runtime property " + part)
                    return
        asks = RESELECT in assignments
        if self.application and asks and len(assignments) > 1 and self.fault != "request_in_batch":
            # The application's handler takes each property's value first, for the rollback of a command of
            # more than one assignment, and nothing reads the request back: the command applies nothing.
            say(NO_ROLLBACK)
            return
        for part in assignments:
            if part.startswith("hmstitcher0 exposure="):
                # The running stitcher's exposure: above nought it tones the panorama.
                self.tones = float(part.partition("=")[2]) > 0
        if self.application and epochs and self.closed_a_page and self.fault == "refuses_behind_page":
            # A faulty application refuses the first epoch behind an answered page.
            self.closed_a_page = False
            self.refuse_epoch(CHOOSING)
            return
        if asks and not self.application and (epochs or self.pending()) and self.fault != "request_in_turn":
            # The launcher takes no request for the selector in a command that turns the output, and none
            # while the output is being turned: the command applies nothing.
            if epochs:
                self.refuse_epoch(CHOOSING)
            else:
                say("runtime command failed: " + BEING_TURNED)
            return
        if self.application and epochs and (self.choosing() or asks) and self.fault == "epoch_refused_choosing":
            # A faulty application refuses an epoch while the corners are being chosen.
            self.refuse_epoch(CHOOSING)
            return
        if not self.application and epochs:
            if epochs[-1] != len(assignments) - 1:
                self.refuse_epoch("the stitched output is not turned unless its epoch is the last of its command")
                if self.fault == "batch_partly":
                    say("runtime property " + assignments[-1])
                return
            if not self.admit(assignments[epochs[-1]].partition("=")[2]):
                return
        for part in assignments:
            if part.startswith("hmstitcher0 stitched-output-epoch="):
                text = part.partition("=")[2]
                if self.fault == "newer_waits" and self.job is not None:
                    self.begin_job()
                    while time.monotonic() < self.finishes:
                        time.sleep(0.01)
                    self.finish_job_and_say(part)
                    continue
                if (self.application and self.launch.replays and read_epoch(text)[0] != self.launch_angle
                        and self.fault != "replay_turned"):
                    # The application's run replays a recording: its stitcher is given the epoch and, before
                    # that set returns, the epoch it had. The command is answered, no mask is begun, and the
                    # run ends by name.
                    if self.fault == "replay_publishes":
                        game = self.saved.read()
                        self.launch.publish(game, read_epoch(text)[0])
                        self.saved.write(game)
                    say("runtime property " + part)
                    if self.fault != "replay_plays_on":
                        self.failed = TURNED_UNDER_A_REPLAY
                    continue
                self.give(text)
                if self.application and self.fault == "admitted_said":
                    say("HSTREAM_AMD_ROTATION status=admitted degrees=1 authorization=none checked-ms=1 waited-ms=0")
            if part == RESELECT:
                # The cropper asks at its next picture, which is a moment away: a command that was written
                # with the request is read ahead of the page. A second request is the page that is open.
                self.requested, self.requested_at = self.page is None, time.monotonic()
            say("runtime property " + part)

    def finish_job_and_say(self, part):
        self.given = read_epoch(part.partition("=")[2])[:2]
        self.finish_job()
        say("runtime property " + part)

    def seek(self, command):
        _, position, generation = command.split()
        taken = self.fault == "seek_taken_pending"
        if self.pending() and not taken:
            if self.application:
                sys.stderr.write("A seek is not taken while the stitched output is being turned: the turned "
                                 "output's first frame has not left the stitcher\n")
                sys.stderr.flush()
                say("HSTREAM_SEEK status=rejected generation=%s reason=nonlocal-output-active" % generation)
            else:
                say("HSTREAM_SEEK status=failed generation=%s reason=rotation-pending" % generation)
            return
        # The recorded camera: a recording that is published in the game, of the output its program holds it
        # to: the launcher the output the run is on, the application the launch's own.
        game = self.saved.game
        published = game / (game.name + "_telemetry-1.db")
        if published.exists():
            recorded = json.loads(published.read_text())["launch_angle"]
            holds = self.launch_angle if self.application else self.angle
            if self.fault == "recording_other":
                holds = self.angle if self.application else self.launch_angle
            if recorded == holds:
                say("HSTREAM_SEEK_TRACKER source=recording database=%s origin=recorded elapsed_ms=3" % published)
            else:
                say("HSTREAM_SEEK_TRACKER skipped=%s reason=it was recorded from another stitched output" % published)
                say("HSTREAM_SEEK_TRACKER source=last-position")
        if self.fault == "seek_forgets_dropped":
            self.dropped = 0
        say("HSTREAM_SEEK status=ok generation=%s position_ns=%s" % (generation, position))

    def command(self, line):
        """One command of the desktop's. True where it stops the run."""
        if line.startswith("#"):
            # The cases' two marks around a mask (AmdRotationCases.py, mask_stands), and no command of the
            # desktop's: a mask that something has to land in stands until the case says that it may end.
            # A mask's own seconds are short here, and a command that is late behind them is a pace of the
            # host's, not a fault of a program's.
            if line == "#mask-stands" and self.fault != "mask_ends_early":
                self.stands = True
            elif line == "#mask-may-end":
                self.stands = False
            return False
        if self.fault == "mask_ends_early" and self.job is not None:
            # The mask ends by itself before the next command is answered.
            self.begin_job()
            self.finish_job()
        if line == "q":
            return True
        if line.startswith(("@set-properties ", "@set-property ")):
            self.set_properties(line)
        elif line.startswith("@seek "):
            self.seek(line)
        elif line.startswith("@process-pause "):
            if self.fault == "pause_waits_for_mask" and self.job is not None:
                self.begin_job()
                while time.monotonic() < self.finishes:
                    time.sleep(0.01)
                self.finish_job()
            self.paused = True
            self.keep_board()
            settles = not self.application
            if self.fault == "pause_unsettled":
                settles = not settles
            if not settles and self.launch.sinks == ["FAKE"]:
                self.past, self.under_way = 1, 3
            say("HSTREAM_PROCESS_PAUSE status=prepared generation=" + line.split()[1])
        elif line.startswith("@process-resume "):
            self.paused = False
            self.past, self.under_way = 0, 0
            say("HSTREAM_PROCESS_PAUSE status=resumed generation=" + line.split()[1])
        elif line.startswith("@set-preview-overlays "):
            _, generation, players, play, rink = line.split()
            self.rink_layer = rink == "1"
            if self.rink_layer:
                say("HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=%s status=loaded" % self.saved.mask)
            say("HSTREAM_PREVIEW_OVERLAYS status=applied generation=%s players=%s play=%s rink=%s" % (
                generation, players, play, rink))
        elif line.startswith("@capture-preview-frame "):
            _, channel, path = line.split(" ", 2)
            if self.fault == "capture_waits" and self.job is not None:
                self.begin_job()
                while time.monotonic() < self.finishes:
                    time.sleep(0.01)
                self.finish_job()
            if self.fault != "no_picture":
                Path(path).write_bytes(PNG + b"a preview's picture\n")
            say("runtime preview frame channel=%s path=%s width=3840 height=2160" % (channel, path))
        return False

    def stopped_in_a_mask(self):
        """A Stop while a rotation's mask is made. The launcher lets the mask finish, plays none of the pairs
        behind it and counts them; the application's stream's end does not arrive in its five seconds."""
        if self.application:
            say("ERROR: the stream's end did not arrive within its deadline")
            return 13
        # The model's seconds are ahead of the worker.
        self.begin_job()
        self.finishes = max(self.finishes, time.monotonic() + 1.0)
        while time.monotonic() < self.finishes:
            time.sleep(0.01)
        mask_late = self.fault == "mask_timed" and time.monotonic() - self.finishes > self.timeout
        self.finish_job()
        while self.job is not None:
            self.begin_job()
            while time.monotonic() < self.finishes:
                time.sleep(0.01)
            self.finish_job()
        if self.fault == "stop_plays_behind":
            say("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (self.frames, self.pair * FRAME_NS))
        if self.fault != "stop_uncounted":
            self.dropped += 4
        say("HSTREAM_AMD_ROTATION status=ending")
        # The drain behind the mask has the run's deadline for an operation.
        began = time.monotonic()
        time.sleep(0.3)
        if mask_late or (time.monotonic() - began > self.timeout and self.fault != "drain_untimed"):
            say("hstream-cli: DEADLINE_EXCEEDED: Timed out draining streaming Program graph")
            return 1
        return None

    def play(self):
        launch = self.launch
        say("HSTREAM_TIMING scope=startup step=process ms=1")
        if not self.application:
            say(SHARED_GRAPH)
            say("HSTREAM_AMD_PREPARATION state=ready")
        else:
            # The application's record of its first batch, said when that batch leaves the sources.
            say("HSTREAM_TIMING scope=startup step=first-batch ms=1")
        if "RENDER" in launch.sinks:
            # The launcher shows Program's channel under its first selection; the application's route owner
            # selects the channel the launch names, and the first picture comes under its second.
            say("HSTREAM_PREVIEW channel=program status=ready generation=%d message=First GPU frame presented "
                "resolution=3840x2160" % (2 if self.application else 1))
        status = None
        stopping = False
        while not stopping and self.frames < self.limit:
            if launch.stop:
                return launch.stop
            if self.page is not None and self.page.answer is not None and self.fault != "epoch_before_corners":
                # A page that has been answered is closed before the next command is read: corners saved at
                # it are the stitcher's ahead of an epoch that was written behind the answer.
                ended = self.close_page()
                if ended is not None:
                    return ended
            if self.fault == "epoch_before_corners" and self.page is not None and self.page.answer is not None:
                # The faulty program reads the command behind a page's answer ahead of closing the page. It
                # waits for that command, so that which of the two it does first does not go by a pace.
                waited = time.monotonic() + 5
                while self.commands.empty() and time.monotonic() < waited:
                    time.sleep(0.005)
            # The desktop's commands, each answered where it is read.
            try:
                while True:
                    line = self.next_command()
                    if line is None:
                        break
                    if (self.page is not None and self.page.answer is not None and
                            self.fault != "epoch_before_corners"):
                        # A page that was answered since the loop looked is closed before the command behind it.
                        ended = self.close_page()
                        if ended is not None:
                            return ended
                    if self.command(line):
                        stopping = True
                        break
            except queue.Empty:
                pass
            if stopping:
                break
            if self.paused and self.past:
                # A pair that was past the stitcher when the pause was acknowledged comes out.
                self.past -= 1
                say("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (self.frames, self.pair * FRAME_NS))
                self.frames += 1
                self.pair += 1
                continue
            if self.failed:
                # An error of the stitcher's ends the run: no last record.
                say("ERROR from hmstitcher0: " + self.failed)
                return 1
            # The application takes a request while its output is being turned, and its selector begins at
            # once, on the output the run is leaving; a faulty one waits for the turn.
            in_a_turn = (self.application and self.requested and self.job is not None and self.begun and
                         self.fault != "request_waits_turn")
            if self.page is None and (self.requested or self.first_page) and (self.job is None or in_a_turn) and (
                    not self.dropping and not self.paused and time.monotonic() >= self.first_frame_at()) and (
                        time.monotonic() - self.requested_at > 0.05):
                if self.first_page and self.awaits_input and not self.heard.wait(10):
                    return 1
                if self.first_page and self.awaits_input and not self.head and not self.commands.empty():
                    continue
                if (self.first_page and self.application and launch.told.get("mask_before_page") and
                        self.selecting is None and self.head):
                    # The stitcher's worker has a thread of its own. Where it comes to a pair with the epoch
                    # before the first picture's page holds it, the mask is made while that picture's
                    # selection begins, on the output the run was launched on, and the selector, which waits
                    # for the game's artifacts, announces its page behind the mask's publication. The picture
                    # has been through the mask's reader: the epoch's command is handed on.
                    self.selecting = (self.angle, self.authorization, self.corners())
                    self.read_output = self.angle
                    continue
                self.open_page()
                if self.selecting is not None:
                    # The page is of the output its selection began on.
                    self.page_output, self.page_corners, self.selecting = self.selecting[:2], self.selecting[2], None
            if self.page is not None:
                # The cropper holds its picture until the page is answered, and nothing comes meanwhile: the
                # application's stitcher, which was given an epoch under the page, makes the turned output's
                # mask behind the page's answer. A faulty one makes it while the page stands, and publishes
                # it there once the desk has committed the rotation (committed_under_the_page). A mask that
                # was being made when the page opened is finished under it.
                if self.job is not None and (self.page_job or self.fault == "mask_under_page"):
                    self.begin_job()
                    if time.monotonic() >= self.finishes and not self.stands and (
                            self.page_job or self.committed_under_the_page()):
                        self.finish_job()
                if self.page.answer is None:
                    time.sleep(0.005)
                    continue
                ended = self.close_page()
                if ended is not None:
                    return ended
                continue
            # The frame that was inside the stitcher when the run's epoch came is played ahead of the turn.
            first_ahead = self.first_owed and self.frames == 0 and not self.paused
            if self.job is not None and not first_ahead:
                self.begin_job()
                if time.monotonic() >= self.finishes and not self.stands:
                    self.finish_job()
                    if self.reader_fails:
                        # The run's first frame waited at the game's artifacts for the mask's whole pass, and
                        # finds the turned output's mask saved: the reader's error ends the run.
                        say(MASK_OF_ANOTHER_OUTPUT)
                        self.cut_archives_short()
                        return 1
                elif self.paused and self.fault == "paused_takes_frame":
                    say("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (self.frames, self.pair * FRAME_NS))
                time.sleep(0.005)
                continue
            if self.dropping:
                if self.given is not None and self.given != self.refused:
                    self.drop_pairs()
                    self.start_job()
                time.sleep(0.005)
                continue
            if self.paused and self.under_way:
                # A pair that was under way when the pause was acknowledged comes out.
                self.under_way -= 1
            elif self.paused or time.monotonic() < self.first_frame_at():
                time.sleep(0.005)
                continue
            say("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (self.frames, self.pair * FRAME_NS))
            # The picture has been through the mask's reader, on the output the run is on.
            self.read_output, self.first_owed = self.angle, False
            self.times.append(self.pair * FRAME_NS)
            self.order.append(self.geometries[-1][0])
            corners = self.corners() if self.overlay and self.frames >= self.saved_at else None
            self.boards.append("%s at %s" % (corners, number(self.angle)) if corners else None)
            self.read_board()
            self.frames += 1
            self.pair += 1
            time.sleep(launch.pace)
        if stopping and self.job is not None:
            status = self.stopped_in_a_mask()
            if status == 13:
                return status
        if stopping and self.application and self.dropping and self.given == self.refused:
            # A Stop while the stitcher passes every batch over and no newer epoch has reached it: no output
            # says that those batches will not come, so the source's count of its pairs does not close and
            # the stream's end does not come. The application gives it five seconds and stops; into the sink
            # that discards that is a run that ends well, with no last record. (With an archive on the line
            # no launch has played it, and this stand-in does not say what the application would.)
            assert launch.sinks == ["FAKE"], ("a Stop behind a superseded publication is played into the "
                                               "sink that discards alone", launch.sinks)
            say(NO_END_OF_STREAM)
            return 0
        self.write_outputs()
        if self.dropped:
            say("HSTREAM_AMD_ROTATION status=dropped pairs=%d" % self.dropped)
        counted = self.frames - 1 if self.fault == "fewer_frames" else self.frames
        say("HSTREAM_AMD_COMPLETE frames=%d track-observations=%d" % (counted, 0 if launch.panorama else 247))
        if status:
            return status
        return 3 if self.fault == "status" else 0

    def cut_archives_short(self):
        """A run that an error ended while it wrote an archive. The application leaves the archive's file as
        far as it was written, under the name the line gave it: there, and not whole, so nothing reads it.
        The launcher leaves no file under an archive's name."""
        launch = self.launch
        if not self.application:
            return
        for sink, key in (("ENCODE_FILE", "video_out.output_video_path"),
                          ("ENCODE_STITCHED_FILE", "pipeline.sink5.output-file")):
            if sink in launch.sinks and key in launch.options and self.times:
                Path(launch.options[key]).write_text("an archive cut short behind %d pictures\n" % len(self.times))

    def write_outputs(self):
        """What the run leaves beside its game: its archives, each as a text of what it holds, which the
        cases' test reads in ffprobe's place, and its recording, as a text of its runs and geometries."""
        launch = self.launch
        times = self.times
        if self.fault == "gap_closed":
            times = [index * FRAME_NS for index in range(len(times))]
        first = times[0] if times else 0
        shown = [(pair - first) / 1e9 for pair in times]
        archive = dict(frames=len(times), audio=True, frame=FRAME_NS / 1e9, shown=shown, decoded=shown,
                       boards=self.boards,
                       lengths=dict(video=len(times) * FRAME_NS / 1e9,
                                    audio=(shown[-1] if shown else 0) + FRAME_NS / 1e9))
        if self.refused_a_save and self.fault == "refused_archive_short":
            # A faulty program's archive behind a refused Save is a picture short of the run's pairs.
            archive["frames"] = len(times) - 1
        for sink, key in (("ENCODE_FILE", "video_out.output_video_path"),
                          ("ENCODE_STITCHED_FILE", "pipeline.sink5.output-file")):
            if sink in launch.sinks and key in launch.options:
                Path(launch.options[key]).write_text(json.dumps(archive))
        if self.refused_a_save and self.fault == "refused_archive_unread":
            # A faulty program plays on behind a refused Save and leaves its archive cut short.
            self.cut_archives_short()
        directory = launch.options.get("pipeline.ds-playtracker.private-properties.telemetry-db-dir")
        if directory:
            name = launch.options.get("pipeline.ds-playtracker.private-properties.telemetry-game-id", "game")
            geometries = self.geometries[:1] if self.fault == "one_geometry" else self.geometries
            order = [min(entry, len(geometries)) for entry in self.order]
            Path(directory).mkdir(parents=True, exist_ok=True)
            Path(directory, name + "_telemetry-1.db").write_text(json.dumps(dict(
                runs=[[1, "ok", len(order)]], ids=[uuid.uuid4().hex], geometries=geometries, order=order,
                launch_angle=self.launch_angle)))


def main():
    told = json.loads(os.environ["ROTATION_STAND_IN"])
    if told["role"] == "desk":
        return desk(sys.argv[1:])
    return Launch(sys.argv[1:], told).run()


if __name__ == "__main__":
    sys.exit(main())
