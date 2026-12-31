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

Another canvas width by the line than the one the saved maps were made for, on a game that is calibrated:
the launcher calibrates again under a new owner; the application stages a request itself, under a new owner
or the line's, and frames the saved alignment again, where the game's calibration is saved as complete; on a
game with no saved state it makes the alignment again at that width.

`told` (VIEW_STAND_IN, JSON) is the prompts' stand-in's with `views`, the cases' own table for the role, and
a `fault` of this file's or of the two below it.
"""

import json
import os
from pathlib import Path
import subprocess
import sys
import time
import uuid

import AmdCalibrationStandIn as base
import AmdPromptStandIn as prompted
from AmdCalibrationStandIn import ALIGNMENT, MASK, Stopped, say

OPTIMIZED = "autooptimiser_out.pto"
# What a reframe writes anew, beside the identity.
REMADE = ["mapping_0000.tif", "mapping_0001.tif", "mapping_0000_x.tif", "mapping_0000_y.tif", "mapping_0001_x.tif",
          "mapping_0001_y.tif", "seam_file.png", "panorama.tif", "stitching_canvas_provenance"]
IDENTITY = "stitching_generation_id"


class Launch(prompted.Launch):
    def __init__(self, arguments, told):
        super().__init__(arguments, told)
        self.views = told["views"]
        self.reframed = False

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

    def plan(self, saved):
        calibration = self.calibration(saved)
        request = calibration.get("reframe")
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
            return "reframe", request["desired_owner"]
        width, made = self.options.get("stitching.max_output_width"), self.made_width()
        present = all((self.state / name).exists() for name in ALIGNMENT)
        if (width and made and width != made and present and "force-reconfigure" not in self.flags and
                calibration.get("status") in (None, "complete") and self.named_reference() is None):
            answer = self.views["width"] if calibration else self.views["width_own"]
            reframes = bool(answer) and answer[0] == "reframes"
            if self.fault == "width_other":
                reframes = not reframes
            if reframes and calibration.get("status") == "complete":
                return "restage", self.expected_owner() or str(uuid.uuid4())
            # A game with a saved state is calibrated again under a new owner; one without, under none.
            return "solve", (str(uuid.uuid4()) if calibration else None)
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
        for name in REMADE:
            if self.fault == "view_keeps_maps" and name.startswith("mapping_0000"):
                continue
            # Two programs frame one request alike: what each writes of a view is the view's alone.
            text = "%s of the view %s\n" % (name, json.dumps(view, sort_keys=True))
            if name == "stitching_canvas_provenance":
                text = "version=2\nmax-output-width=%s\ncanvas-width=%s\ncanvas-height=1000\nprojection=%s\n" % (
                    width, width, view.get("projection", ""))
            elif self.fault == "programs_differ" and self.application and name == "seam_file.png":
                text = "%s as the application alone writes it\n" % name
            (self.state / name).write_text(text)
        (self.state / IDENTITY).write_text(stamp)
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
        saved.setdefault("stitching", {})["max_output_width"] = int(width)
        self.write(saved)
        return None

    def run(self):
        saved = self.saved()
        what, owner = self.plan(saved)
        if what not in ("reframe", "restage"):
            return super().run()
        self.take()
        try:
            if what == "restage":
                # The configurator publishes the request itself: the game pending from the stage that frames.
                calibration = saved["hstream_ui"]["stitching_calibration"]
                calibration.update(status="pending", stale_from="canvas", artifacts_invalidated=True,
                                   rink_mask_status="pending", invalidation_id=owner)
                calibration["reframe"] = dict(
                    version=1, source_generation=(self.state / IDENTITY).read_text(),
                    source_owner=(calibration.get("backend_generation") or {}).get("invalidation_id", "solve"),
                    desired_owner=owner, source_diagnostics="",
                    desired_view=dict(max_output_width=int(self.options["stitching.max_output_width"])))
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
        status = super().run()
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
    return Launch(sys.argv[1:], told).run()


if __name__ == "__main__":
    sys.exit(main())
