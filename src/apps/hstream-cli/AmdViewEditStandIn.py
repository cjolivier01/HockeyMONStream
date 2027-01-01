#!/usr/bin/env python3
"""A stand-in for the two programs the view edit's cases play (AmdViewEditCases.py): the calibration's and
the prompts' stand-in (AmdCalibrationStandIn.py, AmdPromptStandIn.py) with what a view edit adds.

A game whose saved state holds a request to frame its alignment again is framed again: the stages `canvas`
and `projection` and none of a solve's; the tool `pano_modify`, which is run where its variable names a
program (HM_PANO_MODIFY), so that a case's wrapper holds it and a case's failing tool fails it; under the
saved review, the leveling's and the crop's prompts; then every map, the seam, the panorama, the optimized
project, the provenance and the identity written anew, with the input project, both stills and the control
points as they were; the calibration saved as complete under the request's owner, the request gone; the mask
made where the line makes one; and the playback. A stop or a failing tool leaves everything as it was.
The application plays a saved request as it was saved: a line that names a canvas width names the width the
request asks for, or the launch is refused by name before the game is claimed.

The canvas width by the line, on a game whose calibration is saved complete with no request. The launcher
goes by the maps: where they are of another width it calibrates again under a new owner, and else it plays.
The application's configurator goes by the layers below the line: where the line's two filters are the
game's own (the settings' where they name them, else both off, as the baseline has them) and its width is
not the game's own settings' (none: 0) or not the maps', it stages a request itself, under a new owner or the
line's, with the width written into the game's settings, and frames the saved alignment again, so that the
same line then plays; a launch that is stopped inside that leaves the request, and the same line is then the
request's own. A solve whose canvas a width limit narrows runs `pano_modify` too, where its variable names a
program: a stop there ends the solve with nothing made. Where the filters are not the game's own and the maps
do not fit the launch, the
application's start-up refuses the launch by name. The two programs ask two questions of the saved maps: the
launcher whether they fit the launch's limit (`fits`), the configurator whether their record names the
launch's number. A line that names no width over maps a limit narrowed does not fit: the launcher makes
the alignment again from its input at the whole canvas, and the application frames the saved alignment
again to the whole canvas. On a game with no saved state the application makes the
alignment again at that width. A calibration writes the filters its line named into the game's settings
only where they are not the ones a game's file reads by itself (both on): so the launcher's own test line's
are not written, and the game's own layers then give both off; the base's line's (both off) are written.

A BOARD THAT IS DRAWN (a line that does not switch the scoreboard off, which every other line of the cases
does). A calibration that makes a new view retires the corners the game's file holds, the four zeros among
them, where it publishes the view: a solve, and a view framed again, whether the launch draws a board or not.
A Program that draws one then finds none at its first picture and asks at the selector's page
(AmdScoreboardStandIn.py's), behind its restart's record and ahead of every pair: the launch stands there
until the page is answered, says the record of the selection, and plays. That is the launcher's whatever the
corners were, since it calibrates in passes, and the application's where the view is framed in passes or the
launch's settings held no four real points. Where the application frames the view in the graph the line asks
for (a rink mask of the first frame) and the settings hold four real points, the cropper of that graph would
be handed them at the launch and keep them: the application refuses that launch by name before it takes the
game.

A PAUSE UNDER THE SCOREBOARD LAYOUT'S VARIABLE (a launch that is sent commands: the calibration's stand-in
plays it, and keeps the picture inside the corners the game's file holds). Behind a view framed again the
file holds none, and the application's cropper, which was handed none at the launch, keeps a description
with its own sentence and no picture (the views' `paused_layout`). A faulty program keeps nothing there,
keeps a picture all the same, as a cropper that was handed the corners of the view the launch replaced would,
or keeps another sentence. (The application refuses the launch that would hand its cropper such corners
before it takes the game, with the board off too: no case of this file makes that launch.)

`told` (VIEW_STAND_IN, JSON) is the prompts' stand-in's with `views`, the cases' own table for the role, and
a `fault` of this file's or of the two below it.
"""

