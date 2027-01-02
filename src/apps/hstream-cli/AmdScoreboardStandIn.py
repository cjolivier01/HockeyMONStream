#!/usr/bin/env python3
"""A program that plays a scoreboard as each of the two AMD programs does, for the scoreboard cases' own test.

It takes the command line the cases give a program, plays a recording that it makes up, and answers as the
AMD launcher's shared graph does or, told so, as the one application does. SCOREBOARD_STAND_IN in the
environment is a JSON object: `application`, whether the role is the one application's; `rate`, the
recording's frame rate as a numerator and a denominator; `phase_ns`, how far the first pair lies behind the
start; `pace`, the seconds a pair takes, and `short_pace`, the seconds a pair of a run of at most a hundred pairs
takes; and `fault`, one thing the program does wrong, or nothing.

What it holds of a game is what the cases read of one: the saved corners, which it writes as a writer of a
game does; the stitched output's name; the stitched snapshot, which it serves on the selector's page; the
frame of the rink mask; the six mapping files of its alignment; and the saved state of its calibration
(complete or pending, under an owner), which the launcher writes for a game it calibrates and the application
keeps where a game has one. The page is a real one, served over HTTP on the loopback address, with the
selector's four requests. An archive is a text: for each picture which board it shows, whether the
generated graphic's panel stands beside it, and whether anything is drawn elsewhere. The launcher has two
graphs and draws a board of another size on each: it plays Program on its shared graph where the launch asks
for that graph by name (HSTREAM_AMD_PROGRAM_RUNNER=streaming) or needs the selector, and on its default
runner otherwise, and an archive says which graph's board a picture shows. The picture a paused
run keeps is a description and its grey levels, one byte a pixel.

No GPU, no recording and no backend: amd_scoreboard_case_test starts it.
"""

from fractions import Fraction
import http.server
import json
import math
import os
from pathlib import Path
import queue
import re
import secrets
import subprocess
import sys
import threading
import time

import yaml

import AmdProgramLifecycleTest as harness

PNG = b"\x89PNG\r\n\x1a\n"
SOLVE = ["input", "orientation", "features", "matching", "optimizer", "projection", "canvas"]
ZEROS = [[0, 0]] * 4
SUGGESTED = "Suggested scoreboard corners. Review or adjust them, then save."
UNSELECTED = ("Scoreboard readings require saved scoreboard corners. Select the board before running with prompts "
              "disabled.")
BIND_HOST = "HM_SCOREBOARD_BIND_HOST must be 127.0.0.1 or 0.0.0.0"
# The page behind a calibration in a managed run, which the one application plays under a preview behind a
# calibration made in passes and on no other managed run: the sentence, and what it says of a launch with no
# preview and of one that calibrates in the graph it asks for.
MANAGED_PAGE = ("selecting the scoreboard's corners behind a calibration in a managed run: the launch draws or "
                "reads a scoreboard, and Program of %s would ask for its corners at its first picture once the game "
                "is calibrated; %s")
# The same page behind a turn of the saved output, which makes the turned output's rink mask and nothing else:
# played under a preview behind the mask's passes, as behind a calibration, and refused on every other
# managed run.
MANAGED_TURN_PAGE = ("selecting the scoreboard's corners behind a turn of the saved output in a managed run: the "
                     "launch draws or reads a scoreboard, and Program of %s would ask for its corners at its first "
                     "picture once the turned output's rink mask is made; %s")
MANAGED_WITHOUT_PREVIEW = ("the launch has no preview, and no launch of the one application has played that page "
                           "under a manifest without one")
MANAGED_IN_ITS_GRAPH = ("the launch calibrates in the graph it asks for, and no launch of the one application has "
                        "played that page under a manifest behind such a calibration")
SNAPSHOT_CHANGED = ("Stitched snapshot changed while the scoreboard selector was open; reopen it on the current "
                    "canvas")
RESTARTED = "HSTREAM_CALIBRATION stage=playback-restart status=complete message=Playback restarted\n"
# A new alignment made in the launch's own graph over four real corners, ahead of which the application's
# configurator does not take the saved output out of its document: the application refuses the launch.
HANDED = ("selecting the scoreboard's corners behind a new alignment made in the launch's own graph: %s's "
          "alignment would be made in the graph the launch asks for (%s), and the cropper of that graph is handed, "
          "at the launch, the corners the launch's settings hold for the output it replaces: it would ask nobody, "
          "and draw or read the scoreboard at them; make the alignment with a rink mask of a selected time, which "
          "is made in passes, or from settings that hold no corners")
# The six mapping files of a game's alignment.
MAPS = ("mapping_0000.tif", "mapping_0000_x.tif", "mapping_0000_y.tif",
        "mapping_0001.tif", "mapping_0001_x.tif", "mapping_0001_y.tif")
# The saved state of a calibration that is complete, under its owner.
STATE = """hstream_ui:
  stitching_calibration:
    status: complete
    invalidation_id: "%s"
    rink_mask_status: complete
"""
# A game the program calibrates itself: its canvas, and what its settings hold then.
CANVAS = (2048, 540)
NEW_GAME = """game:
  videos:
    left: [left.mp4]
    right: [right.mp4]
rink:
  scoreboard:
    perspective_polygon: ~
  mask_frame:
    selection: "%s"
  stitched_output_generation: "%s"
"""


def say(text):
    sys.stdout.write(text)
    sys.stdout.flush()


def snapshot(width, height):
    """A picture as far as the cases read one: a PNG's first bytes, with its size."""
    return PNG + struct_header(width, height) + b"stand-in"


def struct_header(width, height):
    return (13).to_bytes(4, "big") + b"IHDR" + width.to_bytes(4, "big") + height.to_bytes(4, "big")


def dig(node, key):
    for part in key.split("."):
        if not isinstance(node, dict) or part not in node:
            return None
        node = node[part]
    return node


def flag(value, default):
    return default if value is None else str(value).lower() in ("1", "true")