import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import time
import uuid
import zlib

import AmdCalibrationStandIn as base
import AmdPromptStandIn as prompted
import AmdScoreboardStandIn as scoreboard
from AmdCalibrationStandIn import ALIGNMENT, MASK, Stopped, say

OPTIMIZED = "autooptimiser_out.pto"
# What a reframe writes anew, beside the identity.
REMADE = ["mapping_0000.tif", "mapping_0001.tif", "mapping_0000_x.tif", "mapping_0000_y.tif", "mapping_0001_x.tif",
          "mapping_0001_y.tif", "seam_file.png", "panorama.tif", "stitching_canvas_provenance"]
IDENTITY = "stitching_generation_id"
# The width of this stand-in's whole canvas, about the reference game's: a width limit below it narrows the
# maps, as each of the cases' limits does.
SOURCE = 16556
# The picture the selector's page shows, and the four zeros that switch a board off.
STILL = "s.png"
ZEROS = [[0, 0]] * 4
# The application's refusal of a view framed in the launch's own graph over four real corners.
OWN_GRAPH_CORNERS = (
    "The AMD application does not yet support selecting the scoreboard's corners behind a view framed again in the "
    "launch's own graph: %s would be framed again in the graph the launch asks for, and the cropper of that graph "
    "is handed, at the launch, the corners the launch's settings hold for the view it replaces: it would ask "
    "nobody, and draw or read the scoreboard at them; frame the view with a rink mask of a selected time, which is "
    "made in passes, or from settings that hold no corners (hm::application::StartUp)")
# What the launcher's own runner keeps at a pause over a game without corners, on Program's line: no case of
# this file pauses the launcher (the window's cases do).
LAUNCHERS_LAYOUT = "Select the scoreboard corners for this recording."


class Selector:
    """What the selector's page asks of the launch that opened it (AmdScoreboardStandIn.Page)."""

    def __init__(self, launch):
        self.launch, self.snapshot = launch, launch.state / STILL

    def draft(self):
        return dict(message="Review the corners, then save the selection.", points=[])

    def take(self, points):
        # The corners saved are the ones the operator chose. A faulty program saves none.
        launch = self.launch
        if launch.fault == "page_unsaved":
            return True
        saved = launch.saved()
        saved.setdefault("rink", {}).setdefault("scoreboard", {})["perspective_polygon"] = points
        launch.write(saved)
        return True

    def declined(self):
        return None