def whole_time(text):
    """A signed time as a game's settings spell it: -2 is -00:00:02."""
    sign, parts = ("-" if text.startswith("-") else ""), text.lstrip("-").split(":")
    seconds = sum(int(float(part)) * 60 ** index for index, part in enumerate(reversed(parts)))
    return "%s%02d:%02d:%02d" % (sign, seconds // 3600, seconds % 3600 // 60, seconds % 60)


class Page:
    """The selector's page: its draft, its picture, and the operator's Save or Cancel."""

    def __init__(self, run):
        self.run, self.token, self.answer = run, os.urandom(32).hex(), None
        page = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *arguments):
                pass

            def reply(self, status, body=b"{}"):
                self.send_response(status)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def asked(self):
                path, _, query = self.path.partition("?")
                return path if query == "token=" + page.token else None

            def do_GET(self):
                path = self.asked()
                if path == "/initial":
                    self.reply(200, json.dumps(run.draft()).encode())
                elif path == "/image" and run.snapshot.exists():
                    # The snapshot the selector began on, where the run keeps one for its page.
                    self.reply(200, getattr(run, "page_picture", None) or run.snapshot.read_bytes())
                else:
                    self.reply(404 if path else 403)

            def do_POST(self):
                path = self.asked()
                body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
                if not path or self.headers.get("Origin") != page.origin:
                    self.reply(403)
                elif path == "/cancel":
                    run.declined()
                    self.reply(200)
                    page.answer = ("cancel",)
                elif path == "/save":
                    taken = run.take(json.loads(body)["points"])
                    # A refused Save is answered with the selector's sentence, where the run has one for it.
                    refusal = None if taken else getattr(run, "save_refusal", None)
                    self.reply(200 if taken else 500, refusal.encode() if refusal else b"{}")
                    page.answer = ("save",) if taken else ("refused",)
                else:
                    self.reply(404)

        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.origin = "http://127.0.0.1:%d" % self.server.server_address[1]
        threading.Thread(target=self.server.serve_forever, kwargs=dict(poll_interval=0.01), daemon=True).start()

    def close(self):
        self.server.shutdown()
        self.server.server_close()