class Launch(prompted.Launch):
    def __init__(self, arguments, told):
        super().__init__(arguments, told)
        self.views = told["views"]
        self.reframed = False
        self.cancelled = False
        # The board is drawn unless the line switches it off. `handed`: a faulty application framed a view in
        # the launch's own graph over four real corners, and its cropper keeps them.
        self.board = self.options.get("pipeline.hmplaycropper.show-scoreboard") != "0"
        self.handed = False

    def corners(self, saved):
        return ((saved.get("rink") or {}).get("scoreboard") or {}).get("perspective_polygon")

    def retire(self, saved):
        """A calibration that publishes a new view retires the corners the game's file holds with the output
        they were chosen on, the four zeros among them: the key is left with no value. A faulty program
        keeps the ones the file held."""
        board = saved.setdefault("rink", {}).setdefault("scoreboard", {})
        if self.fault != "view_keeps_corners" or "perspective_polygon" not in board:
            board["perspective_polygon"] = None

    def play_commanded(self, first):
        """The calibration's stand-in's run that is sent commands, which says the pairs of its line's limit. A
        graph the application keeps is not bounded by a count of pairs: it says some more, as its run that is
        sent no command does. A faulty application says the limit's."""
        own, stays = self.own_graph("solve")
        if not (own and stays and self.application != (self.fault in ("kept_at_limit", "kept_past_limit"))):
            return super().play_commanded(first)
        limit = self.values.get("time-limit", "0.25")
        pairs = math.ceil(float(limit) * 10**9 / base.PERIOD) + 7
        self.values["time-limit"] = repr((pairs - 0.5) * base.PERIOD / 10**9)
        try:
            return super().play_commanded(first)
        finally:
            self.values["time-limit"] = limit

    def keeps_for_the_layout(self, generation):
        """What a pause of the process keeps for the scoreboard layout's editor, where the launch is given the
        directory. Over corners the game's file holds, the calibration's stand-in's picture. Over none, which
        is what a view framed again leaves of the file: a description with the sentence of the program's own
        owner of the layout's picture, and no picture. A faulty program keeps nothing, keeps a picture all the
        same, keeps another owner's sentence, or names another pause."""
        directory = os.environ.get("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR")
        held = self.corners(self.saved())
        if not directory or (held and held != ZEROS):
            return super().keeps_for_the_layout(generation)
        if self.fault == "layout_keeps_nothing":
            return None
        # A description names the pause it is kept at; a faulty program names another.
        described = dict(version=1, generation="7" if self.fault == "layout_other_number" else str(generation))
        if self.fault == "layout_keeps_picture":
            width, height = 200, 100
            described.update(width=width, height=height, time_ns="0", flip_horizontal=False, flip_vertical=False,
                             source="stitched")
            header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
            chunk = b"IHDR" + header
            (Path(directory) / "frame.png").write_bytes(
                b"\x89PNG\r\n\x1a\n" + struct.pack(">I", len(header)) + chunk + struct.pack(">I", zlib.crc32(chunk)))
        elif self.fault == "layout_other_sentence":
            described["error"] = "Waiting for a current scoreboard frame."
        else:
            described["error"] = self.views["paused_layout"] or LAUNCHERS_LAYOUT
        (Path(directory) / "frame.json").write_text(json.dumps(described))
        return None

    def board_asks(self, said, pair):
        """The playback's first picture of a launch that draws its board, ahead of its channel's first picture
        and of its first pair, whose record is `pair` where the launch shows no channel: where the game's file
        holds no corners and somebody is there to ask, the selector's page, stood at until it is answered, and
        the record of the selection. A faulty program asks nobody, or says that pair while the page stands.
        Returns whether the pair was said here."""
        saved = self.saved()
        attended = os.environ.get("HM_NO_SCOREBOARD") != "1" and os.environ.get("HSTREAM_PROGRAM_BATCH") != "1"
        if self.handed or self.corners(saved) or not attended or self.fault == "no_page":
            return False
        (self.state / STILL).write_bytes(scoreboard.snapshot(*scoreboard.CANVAS))
        page = scoreboard.Page(Selector(self))
        try:
            sys.stdout.flush()
            sys.stderr.write("Scoreboard corners are not configured. Open this private, expiring URL:\n"
                             "  %s/?token=%s\n" % (page.origin, page.token))
            sys.stderr.flush()
            early = self.fault == "pair_at_page" and pair is not None
            if early:
                said(pair)
            while page.answer is None:
                # The launch's stop is looked for while the page stands.
                self.wait()
                time.sleep(0.005)
        finally:
            page.close()
        identity = self.state / IDENTITY
        said("Loaded scoreboard perspective polygon from config reload")
        said("HSTREAM_SCOREBOARD_SELECTION status=committed generation=%s" % (
            identity.read_text().strip() if identity.exists() else "none"))
        return early

    def played(self):
        """The calibration's and the prompts' run, with the board's first picture ahead of the playback's
        first pair."""
        if not self.board:
            return super().run()
        said, asked = base.say, [False]

        def say_with_the_page(text):
            # The page stands ahead of the channel's first picture, where the launch shows one, and of the
            # first pair. A faulty program shows its channel's picture first.
            shown = text.startswith("HSTREAM_PREVIEW channel=") and " status=ready " in text
            if shown and not asked[0] and self.fault != "ready_before_page":
                asked[0] = True
                self.board_asks(said, None)
            if text.startswith("HSTREAM_AMD_FRAME ") and not asked[0]:
                asked[0] = True
                if self.board_asks(said, text):
                    return None
            return said(text)

        base.say = say_with_the_page
        try:
            return super().run()
        finally:
            base.say = said

    def calibration(self, saved):
        return (saved.get("hstream_ui") or {}).get("stitching_calibration") or {}

    def made_width(self):
        """The width limit the saved maps were made for, or nothing."""
        record = self.state / "stitching_canvas_provenance"
        if not record.exists():
            return None
        for line in record.read_text().splitlines():
            if line.startswith("max-output-width="):
                return line.partition("=")[2]
        return None

    def own_filters(self, saved):
        """The two filters as the layers below the line give them: the game's own settings', else the
        baseline's, which has both off."""
        own = (saved.get("stitching") or {}).get("control_point_filtering")
        return list(own) if own is not None else [False, False]

    def fits(self, width, made):
        """Whether maps made under the limit `made` fit a launch whose limit is `width`, as the launcher asks
        it: the canvas is no wider than the launch's limit, and where the maps' own limit narrowed them the
        launch's is that limit. This stand-in's whole canvas is SOURCE wide: a limit at or above it narrows
        nothing."""
        width, made = int(width), int(made)
        narrowed = 0 < made < SOURCE
        canvas = made if narrowed else SOURCE
        if self.fault == "unnamed_fits" and width == 0:
            return True
        return (width == 0 or canvas <= width) and (not narrowed or width == made)

    def plan(self, saved):
        calibration = self.calibration(saved)
        request = calibration.get("reframe")
        if request and "force-reconfigure" in self.flags:
            # A forced line cancels the request first and makes the alignment again whole.
            if not self.cancelled:
                return "cancel", None
            request = None
        if request:
            # Whose the request is: the line's owner, else the pending state's own.
            owner = self.expected_owner() or (
                calibration.get("invalidation_id") if calibration.get("status") == "pending" else None)
            if owner != request.get("desired_owner"):
                words = "The pending view edit belongs to a different calibration owner"
                if self.application:
                    return "refuse", (78, "The AMD application does not yet support calibrating a game whose view "
                                          "edit is pending: %s (hm::application::StartUp)" % words)
                return "refuse", (1, "hstream-cli: ABORTED: " + words)
            # The application plays a saved request as it was saved: a width the line names is the request's
            # own, and another is refused by name. A faulty one refuses the request's own width too.
            named = self.options.get("stitching.max_output_width")
            asked = str((request.get("desired_view") or {}).get("max_output_width") or 0)
            if self.application and named is not None and (named != asked or self.fault == "own_width_refused"):
                return "refuse", (78, "The AMD application does not yet support calibrating a game whose view edit "
                                      "is pending: %s saves a request to frame its alignment again "
                                      "(hstream_ui.stitching_calibration.reframe), and the launch's options or "
                                      "overlay name another canvas width than the request's "
                                      "(stitching.max_output_width: %s, the request's %s), for which the "
                                      "configurator would stage the request again: a saved request is played as "
                                      "it was saved (hm::application::StartUp)" % (self.game.name, named, asked))
            return "reframe", request["desired_owner"]
        width, made = self.options.get("stitching.max_output_width", "0"), self.made_width()
        present = all((self.state / name).exists() for name in ALIGNMENT)
        plain = "force-reconfigure" not in self.flags and self.named_reference() is None
        if made is not None and present and plain and calibration.get("status") in (None, "complete"):
            # The launcher, and the configurator where it stages nothing, ask whether the maps fit the
            # launch; the configurator stages a view edit by the record's number.
            other = not self.fits(width, made)
            limits = width != made
            if self.fault == "limits_ignored":
                limits = False
            if not self.application:
                # The launcher goes by the maps: another width is a calibration under a new owner, whatever
                # the line's choices. A faulty one frames the saved alignment again.
                if other:
                    if self.fault == "width_other" and calibration.get("status") == "complete":
                        return "restage", str(uuid.uuid4())
                    return "solve", str(uuid.uuid4())
            elif not calibration:
                # A game with no saved state: the configurator stages nothing, and the maps are not the launch's.
                if other:
                    return "solve", None
            else:
                # The configurator goes by the layers below the line: the solve's choices, then the view.
                same = self.asks_as_the_layers() == self.own_filters(saved)
                own = str((saved.get("stitching") or {}).get("max_output_width") or 0)
                frames = same and (width != own or limits)
                if self.fault == "same_plays":
                    frames = same and limits
                if frames:
                    if self.fault == "width_other":
                        return "solve", str(uuid.uuid4())
                    # Under a new owner, or the line's. A faulty one stages the view under the owner the game
                    # had.
                    if self.fault == "staged_owner_kept":
                        return "restage", calibration.get("invalidation_id")
                    return "restage", self.expected_owner() or str(uuid.uuid4())
                if other:
                    if self.fault == "choice_solves":
                        return "solve", str(uuid.uuid4())
                    return "refuse", (78, "The AMD application does not yet support calibrating: the AMD launcher "
                                          "would calibrate %s before it plays Program (the saved maps are of "
                                          "another canvas width), and a choice of the solve is not the game's own "
                                          "(hm::application::StartUp)" % self.game.name)
        return super().plan(saved)

    def tool(self):
        """`pano_modify`: the program its variable names, run to its end; a stop ends it. Returns its status,
        or 0 where the variable names none."""
        named = os.environ.get("HM_PANO_MODIFY")
        if not named:
            return 0
        process = subprocess.Popen([named, "--stand-in"], stdin=subprocess.DEVNULL)
        try:
            while process.poll() is None:
                self.wait()
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
        return process.returncode

    def solve(self, saved, owner):
        """A solve sizes its canvas with `pano_modify` as a reframe does, behind its optimizer: the tool is
        run there where its variable names a program, so that a case's wrapper holds it; a stop there ends
        the solve with nothing made."""
        self.solving = True
        try:
            made = super().solve(saved, owner)
        finally:
            self.solving = False
        self.retire(saved)
        return made

    def record(self, stage, status, message):
        super().record(stage, status, message)
        if getattr(self, "solving", False) and (stage, status) == ("optimizer", "complete"):
            failed = self.tool()
            if failed != 0:
                code, said = self.views["tool_fails"]
                if said:
                    say("HSTREAM_CALIBRATION stage=canvas status=failed message=INTERNAL: Command failed with exit "
                        "code %d" % failed)
                say("hstream-cli: INTERNAL: Command failed with exit code %d" % failed)
                raise SystemExit(code)

    def reframe(self, saved, owner):
        """Frames the saved alignment again and saves the calibration as complete under `owner`."""
        calibration = saved["hstream_ui"]["stitching_calibration"]
        request = calibration["reframe"]
        if self.fault == "reframe_solves":
            for stage in ("input", "features"):
                self.record(stage, "started", "working")
                self.record(stage, "complete", "done")
        if self.fault == "solver_called" and os.environ.get("HM_PTO_GEN"):
            subprocess.run([os.environ["HM_PTO_GEN"]], stdin=subprocess.DEVNULL, check=False)
        self.record("canvas", "started", "Reusing saved alignment to generate the edited view")
        if self.fault == "stop_changes":
            (self.state / REMADE[0]).write_text("half a view\n")
        if self.fault == "stop_drops_request":
            calibration.pop("reframe")
            self.write(saved)
            calibration["reframe"] = request
        if self.fault == "stop_completes":
            # A faulty program says the calibration complete before its view is made.
            pending = {key: calibration.get(key) for key in ("status", "stale_from")}
            calibration["status"] = "complete"
            calibration.pop("stale_from", None)
            self.write(saved)
            calibration.update(pending)
        status = self.tool()
        if status != 0 and self.fault != "tool_ignored":
            code, said = self.views["tool_fails"]
            if said:
                say("HSTREAM_CALIBRATION stage=canvas status=failed message=INTERNAL: Command failed with exit code "
                    "%d" % status)
            say("hstream-cli: INTERNAL: Command failed with exit code %d" % status)
            return code
        # The review of a view: the leveling's and the crop's prompts, where the saved state asks for it.
        if calibration.get("review_pending") in (True, "true") and self.fault != "review_unasked":
            self.solve_prompts(saved)
        self.record("canvas", "complete", "done")
        self.record("projection", "started", "working")
        self.record("projection", "complete", "done")
        view = request.get("desired_view") or {}
        width = str(view.get("max_output_width") or 0)
        stamp = uuid.uuid4().hex
        # A reframe of the view the game had writes every file again all the same. A faulty program leaves the
        # two maps of such a view as they were.
        same_view = width == (self.made_width() or "0") and not view.get("projection")
        # The record names the width the view was framed at. A faulty program's names another.
        recorded = str(int(width) + 1) if self.fault == "recorded_width_other" else width
        for name in REMADE:
            if self.fault == "view_keeps_maps" and name.startswith("mapping_0000"):
                continue
            if self.fault == "same_view_untouched" and same_view and name in base.MAPS:
                continue
            # Two programs frame one request alike: what each writes of a view is the view's alone.
            text = "%s of the view %s\n" % (name, json.dumps(view, sort_keys=True))
            if name == "stitching_canvas_provenance":
                text = "version=2\nmax-output-width=%s\ncanvas-width=%s\ncanvas-height=1000\nprojection=%s\n" % (
                    recorded, width, view.get("projection", ""))
            elif self.fault == "programs_differ" and self.application and name == "seam_file.png":
                text = "%s as the application alone writes it\n" % name
            (self.state / name).write_text(text)
        (self.state / IDENTITY).write_text(stamp)
        # The input project and both stills are the alignment's and stay as they were. A faulty program writes
        # one of them again.
        for fault, name in (("reframe_changes_project", "hm_project.pto"), ("reframe_changes_still", "left.png")):
            if self.fault == fault:
                (self.state / name).write_text("%s of the view %s\n" % (name, stamp))
        points = (self.state / OPTIMIZED).read_text() if (self.state / OPTIMIZED).exists() else "c n0 N1 x1 y1 X2 Y2\n"
        kept = [line for line in points.splitlines() if line.startswith(("c ", "i "))]
        if self.fault == "points_change":
            kept.append("c n0 N1 x9 y9 X9 Y9")
        (self.state / OPTIMIZED).write_text("p f%s w%s\n%s\n" % (view.get("projection", ""), width, "\n".join(kept)))
        calibration.update(status="complete", rink_mask_status="pending",
                           invalidation_id=str(uuid.uuid4()) if self.fault == "owner_other" else owner)
        for key in ("stale_from", "artifacts_invalidated", "review_pending"):
            calibration.pop(key, None)
        if self.fault != "request_left":
            calibration.pop("reframe")
        if self.fault != "width_unsaved":
            saved.setdefault("stitching", {})["max_output_width"] = int(width)
        self.retire(saved)
        self.write(saved)
        return None

    def run(self):
        saved = self.saved()
        what, owner = self.plan(saved)
        if what == "cancel":
            calibration = saved["hstream_ui"]["stitching_calibration"]
            if self.fault != "forced_keeps_request":
                calibration.pop("reframe")
            calibration["artifacts_invalidated"] = False
            self.write(saved)
            self.cancelled = True
            return self.played()
        if what not in ("reframe", "restage"):
            return self.played()
        # A view framed in the graph the line asks for, over four real corners: the cropper of that graph
        # would be handed them at the launch. The application refuses the launch before it takes the game; a
        # faulty one frames the view and plays at them, asking nobody.
        held = self.corners(saved)
        if self.application and self.board and self.own_graph("solve")[0] and held and held != ZEROS:
            if self.fault != "own_corners_played":
                say(OWN_GRAPH_CORNERS % self.game.name)
                return 78
            self.handed = True
        # The application plays a view edit with the scoreboard layout's variable, which the desktop sets on
        # every launch of the native runner. A faulty one refuses it there.
        frames = os.environ.get("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR")
        if self.application and self.fault == "layout_refused" and frames:
            say("The AMD application does not yet support the picture a paused run keeps for the scoreboard's "
                "layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR) on a launch that frames the saved alignment again "
                "(hm::application::StartUp)")
            return 78
        self.take()
        # A graph that frames a view again has every output closed. A faulty one writes an archive there, which
        # a stop or a failing tool then leaves.
        if self.fault == "reframe_writes" and "ENCODE_FILE" in self.sinks():
            self.archive("retired_output.mkv", 0)
        try:
            if what == "restage":
                # The configurator publishes the request itself: the game pending from the stage that frames.
                calibration = saved["hstream_ui"]["stitching_calibration"]
                calibration.update(status="pending", stale_from="canvas", artifacts_invalidated=True,
                                   rink_mask_status="pending", invalidation_id=owner)
                width = int(self.options.get("stitching.max_output_width", 0))
                calibration["reframe"] = dict(
                    version=1, source_generation=(self.state / IDENTITY).read_text(),
                    source_owner=(calibration.get("backend_generation") or {}).get("invalidation_id", "solve"),
                    desired_owner=owner, source_diagnostics="", desired_view=dict(max_output_width=width))
                # The width the launch asks for is written into the game's own settings with the request.
                if self.fault != "width_unsaved":
                    saved.setdefault("stitching", {})["max_output_width"] = width
                self.write(saved)
            failed = self.reframe(saved, owner)
            if failed is not None:
                return failed
        except Stopped as stopped:
            if self.fault == "failed_on_stop":
                say("HSTREAM_CALIBRATION stage=canvas status=failed message=Stopped")
            say("CANCELLED: Stitching calibration cancelled")
            return stopped.status
        finally:
            self.give_back()
        # The mask where the line makes one, the completion and the playback are the calibration's own: a
        # solve whose alignment is already made.
        self.reframed = True
        self.solve = lambda *_: None
        # Under the owner the reframe saved the calibration with, which a faulty one made another's.
        saved_under = self.calibration(self.saved()).get("invalidation_id")
        self.plan = lambda _: ("solve", saved_under)
        # The application says in its restart's own record what became of a graph it calibrated in: `kept`
        # where it goes on playing in it, `rebuild` where it made the graph again. Of passes of their own it
        # says no such record, and the launcher, which calibrates in passes, says none. A faulty application
        # says that it made again a graph it keeps.
        own, stays = self.own_graph("solve")
        if self.application and own:
            say("HSTREAM_TIMING scope=calibration step=restart ms=0.0 detail=%s" % (
                "kept" if stays and self.fault != "graph_rebuilt" else "rebuild"))
        status = self.played()
        if status == 0 and not self.makes_mask():
            # What the saved state says of a mask the line did not make: each program's own word.
            after = self.saved()
            word = self.views["mask_after"]
            if self.fault == "mask_after_other":
                word = "pending" if word == "omitted" else "omitted"
            after["hstream_ui"]["stitching_calibration"]["rink_mask_status"] = word
            self.write(after)
        return status


def main():
    told = json.loads(os.environ["VIEW_STAND_IN"])
    launch = Launch(sys.argv[1:], told)
    status = launch.run()
    if status == 0:
        prompted.recorded(launch)
    prompted.kept_frame(launch)
    return status


if __name__ == "__main__":
    sys.exit(main())