class Run:
    def __init__(self, told, argv):
        self.told, self.application, self.fault = told, told["application"], told.get("fault")
        self.rate = Fraction(*told["rate"])
        self.pace = told.get("pace", 0.004)
        self.options, self.overlay, self.sinks, self.limit, self.start = {}, {}, set(), None, "0"
        # The rotation the line names for the stitched output; none where it names none. Whether the launch
        # turned the saved output.
        self.rotation, self.turned, self.retired = None, False, None
        # Whether the line is the panorama's at another rotation than the saved output's: its frames name an
        # output the game's corners are not of.
        self.other_output = False
        self.panorama = "--stitching-calibration-only" in argv
        self.forced = "--force-reconfigure" in argv
        self.paced = "--render-realtime" in argv
        # The owner the line names for the calibration, where it names one.
        self.owner = next((word.split("=", 1)[1] for word in argv
                           if word.startswith("--clean-expected-invalidation-id=")), "")
        # A fault: the corners a cropper was handed at the launch, of the output the launch replaced.
        self.handed = None
        words = iter(argv)
        for word in words:
            if word == "-g":
                self.name = next(words)
            elif word == "--settings-overlay":
                self.overlay = json.loads(Path(next(words)).read_text())
            elif word.startswith("--enable-sinks="):
                self.sinks = set(word.split("=", 1)[1].split(","))
            elif word.startswith("--start-time="):
                self.start = word.split("=", 1)[1]
            elif word.startswith("--stitch-rotate-degrees="):
                self.rotation = Fraction(word.split("=", 1)[1])
            elif word.startswith("-t="):
                self.limit = Fraction(word[3:])
            elif word.startswith("--options="):
                for item in word[len("--options="):].split(","):
                    key, _, value = item.partition("=")
                    self.options[key] = value
        self.environment = os.environ
        self.game = Path(self.environment["HM_GAME_DIR"]) / self.name
        self.state = self.game / "_hockeymon"
        self.config = self.state / "config.yaml"
        self.snapshot = self.state / "s.png"
        self.claim = self.state / "game-operation.yaml"
        self.saved = yaml.safe_load(self.config.read_text()) if self.config.exists() else {}
        frames = os.environ.get("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", "")
        self.frames = Path(frames) if frames.startswith("/") else None
        self.position = self.setting("rink.scoreboard.position") or "upper-left"
        self.exposure = float(self.setting("video_out.tone.exposure") or 0)
        self.input = queue.Queue()
        # Set once the input holds a line or has ended.
        self.input_seen = threading.Event()
        threading.Thread(target=self.read, daemon=True).start()
        # What the run is in the middle of.
        self.stopped = self.paused = self.attempted = self.playing = False
        self.input_awaited = False
        # A fault: a pause with a page open whose run stands paused once the page is answered.
        self.pause_pending = self.stands = False
        # Whether the application has said that it reads its commands.
        self.commands_said = False
        self.requested = 0
        self.page = self.blocked = self.late_capture = None
        self.restart_owed = self.ready_said = self.layout_said = self.editor = self.calibrating = False
        self.default_runner = False
        self.times, self.pictures, self.readings, self.due = [], [], [], None

    # The launch's settings: an option, then the overlay, then the game's own.

    def setting(self, key):
        if key in self.options:
            return self.options[key]
        found = dig(self.overlay, key)
        return dig(self.saved, key) if found is None else found

    def corners(self):
        if self.handed is not None:
            return self.handed
        given = dig(self.overlay, "rink.scoreboard.perspective_polygon")
        # The four zeros by an overlay: the launcher reads them as the launch's corners, which switch the
        # board off. The application's cropper is handed no corners for them and reads the game's own file.
        own_file = given == ZEROS and self.application != (self.fault == "zeros_other_way")
        if given is not None and not own_file:
            return given
        return harness.scoreboard_corners(self.config) if self.config.exists() else None

    def shows(self):
        return not self.panorama and flag(self.setting("pipeline.hmplaycropper.show-scoreboard"), True)

    def layout(self):
        return not self.panorama and (self.editor or bool(self.setting("rink.scoreboard.readings.layout")))

    def unattended(self):
        return (self.environment.get("HM_NO_SCOREBOARD") == "1", self.environment.get("HSTREAM_PROGRAM_BATCH") == "1")

    def bind_refused(self):
        host = self.environment.get("HM_SCOREBOARD_BIND_HOST")
        return bool(host) and host not in ("127.0.0.1", "0.0.0.0")

    def scale_refused(self):
        """A scale that is not positive. The application's configurator refuses it of every scoreboard, once
        the game is claimed; the launcher asks only of a board that is drawn or read."""
        scale = self.setting("rink.scoreboard.scoreboard_scale")
        try:
            wrong = scale is not None and not float(scale) > 0
        except (TypeError, ValueError):
            wrong = True
        asks = self.application or self.shows() or self.layout()
        return wrong and asks != (self.fault == "scale_other_way")

    def read(self):
        if self.fault == "slow_reader":
            # Not a fault of the program: a reader that has its input half a second late, as a loaded host's.
            time.sleep(0.5)
        for line in sys.stdin:
            self.input.put(line.rstrip("\n"))
            self.input_seen.set()
        self.input_seen.set()

    # The end of a launch.

    def leave(self, status):
        if self.fault == "leaves_a_process":
            subprocess.Popen(["sleep", "4"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL)
        if self.fault != "claim_left" and self.claim.exists():
            self.claim.unlink()
        sys.stdout.flush()
        os._exit(3 if self.fault == "status" and status == 0 else status)

    def refuse(self, sentence):
        """A launch the application's start-up turns down: before the game is claimed."""
        if self.fault == "refused_writes":
            self.config.write_text(self.config.read_text() + "# written\n")
        sys.stderr.write("hstream-cli-one: this launch is not opened on AMD: %s\n" % sentence)
        self.leave(78)

    def fail(self, sentence):
        """A run its cropper ended."""
        if self.application:
            sys.stderr.write("ERROR from playcropper0: %s\n" % sentence)
            self.leave(13)
        sys.stderr.write("hstream-cli: FAILED_PRECONDITION: playcropper0: %s\n" % sentence)
        self.leave(1)

    # The game, as a calibration leaves it.

    def generation(self):
        return dig(self.saved, "rink.stitched_output_generation") or ""

    def turns(self):
        """Whether the launch turns the saved output: its line names another rotation than the saved output's,
        which the output's name says (none said is nought)."""
        if self.rotation is None or not self.config.exists():
            return False
        saved = re.search(r"rotation:(-?[0-9.]+)", self.generation())
        return self.rotation != (Fraction(saved.group(1)) if saved else 0)

    def solves(self):
        """Why the launch makes the game's alignment, in the start-up's order and words, and whether the
        application's configurator takes the saved output out of its document ahead of it, the corners with
        it: the clean of a forced line, made unless the line names an owner under which the calibration is
        pending with its files marked as removed; its canvas check, while a mapping file is left; the cleanup
        of a calibration that is pending under its owner with its files not yet removed. None where the
        launch makes no alignment."""
        if not self.config.exists():
            return "a new game", True
        state = dig(self.saved, "hstream_ui.stitching_calibration") or {}
        pending = state.get("status") == "pending"
        marked = flag(state.get("artifacts_invalidated"), False)
        if self.forced:
            return "--force-reconfigure", not (self.owner and pending and marked)
        left = [name for name in MAPS if (self.state / name).exists()]
        # A faulty program plays a game that lacks one of its mapping files, or whose calibration is pending.
        if len(left) < len(MAPS) and not (left and self.fault == "missing_map_played"):
            return "a file of the alignment is missing", bool(left)
        if pending and state.get("invalidation_id") and not marked and self.fault != "pending_played":
            return ("the calibration is pending under its owner and its files are not yet removed (stage %s)"
                    % (state.get("stale_from") or "input")), True
        return None, False

    def first_frame(self):
        """Whether the launch's rink mask is of the first frame: made in the graph the line asks for."""
        return self.options.get("stitching.rink_mask_frame_time") == "auto"

    def record_state(self, owner):
        """The calibration's saved state as a launch that completes it leaves it: complete, under its owner."""
        text = re.sub(r"(?m)^hstream_ui:\n(?:[ ]+[^\n]*\n)*", "", self.config.read_text())
        self.config.write_text(text + ("" if text.endswith("\n") else "\n") + STATE % owner)

    def calibrates_first(self):
        """Whether the launch calibrates before it plays, as `calibrate` decides it."""
        time_asked = self.options.get("stitching.rink_mask_frame_time")
        mask_time = "auto" if time_asked == "auto" else whole_time(time_asked) if time_asked else None
        return (self.solves()[0] is not None or (self.turns() and not self.panorama) or
                (mask_time is not None and mask_time != dig(self.saved, "rink.mask_frame.selection")) or
                (os.environ.get("HSTREAM_CALIBRATION_PENDING") == "1" and self.fault != "completion_ignored"))

    def in_passes(self):
        """Whether what the launch calibrates first is made in passes of their own, as `calibrate` decides it:
        an alignment or a mask of a selected time. A mask of the first frame, and a completion asked of a game
        that needs nothing, are made in the graph the line asks for."""
        time_asked = self.options.get("stitching.rink_mask_frame_time")
        first_frame = time_asked == "auto"
        mask_time = "auto" if first_frame else whole_time(time_asked) if time_asked else None
        makes = (self.solves()[0] is not None or (self.turns() and not self.panorama) or
                 (mask_time is not None and mask_time != dig(self.saved, "rink.mask_frame.selection")))
        return makes and not first_frame

    def turn(self):
        """A turn of the saved output: another stitched output's name and its snapshot, and the corners of the
        one it replaces retired."""
        self.retired = self.corners()
        if self.fault != "turn_keeps_corners":
            harness.write_scoreboard_corners(self.config, None)
        self.turned = True
        if self.fault != "turn_old_picture" and self.snapshot.exists():
            self.snapshot.write_bytes(snapshot(*CANVAS) + b" turned by %s" % str(float(self.rotation)).encode())
        output = "stand-in-output-v1\\nrotation:%s\\noutput-size:%dx%d\\n" % (float(self.rotation), *CANVAS)
        if self.fault != "turn_keeps_output":
            self.config.write_text(re.sub(r'(?m)^(  stitched_output_generation: )".*"$',
                                          lambda found: found.group(1) + '"%s"' % output, self.config.read_text()))
        self.saved = yaml.safe_load(self.config.read_text())

    def calibrate(self):
        turned = self.turns()
        if turned and self.panorama:
            # The panorama's line makes no mask and plays the turned panorama. The application's configurator
            # retires the corners with the output they were chosen on; the launcher leaves the game as it was.
            self.other_output = True
            if self.application != (self.fault == "panorama_turn_other_way"):
                self.turn()
            return
        new = not self.config.exists()
        time_asked = self.options.get("stitching.rink_mask_frame_time")
        # A rink mask of the first frame is made in the graph the line asks for, and so is a completion the
        # desktop asks for of a game that needs nothing: the line's own graph calibrates, where a mask of a
        # selected time is made in passes of their own.
        first_frame = time_asked == "auto"
        mask_time = "auto" if first_frame else whole_time(time_asked) if time_asked else None
        # A new game, a forced line, a game that lacks a file of its alignment, a calibration pending under
        # its owner: the alignment is made.
        reason, retires = self.solves()
        solve = reason is not None
        state = dig(self.saved, "hstream_ui.stitching_calibration") or {}
        # A turn on Program's line makes the turned output's mask again, in passes of its own.
        mask = solve or turned or (mask_time is not None and mask_time != dig(self.saved, "rink.mask_frame.selection"))
        completion = (not mask and os.environ.get("HSTREAM_CALIBRATION_PENDING") == "1" and
                      self.fault != "completion_ignored")
        if not mask and not completion:
            return
        own_graph = first_frame or completion
        # From the recording's beginning, and not paced, the application keeps the graph that calibrated and
        # plays on in it; from anywhere else it retires that graph and makes it again.
        kept = own_graph and Fraction(self.start) == 0 and not self.paced
        if solve:
            for stage in SOLVE:
                say("HSTREAM_CALIBRATION stage=%s status=started\n" % stage)
                if stage == "features":
                    self.solving()
                say("HSTREAM_CALIBRATION stage=%s status=complete\n" % stage)
            self.state.mkdir(parents=True, exist_ok=True)
            count = len(list(self.state.glob("solve-*"))) + 1
            (self.state / ("solve-%d" % count)).write_text("")
            output = "stand-in-output-v1\\ncount:%d\\noutput-size:%dx%d\\n" % (count, *CANVAS)
            if new:
                self.config.write_text(NEW_GAME % (mask_time or "-00:00:01", output))
            else:
                if self.application and first_frame and not retires and self.fault == "handed_played":
                    # A faulty application opens a new alignment in the launch's own graph ahead of which
                    # nothing took the saved output out of its configurator's document: the cropper was
                    # handed the corners of the output the launch replaces, asks nobody and draws the board
                    # at them, while the solve retires them in the game's file.
                    handed = self.corners()
                    harness.write_scoreboard_corners(self.config, None)
                    self.handed = handed if handed not in (None, ZEROS) else None
                elif self.fault != "corners_kept_forced":
                    # A new alignment is a new stitched output, and retires the corners of the one it replaces.
                    harness.write_scoreboard_corners(self.config, None)
                if self.fault != "solve_keeps_output":
                    self.config.write_text(re.sub(
                        r'(?m)^(  stitched_output_generation: )".*"$',
                        lambda found: found.group(1) + '"%s"' % output, self.config.read_text()))
            # The launcher saves a calibration's state under an owner it reserves anew for each; the
            # application writes none for a solve of its own, keeps the owner of a game that has one, and
            # reserves a new one for a forced line that names none.
            keeps_owner = self.application and not (self.forced and not self.owner)
            if not self.application or state:
                self.record_state((keeps_owner and state.get("invalidation_id")) or secrets.token_hex(24))
            for name in MAPS:
                (self.state / name).write_text("a map of alignment %d\n" % count)
            (self.state / "stitching_canvas_provenance").write_text("canvas-width=%d\ncanvas-height=%d\n" % CANVAS)
            self.snapshot.write_bytes(snapshot(*CANVAS))
        if turned and not solve:
            self.turn()
        if mask:
            say("HSTREAM_CALIBRATION stage=rink-mask status=started\n")
            say("HSTREAM_CALIBRATION stage=rink-mask status=complete\n")
            if mask_time:
                self.config.write_text(re.sub(r'(?m)^(    selection: )".*"$', lambda found: found.group(1) + '"%s"'
                                              % mask_time, self.config.read_text()))
        elif self.application != (self.fault == "completion_other_way"):
            # Of a completion that makes nothing the application's line says the rink mask complete.
            say("HSTREAM_CALIBRATION stage=rink-mask status=complete\n")
        if completion and self.fault == "completion_new_output":
            # A completion that makes nothing leaves the stitched output its name.
            self.config.write_text(re.sub(r'(?m)^(  stitched_output_generation: )".*"$',
                                          lambda found: found.group(1) + '"an output the completion made up"',
                                          self.config.read_text()))
        self.saved = yaml.safe_load(self.config.read_text())
        if own_graph and self.fault == "page_in_retiring":
            # A selector's page in the graph that calibrated, gone again when that graph is retired.
            sys.stderr.write("Scoreboard corners are not configured. Open this private, expiring URL:\n"
                             "  http://127.0.0.1:9/?token=%s\n" % ("0" * 64))
            sys.stderr.flush()
        say("HSTREAM_CALIBRATION stage=calibration status=complete\n")
        remakes = own_graph and (not kept or self.fault == "kept_remade")
        makes_again = remakes and self.application != (self.fault == "remade_other_way")
        if makes_again and self.fault != "remade_late":
            # The application retires the graph that calibrated and makes it again.
            if self.fault == "retiring_shown" and "RENDER" in self.sinks:
                # The graph that is retired shows a picture of its own.
                say("HSTREAM_PREVIEW channel=program status=ready generation=2 message=First GPU frame presented "
                    "resolution=1280x720\n")
            if self.fault == "retiring_archived":
                # The graph that is retired writes a picture into the launch's archive.
                self.pictures.append(dict(board=None, panel=False, stray=False))
            for line in ("Destroy pipeline\n", "Recreate pipeline\n")[::-1 if self.fault == "remade_backwards" else 1]:
                say(line)
        if kept and self.fault != "kept_remade" and self.application != (self.fault == "kept_other_way"):
            # The application's record of its restart's time says that it kept the graph.
            say("HSTREAM_TIMING scope=calibration step=restart ms=1.2 detail=kept\n")
        # The launcher says that its playback starts; the application says the restart's completion alone.
        starts = (not self.application) != (self.fault == "restart_other_way")
        if self.application and self.fault not in ("restart_late", "pair_before_restart"):
            # The application's pipeline plays under the sink that discards before a picture has come.
            if starts:
                say("HSTREAM_CALIBRATION stage=playback-restart status=started\n")
            say(RESTARTED)
            if makes_again and self.fault == "remade_late":
                # The graph is made again behind the restart's record.
                say("Destroy pipeline\n")
                say("Recreate pipeline\n")
        else:
            # The launcher says that it has restarted when the selector opens or its first pair is there.
            if starts:
                say("HSTREAM_CALIBRATION stage=playback-restart status=started\n")
            self.restart_owed = True

    def solving(self):
        """The solve takes its time. The application reads its commands while a pass runs, a pause among them,
        which it prepares at once; the launcher reads none while it calibrates, and what it is sent waits for
        Program."""
        ends = time.monotonic() + self.told.get("solve_pace", 0.15)
        reads = self.application != (self.fault == "pause_solve_other_way")
        self.calibrating = True
        while time.monotonic() < ends or (reads and self.paused and not self.stopped):
            if reads:
                try:
                    self.command(self.input.get_nowait(), False)
                except queue.Empty:
                    pass
            time.sleep(0.002)
        self.calibrating = False

    def restarted(self):
        if self.restart_owed:
            self.restart_owed = False
            say(RESTARTED)

    # The selector.

    def draft(self):
        corners = self.corners()
        points = corners if corners and corners != ZEROS else []
        if self.fault == "draft_outside" and not points:
            points = [[-5, -5], [9, -5], [9, 9], [-5, 9]]
        message = "Review the corners, then save the selection."
        if not points and self.told.get("proposes"):
            # The selector proposes corners for a game that has none, where its model is there.
            points, message = [[3, 2], [11, 2], [11, 6], [3, 6]], SUGGESTED
        if self.turned and self.fault == "draft_of_old_output":
            # A faulty selector starts from the corners of the output the turn left.
            points, message = self.retired, "Review the corners, then save the selection."
        if self.fault == "suggestion_unsaid" and message == SUGGESTED:
            message = "Review the corners, then save the selection."
        return dict(message=message, points=points)

    # The selector's sentence for a Save it refuses, which its page answers with.
    save_refusal = SNAPSHOT_CHANGED
    # Whether the run's selector refused a Save: a faulty program's pictures and archive are then not the run's.
    refused_a_save = False

    def take(self, points):
        """The page's Save: refused where the snapshot is no longer the one the page opened on."""
        if self.snapshot.stat().st_mtime_ns != self.opened_on and self.fault != "save_taken_stale":
            return False
        # The corners saved are the ones the operator chose.
        elsewhere = [[2, 2], [8, 2], [8, 6], [2, 6]]
        harness.write_scoreboard_corners(self.config, elsewhere if self.fault == "save_elsewhere" else points)
        return True

    def declined(self):
        if self.fault == "cancel_saves":
            harness.write_scoreboard_corners(self.config, [[1, 1], [9, 1], [9, 5], [1, 5]])

    def select(self):
        """A selection: the page stands until the operator answers or the run is stopped."""
        if not self.snapshot.exists() and self.fault != "no_snapshot":
            # The first picture becomes the game's stitched snapshot.
            width, height = (int(line.split("=")[1]) for line in
                             (self.state / "stitching_canvas_provenance").read_text().splitlines()[:2])
            self.snapshot.write_bytes(snapshot(width, height))
        if self.bind_refused():
            self.fail(BIND_HOST)
        self.opened_on = self.snapshot.stat().st_mtime_ns if self.snapshot.exists() else 0
        self.page = Page(self)
        if self.fault != "restart_late":
            self.restarted()
        if self.fault == "ready_before_page" and "RENDER" in self.sinks and not self.ready_said:
            self.ready_said = True
            say("HSTREAM_PREVIEW channel=program status=ready generation=%d message=First GPU frame presented "
                "resolution=1280x720\n" % (2 if self.application else 1))
        opened = time.monotonic()
        for _ in range(2 if self.fault == "page_twice" else 1):
            sys.stderr.write("Scoreboard corners are not configured. Open this private, expiring URL:\n"
                             "  %s/?token=%s\n" % (self.page.origin, self.page.token))
        sys.stderr.flush()
        if self.fault == "ready_under_page" and "RENDER" in self.sinks and not self.ready_said:
            # The channel says its first picture while the page stands open, ahead of the operator's answer.
            self.ready_said = True
            say("HSTREAM_PREVIEW channel=program status=ready generation=%d message=First GPU frame presented "
                "resolution=1280x720\n" % (2 if self.application else 1))
        while self.page.answer is None and not self.stopped:
            if self.fault == "pairs_while_open" and len(self.times) < 400:
                self.emit()
            self.serve(True)
            time.sleep(0.005)
        answer, page, self.page = self.page.answer, self.page, None
        page.close()
        if answer == ("refused",):
            if self.fault == "refusal_ends_run":
                # A faulty program's cropper fails with the selector's sentence, and its run ends with it.
                self.fail(SNAPSHOT_CHANGED)
            self.refused_a_save = True
            if self.fault == "refusal_says_failure":
                # A faulty program's cropper says its failure with the selector's sentence, and plays on.
                sys.stderr.write("playcropper0: %s\n" % SNAPSHOT_CHANGED)
                sys.stderr.flush()
            if self.fault == "refusal_cancel_first":
                # A faulty program says that it keeps its selection ahead of why.
                say("Scoreboard selection cancelled; keeping previous selection\n")
            # A Save refused because the game changed under the page is a selection that was not made: the
            # selector says so with its sentence, and the cropper goes on as behind a Cancel.
            if self.fault != "refusal_unsaid":
                sys.stderr.write("Scoreboard selection not saved: %s\n" % SNAPSHOT_CHANGED)
                sys.stderr.flush()
            if self.fault != "refusal_cancel_first":
                say("Scoreboard selection cancelled; keeping previous selection\n")
            if self.fault == "refusal_reads_back":
                # A faulty program reads a selection back behind the refusal.
                say("Loaded scoreboard perspective polygon from config reload\n")
            if self.fault == "refusal_asks_again":
                # A faulty program asks for the selection again behind the refusal: a page's address once more.
                sys.stderr.write("Scoreboard corners are not configured. Open this private, expiring URL:\n"
                                 "  %s/?token=%s\n" % (page.origin, page.token))
                sys.stderr.flush()
        if answer == ("save",):
            say("Loaded scoreboard perspective polygon from config reload\n")
            if self.fault != "no_commit_record":
                named = "another output" if self.fault == "commit_other_output" else self.generation()
                say("HSTREAM_SCOREBOARD_SELECTION status=committed generation=%s\n" % named)
        elif answer == ("cancel",):
            say("Scoreboard selection cancelled; keeping previous selection\n")
        if self.blocked:
            # The setting that waited inside the cropper for the operator is taken now.
            waited, self.blocked = self.blocked, None
            say("runtime property %s\n" % waited)
        if self.late_capture:
            late, self.late_capture = self.late_capture, None
            self.capture(late)
        if self.fault == "end_runs_out" and time.monotonic() - opened > 0.2:
            self.fail("The source waited too long for its last pairs")
        if self.pause_pending:
            # The fault's run: the pause's change of state completes now that the cropper hands its picture
            # on, and nothing plays the pipeline again.
            self.stands = True

    def cropper(self):
        """What the cropper does with a picture before it draws: a selection that was asked for, and the
        first picture of a game nobody chose corners for."""
        self.playing = True
        if self.fault != "commands_behind_page":
            self.reads_commands()
        if self.panorama:
            return
        again = self.fault == "second_page" and self.requested > 1
        if self.requested:
            self.requested = 0
            self.select()
            if again and not self.stopped:
                self.select()
        if self.stopped or self.corners() is not None or not (self.shows() or self.layout()):
            return
        no_prompts, detached = self.unattended()
        if self.layout() and (no_prompts or detached) and self.fault != "first_picture_plays":
            self.fail(UNSELECTED)
        if (self.attempted and self.fault != "declined_asks_again") or detached:
            if self.fault == "detached_asks" and not self.attempted:
                self.attempted = True
                self.select()
            return
        self.attempted = True
        if no_prompts and self.fault != "unattended_asks":
            # Nobody to ask: the four zeros that switch the scoreboard off.
            if self.fault != "unattended_saves_nothing":
                harness.write_scoreboard_corners(self.config, ZEROS)
            say("Scoreboard overlay disabled by config reload\n")
            return
        self.select()

    # The commands.

    def reads_commands(self):
        """The application's line where it begins to read its commands, once; the launcher says none."""
        if self.application and not self.commands_said:
            self.commands_said = True
            say("\nRuntime commands:\n")

    def serve(self, open_page=False):
        """Reads what is in the input. The application reads none before its pipeline plays, and none while
        its main context waits inside the cropper."""
        early = not self.application and self.fault != "late_input"
        # The launcher reads its input before its first picture. A launch whose case writes at the launch
        # (AmdScoreboardCases.py, INPUT_AT_LAUNCH) waits here, once, for that input or its end: what the reader
        # has put into the queue by now is a pace's, not the launcher's order.
        if early and not self.input_awaited and os.environ.get("STAND_IN_INPUT_AT_LAUNCH") == "1":
            self.input_awaited = True
            self.input_seen.wait(30)
        while not self.blocked and (self.playing or early):
            try:
                line = self.input.get_nowait()
            except queue.Empty:
                return
            self.command(line, open_page)

    def command(self, line, open_page):
        cropper = "@set-property playcropper0 "
        if line == "q":
            if not (open_page and self.fault == "stop_ignored_at_page"):
                self.stopped = True
        elif line.startswith(cropper + "scoreboard-reselect="):
            # A request while a selection is open is that selection.
            if not open_page or self.fault == "second_page":
                self.requested += 1
            say("runtime property playcropper0 scoreboard-reselect=1\n")
            if self.fault == "request_twice_answered":
                say("runtime property playcropper0 scoreboard-reselect=1\n")
        elif line.startswith(cropper + "scoreboard-position="):
            if self.fault != "position_ignored":
                self.position = line.split("=", 1)[1]
            say("runtime property playcropper0 %s\n" % line[len(cropper):])
        elif line.startswith(cropper):
            setting = line[len(cropper):]
            refuses = (not self.application) != (self.fault == "setting_other_way")
            if not open_page or self.fault == "setting_taken_open":
                say("runtime property playcropper0 %s\n" % setting)
            elif refuses:
                say("runtime command failed: playcropper0 %s: the scoreboard selector is open\n" %
                    setting.split("=")[0])
            else:
                self.blocked = "playcropper0 " + setting
        elif line.startswith("@set-properties hmstitcher0 exposure="):
            self.exposure = float(line.split("=", 1)[1])
            say("runtime property hmstitcher0 exposure=%s\n" % line.split("=", 1)[1])
        elif line.startswith("@seek "):
            # A place, and the generation its answer names.
            generation = int(line.split()[2])
            if open_page and self.fault != "seek_taken":
                say("HSTREAM_SEEK status=%s generation=%d reason=%s\n" % (
                    ("rejected", generation, "nonlocal-output-active") if self.application
                    else ("failed", generation, "scoreboard-selection")))
            else:
                say("HSTREAM_SEEK status=ok generation=%d position_ns=0\n" % generation)
        elif line.startswith("@process-pause "):
            self.pause(int(line.split()[1]), open_page)
        elif line.startswith("@process-resume "):
            self.resume(int(line.split()[1]))
        elif line.startswith("@capture-preview-frame program "):
            if open_page and self.fault == "capture_late":
                self.late_capture = line.split(" ", 2)[2]
            else:
                self.capture(line.split(" ", 2)[2])

    def keeps_frame(self):
        # Either program keeps the picture on either line. Whether its board is toned is said where the
        # picture is written.
        return self.frames is not None

    def pause(self, generation, open_page):
        at_page = open_page and self.frames is not None and self.sinks == {"ENCODE_FILE"}
        if at_page and self.fault == "pause_page_fails":
            # A fault: an archive's sink that waits for a picture the cropper holds. The variable makes a
            # pause first pause the pipeline, the pause does not arrive in its time, and the program says so.
            sys.stderr.write("runtime process pause failed: paced pipeline did not quiesce\n")
            sys.stderr.flush()
            return
        if at_page and self.fault == "pause_page_stands":
            self.pause_pending = True
        self.paused = True
        without = self.corners() in (None, ZEROS)
        # A faulty stitched playback at another rotation keeps a picture for the editor.
        picture = self.other_output and self.fault == "monitor_keeps_picture"
        if self.keeps_frame() and self.other_output and not picture:
            # The turned panorama's frames name an output the game's corners, where it holds any, are not of:
            # no picture, and the shared library's description of why, by either program.
            why = ("Select the four scoreboard corners first." if self.fault == "monitor_says_cropper"
                   else "Select the scoreboard corners for the current stitched output.")
            (self.frames / "frame.json").write_text(json.dumps(dict(version=1, generation=str(generation), error=why)))
        elif self.keeps_frame() and (self.calibrating or without) and not picture:
            # No picture to keep, and a description that says why: a pass has no frame yet, and a cropper
            # without corners has no board.
            why = ("Waiting for a current scoreboard frame." if self.calibrating
                   else "Select the scoreboard corners for this recording.")
            if self.turned and not self.calibrating:
                # A launch that turns plays on the shared graph in both programs: the shared cropper's words.
                why = "Select the four scoreboard corners first."
            if self.fault == "pause_words_other":
                why = "No picture."
            (self.frames / "frame.json").write_text(json.dumps(dict(version=1, generation=str(generation), error=why)))
        elif self.keeps_frame() and (picture or not without) and self.fault != "no_frame":
            width, height = 24, 12
            # A stitcher is given the board's corners where a layout is in use, and leaves them untoned: the
            # board then has the cameras' levels whatever the exposure. With no layout in use it has the
            # exposure's gain. Either program, either line.
            in_use = self.editor or bool(self.setting("rink.scoreboard.readings.layout"))
            untoned = in_use != (self.fault == "tones_board")
            level = 100 if untoned else min(255, int(100 * 2 ** (self.exposure / 2)))
            (self.frames / "frame.png").write_bytes(bytes([level]) * (width * height - (self.fault == "frame_short")))
            (self.frames / "frame.json").write_text(json.dumps(dict(source="stitched", width=width, height=height)))
        say("HSTREAM_PROCESS_PAUSE status=prepared generation=%d\n" % generation)

    def resume(self, generation):
        self.paused = False
        selected = self.frames / "selected-layout.json" if self.frames is not None else None
        if selected is not None and selected.exists() and self.fault != "layout_ignored":
            # A first layout the editor saved while the run was paused, under the pause's number. The reader
            # takes a file that has each of its four fields, the alignment among them, and says of any other
            # that it cannot be read.
            saved = json.loads(selected.read_text())
            missing = [field for field in ("key", "generation", "alignment", "profile") if field not in saved]
            if missing:
                sys.stderr.write(
                    "Cannot read the saved scoreboard layout: INVALID_ARGUMENT: Missing field: %s\n" % missing[0])
                sys.stderr.flush()
            else:
                self.editor = saved["generation"] == str(generation)
        say("HSTREAM_PROCESS_PAUSE status=resumed generation=%d\n" % generation)

    def capture(self, path):
        Path(path).write_bytes(snapshot(1280, 720))
        first = 2 if self.application else 1
        pts = self.times[-1] - self.times[0] if self.times else 0
        if self.fault == "capture_other_pair":
            pts += 1
        say("runtime preview frame channel=program path=%s width=1280 height=720\n" % path)
        say("runtime preview frame identity channel=program path=%s generation=%d pipeline-pts-ns=%d\n" % (
            path, first, pts))

    # The pairs.

    def emit(self):
        index = len(self.times)
        moment = self.first + round(index * Fraction(10**9) / self.rate)
        # The launcher acknowledges its restart at its first pair, whose record may stand ahead of the
        # restart's: a fault says it so, in either role.
        if not (self.fault == "pair_before_restart" and index == 0):
            self.restarted()
        sequence = index + 1 if self.fault == "gap" and index >= 2 else index
        say("HSTREAM_AMD_FRAME sequence=%d time-ns=%d\n" % (sequence, moment))
        self.times.append(moment)
        corners = self.corners()
        drawn = self.shows() and corners not in (None, ZEROS) and self.fault != "no_board"
        display = self.setting("rink.scoreboard.display") or "real"
        # The launcher's default runner draws a board of its own size: no picture of the shared graph's.
        graph = "default runner:" if self.default_runner else ""
        board = "%s%s@%s" % (graph, json.dumps(corners), self.position) if drawn else None
        if self.refused_a_save and self.fault == "refused_draws_board":
            # A faulty program draws a board at the corners of the Save its selector refused.
            board = "the corners of a refused Save@%s" % self.position
        self.pictures.append(dict(
            board=board,
            panel=drawn and display in ("both", "generated") and self.fault != "no_panel",
            stray=self.fault == "board_elsewhere"))
        if "RENDER" in self.sinks and not self.ready_said:
            self.ready_said = True
            say("HSTREAM_PREVIEW channel=%s status=ready generation=%d message=First GPU frame presented "
                "resolution=1280x720\n" % ("stitched" if self.panorama else "program", 2 if self.application else 1))
        if self.keeps_frame() and corners not in (None, ZEROS) and not self.layout_said:
            self.layout_said = True
            say("HSTREAM_SCOREBOARD_LAYOUT_READY source=stitched\n")
        reads = (self.layout() or (self.panorama and self.fault == "panorama_reads")) and corners not in (None, ZEROS)
        if reads and self.fault != "no_readings":
            step = Fraction(10**9) / int(self.setting("rink.scoreboard.readings.per_second") or 3)
            if self.due is None or moment >= self.due[0] + self.due[1] * step:
                origin = moment if self.due is None else self.due[0]
                self.due = (origin, math.floor((moment - origin) / step) + 1)
                told = dict(time_ns=moment, fields={})
                if self.fault == "readings_differ":
                    told["fields"] = {"home_score": 9}
                self.readings.append(json.dumps(told, sort_keys=True))
                if flag(self.setting("rink.scoreboard.readings.log"), False):
                    say("HSTREAM_SCOREBOARD_READING %s\n" % self.readings[-1])

    def finish(self):
        say("HSTREAM_AMD_COMPLETE frames=%d track-observations=%d\n" % (
            len(self.times) + (self.fault == "wrong_last_record"), 0 if self.panorama else 7 * len(self.times)))
        if self.turned and not self.panorama and self.fault == "turn_restores_corners":
            # A faulty program gives the game back, at its end, the corners its turn retired.
            harness.write_scoreboard_corners(self.config, self.retired)
        # A faulty program behind a refused Save: no archive, one a picture short, or one it did not close.
        faulty = self.fault if self.refused_a_save else None
        if "ENCODE_FILE" in self.sinks and self.pictures and faulty != "refused_no_archive":
            # An archive's output opens at its first picture: a run that hands none on writes none.
            path = Path(self.options.get("video_out.output_video_path") or
                        Path(self.environment["HM_OUTPUT_WORK_DIR"]) / self.name / "program.mp4")
            path.parent.mkdir(parents=True, exist_ok=True)
            pictures = self.pictures[:-1] if faulty == "refused_archive_short" else self.pictures
            archive = dict(frames=pictures, width=3840, height=2160)
            if faulty == "refused_archive_open":
                # An archive that says it was not closed: every other archive of a stand-in is whole.
                archive["closed"] = False
            path.write_text(json.dumps(archive))
            if self.fault == "archive_twice":
                # One launch writes one archive.
                path.with_name("program-again.mp4").write_text(path.read_text())
        if "ENCODE_STITCHED_FILE" in self.sinks and self.times and self.fault != "stitched_unwritten":
            # The stitched archive stands beside the cropper: it holds a picture for every pair.
            path = Path(self.environment["HM_OUTPUT_WORK_DIR"]) / self.name / "stitched.mp4"
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(json.dumps(dict(
                frames=[dict(board=None, panel=False, stray=False) for _ in self.times], width=2048, height=1024)))
        keeps = self.application != (self.fault == "timeline_other_way")
        if self.readings and keeps:
            directory = Path(self.environment["HM_OUTPUT_WORK_DIR"]) / self.name
            directory.mkdir(parents=True, exist_ok=True)
            path = directory / (self.name + "_scoreboard-1.jsonl")
            kept = self.readings[:-1] if self.fault == "timeline_short" else self.readings
            header = dict(schema="hstream-scoreboard-timeline-v1", game_id=self.name, start_time_ms=0)
            path.write_text("".join(line + "\n" for line in [json.dumps(header)] + kept))
            say("Scoreboard timeline: %d readings in %s\n" % (len(kept), path))
        self.leave(0)

    def play(self):
        no_prompts, detached = self.unattended()
        in_use = self.shows() or self.layout()
        # A managed run of a game that has no state directory is refused by that name, ahead of every question
        # of a scoreboard and whatever the launch's board is: the application asks it of what the launch records.
        if (self.application and self.environment.get("HSTREAM_JOB_MANIFEST") and not self.state.exists() and
                self.fault != "managed_new_played"):
            self.refuse("a managed run of a game that has no state directory (%s)" % self.state)
        # A turn on Program's line retires the corners the game has saved: the launch is asked as one without.
        retires = self.turns() and not self.panorama
        if self.application and in_use and retires and self.fault == "turn_page_refused" and (
                self.sinks != {"FAKE"}) and not (no_prompts or detached):
            # A faulty application refuses the page behind a turn under an archive or a preview.
            self.refuse("selecting the scoreboard's corners behind a turn of the saved output, with an archive or "
                        "a preview on the launch")
        if self.application and in_use and (self.corners() is None or retires):
            # What would end the launch at its first picture is refused before the game is claimed.
            if self.layout() and (no_prompts or detached) and self.fault != "first_picture_plays":
                self.refuse(UNSELECTED)
            if not (no_prompts or detached) and self.bind_refused():
                self.refuse(BIND_HOST)
            # The page behind a calibration in a managed run: refused by name before the claim, but under a
            # preview behind a calibration made in passes, where it is played, a turn's mask among those
            # calibrations. The sentence ends with which of the two it refuses. A faulty application refuses
            # the page behind a turn under a preview too.
            played = "RENDER" in self.sinks and self.in_passes() and not (
                retires and self.fault == "managed_turn_refused")
            if (not (no_prompts or detached) and self.environment.get("HSTREAM_JOB_MANIFEST") and
                    self.calibrates_first() and not played and self.fault != "managed_page_played"):
                if self.fault == "managed_refused_otherwise":
                    # A faulty application refuses the launch, in another sentence.
                    self.refuse("a managed run of a game that would be calibrated first")
                if self.fault == "managed_refusal_writes":
                    # A faulty application writes the game before it refuses the launch.
                    harness.write_scoreboard_corners(self.config, ZEROS)
                self.refuse((MANAGED_TURN_PAGE if retires else MANAGED_PAGE) % (
                    self.name, MANAGED_IN_ITS_GRAPH if "RENDER" in self.sinks else MANAGED_WITHOUT_PREVIEW))
        # A faulty launcher refuses the page behind a turn in a managed run under a preview, which either
        # program plays.
        if (not self.application and in_use and retires and self.environment.get("HSTREAM_JOB_MANIFEST") and
                "RENDER" in self.sinks and self.fault == "managed_turn_refused"):
            sys.stderr.write("hstream-cli: INVALID_ARGUMENT: AMD Program asks for no scoreboard corners behind a "
                             "turn in a managed run\n")
            self.leave(1)
        # A new alignment made in the launch's own graph over four real corners, ahead of which the
        # configurator takes nothing out of its document: the application refuses it by name before the claim.
        # A faulty one refuses every new alignment in the launch's own graph over corners; the launcher
        # removes what depends on the alignment first, solves and asks, and a faulty one refuses as the
        # application does.
        reason, taken_out = self.solves()
        over_corners = (in_use and reason is not None and self.config.exists() and self.first_frame() and
                        self.corners() not in (None, ZEROS))
        refuses = (self.application and (not taken_out or self.fault == "retiring_refused") and
                   self.fault != "handed_played") or (not self.application and not taken_out and
                                                      self.fault == "handed_other_way")
        if over_corners and refuses:
            # A faulty application gives the refusal another reason for the solve than its own.
            self.refuse(HANDED % (self.name, "--force-reconfigure" if self.fault == "handed_other_reason" else reason))
        # A faulty application refuses the layout's variable on a launch that turns the saved output.
        if self.application and self.turns() and self.frames is not None and self.fault == "turn_refused":
            self.refuse("the picture a paused run keeps for the scoreboard's layout "
                        "(HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR) on a launch that turns the saved output")
        # The launcher admits a launch as its default runner does, which has no stitched archive: Program's
        # line with that archive is refused as written unless the launch asks for the shared graph by name.
        if (not self.application and not self.panorama and "ENCODE_STITCHED_FILE" in self.sinks and
                self.environment.get("HSTREAM_AMD_PROGRAM_RUNNER") != "streaming" and
                self.fault != "stitched_admitted"):
            sys.stderr.write("hstream-cli: INVALID_ARGUMENT: AMD Program has no stitched archive sink\n")
            # A faulty launcher refuses the line with another status.
            self.leave(2 if self.fault == "stitched_refused_otherwise" else 1)
        stale = dig(self.overlay, "rink.stitched_output_generation")
        if not self.application and stale is not None and stale != self.generation() and self.fault != "stale_played":
            sys.stderr.write("hstream-cli: FAILED_PRECONDITION: The launch's scoreboard corners belongs to another "
                             "stitched output\n")
            self.leave(1)
        self.state.mkdir(parents=True, exist_ok=True)
        self.claim.write_text("owner: stand-in\n")
        if self.scale_refused():
            # The configurator's first step once the game is claimed: nothing of the game is written.
            if self.fault == "scale_writes":
                self.config.write_text(self.config.read_text() + "# written\n")
            if self.application:
                sys.stderr.write("INVALID_ARGUMENT: %s\n" % ("Scoreboard scale" if self.fault == "scale_unsaid"
                                                             else "Scoreboard scale must be finite and positive"))
                self.leave(3)
            sys.stderr.write("hstream-cli: INVALID_ARGUMENT: Scoreboard scale must be positive\n")
            self.leave(1)
        if self.fault == "miopen_error":
            say("MIOpen Error: unable to open database file\n")
        if self.fault == "error_line":
            say("ERROR from element multi_src_bin: stand-in\n")
        self.calibrate()
        # The launcher's two graphs, chosen once the game is calibrated: the shared graph where the launch
        # asks for it by name or draws or reads a board without corners, which only that graph's cropper can
        # ask for; its default runner otherwise. The application has the one graph.
        named = self.environment.get("HSTREAM_AMD_PROGRAM_RUNNER") == "streaming" and self.fault != "runner_unheard"
        self.default_runner = (not self.application and not self.panorama and not named and
                               not (in_use and self.corners() is None))
        self.first = int(Fraction(self.start) * 10**9) + self.told.get("phase_ns", 0)
        pairs = None if self.limit is None else math.ceil(self.limit * self.rate)
        # A short run takes longer a pair, so that a case can talk to it before it has ended.
        pace = self.pace if pairs is None or pairs > 100 else max(self.pace, self.told.get("short_pace", 0.015))
        if self.fault == "pairs_before_page":
            self.emit()
        while not self.stopped and (pairs is None or len(self.times) < pairs):
            self.serve()
            while self.paused and not self.stopped:
                self.serve()
                time.sleep(0.002)
            if self.stopped:
                break
            self.cropper()
            self.reads_commands()
            if self.stands and not self.stopped:
                # A run that stands paused: its position does not move, and a timed run's watch ends it,
                # here at once and in a program after a minute. The pair that waited comes out as it ends.
                sys.stderr.write("Timed run saw no video-time progress for 60 wall-clock seconds; stopping\n")
                sys.stderr.flush()
                self.emit()
                break
            if self.stopped:
                # The pair that waited behind the page is finished.
                if self.fault != "stop_drops_pair":
                    self.emit()
                break
            self.emit()
            time.sleep(pace)
        self.finish()


def main():
    told = json.loads(os.environ["SCOREBOARD_STAND_IN"])
    Run(told, sys.argv[1:]).play()


if __name__ == "__main__":
    main()
