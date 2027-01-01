"""The view edit's cases on a stand-in program: no GPU, no recording, no desktop and no tool.

AmdViewEditCases.py is what says, on real hardware, that a saved view edit is played as a reframe of the saved
alignment: for the AMD launcher, and for the one application in its own role. This holds the cases themselves:
to a program that frames as each of the two does (AmdViewEditStandIn.py), which every case has to accept in
both roles, and to the same program doing one thing wrong, which the case named beside each fault has to
refuse, for the reason named. The staged states the cases are given are made here, as far as the cases and
the stand-in read one.
"""

import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import shlex
import sys
import tempfile

import yaml

START = "60"
# How long the page's operator holds an answer here: the cases' own is longer than a launch's waits.
HELD = 0.5
# The staged plans, as the cases' head lists them: each on maps made under a width limit of 2048, but `whole`,
# whose maps are of the whole canvas.
PLANS = dict(width=dict(max_output_width=1536),
             in_process=dict(projection="cylindrical", max_output_width=2048),
             tools=dict(projection="orthographic", max_output_width=2048),
             crop=dict(max_output_width=2048, crop=[0.1, 0.88, 0.2, 0.75]),
             leveling=dict(max_output_width=2048, rotation_degrees=[0, -30, 4.298]),
             whole=dict(projection="cylindrical"))


def cases():
    here = str(Path(__file__).parent)
    if here not in sys.path:
        sys.path.insert(0, here)
    spec = importlib.util.spec_from_file_location("view_cases", Path(__file__).with_name("AmdViewEditCases.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def finalizer(directory, name, fault=None):
    """A launcher for the finalizer's stand-in (AmdPromptStandIn.py --finalize), with one fault or none."""
    path = directory / name
    path.write_text("#!/bin/sh\nFINALIZER_FAULT={} exec {} -B {} --finalize \"$@\"\n".format(
        shlex.quote(fault or ""), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdPromptStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def program(directory, name, answers, views, application, fault=None):
    """A launcher for the stand-in in one role, with one fault or none."""
    told = dict(application=application, fault=fault, pace=0.01, answers=answers, views=views, restart_pause=0.3)
    path = directory / name
    path.write_text("#!/bin/sh\nVIEW_STAND_IN={} exec {} -B {} \"$@\"\n".format(
        shlex.quote(json.dumps(told)), shlex.quote(sys.executable),
        shlex.quote(str(Path(__file__).with_name("AmdViewEditStandIn.py")))))
    path.chmod(0o755)
    return str(path)


def staged_state(directory, plan, view):
    """A saved state as the desktop's Save leaves one, as far as the cases and the stand-in read it: a
    calibration that was complete, pending from the stage that frames under the request's owner, with its
    request; and the files a calibration publishes, each a text of its own."""
    state = directory / plan / "_hockeymon"
    state.mkdir(parents=True)
    owner, solve, generation = "view-" + plan, "solve-" + plan, "generation-" + plan
    # The limit the staged maps were made under, and their canvas: the base's 2048, or none and the whole canvas.
    made, canvas = (0, 11932) if plan == "whole" else (2048, 2048)
    claim = dict(invalidation_id=solve, stitch_frame_time="00:04:30", control_point_filtering=[False, False])
    request = dict(version=1, source_generation=generation, source_owner=solve, desired_owner=owner,
                   source_diagnostics="", source_solver=dict(control_points=500, frame_count=4),
                   source_view=dict(projection="general-panini", max_output_width=made),
                   source_backend_generation=dict(claim), desired_view=dict(view),
                   source_image_sha256=["0" * 64, "1" * 64])
    # The desktop's Save writes the edited view into the game's own settings: the width where the plan names one.
    named = {key: view[key] for key in ("max_output_width",) if key in view}
    saved = dict(
        game=dict(videos=dict(left=["a.mp4"], right=["b.mp4"]), stitching=dict(frame_offsets=dict(left=1.25, right=0))),
        stitching=dict(stitch_frame_time="00:04:30", mapping_backend="nona",
                       projection_framing=dict(auto_canvas=True, auto_crop=False, rotation_degrees=[0, -33.968, 4.298],
                                               crop=[0.24, 0.79, 0.48, 0.7]), **named),
        hstream_ui=dict(stitching_calibration=dict(
            status="pending", stale_from="canvas", artifacts_invalidated=True, rink_mask_status="pending",
            invalidation_id=owner, control_points=500, frame_count=4, backend_generation=claim, reframe=request)),
        rink=dict(mask_frame=dict(selection="-00:00:01", sources=["left", "right"]),
                  stitched_output_generation="the output of " + generation))
    (state / "config.yaml").write_text(yaml.safe_dump(saved, sort_keys=False, default_flow_style=False))
    for name in ("hm_project.pto", "mapping_0000.tif", "mapping_0001.tif", "mapping_0000_x.tif", "mapping_0000_y.tif",
                 "mapping_0001_x.tif", "mapping_0001_y.tif", "seam_file.png", "panorama.tif", "left.png", "right.png",
                 "rink_mask_0.png"):
        (state / name).write_text("%s of the solve %s\n" % (name, solve))
    (state / "autooptimiser_out.pto").write_text(
        "p f0 w11932\ni w7680 h4320 f3 v121 a0 b-0.01 c0 d0 e0 g0 t0 r0 p0 y-30\n"
        "i w7680 h4320 f3 v121 a0 b-0.01 c0 d0 e0 g0 t0 r0 p0 y30\nc n0 N1 x1 y1 X2 Y2\nc n0 N1 x3 y3 X4 Y4\n")
    (state / "stitching_canvas_provenance").write_text(
        "version=2\nmax-output-width=%d\ncanvas-width=%d\ncanvas-height=3186\ncontrol-point-filtering=0,0\n" % (
            made, canvas))
    (state / "stitching_generation_id").write_text(generation)


def main():
    module = cases()
    calibration = module.calibration
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    with tempfile.TemporaryDirectory(prefix="view-edit-case-") as scratch:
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
        staged = scratch / "staged"
        for plan, view in PLANS.items():
            staged_state(staged, plan, view)
        # An `ffprobe` that reads how many pictures the stand-in's archive says it holds.
        tools = scratch / "tools"
        tools.mkdir()
        ffprobe = tools / "ffprobe"
        ffprobe.write_text('#!/bin/sh\nfor last; do :; done\nsed -n "s/ pictures$//p" "$last"\n')
        ffprobe.chmod(0o755)
        os.environ["PATH"] = str(tools) + os.pathsep + os.environ.get("PATH", "")
        for name in ("HSTREAM_AMD_TEST_MODEL_CACHE", "HSTREAM_AMD_TEST_LOGS", "HSTREAM_AMD_TEST_KEEP",
                     "HM_PANO_MODIFY", "HM_PTO_GEN", "HM_AUTOOPTIMISER"):
            os.environ.pop(name, None)
        programs = scratch / "programs"
        programs.mkdir()
        count = [0]

        # What the stand-in reads of a role's answers in the calibration's table.
        read = ("state", "stale", "pending_owner", "interrupted", "mask_only", "forced_owner", "completed",
                "reference_edit", "past_end", "choice_edit", "reference_count", "maps_gone", "unmasked", "shown")

        def answers_of(role):
            return {key: calibration.ANSWERS[role][key] for key in read}

        def play(case, application, fault=None, control=None):
            count[0] += 1
            role = "one" if application else "launcher"
            # A fault named `finalizer:WHAT` is the finalizer's, and the program does nothing wrong.
            unpublished = fault.split(":", 1)[1] if fault and fault.startswith("finalizer:") else None
            fault = None if unpublished else fault
            cli = program(programs, "%s-%s-%d" % (role, fault or "plays", count[0]), answers_of(role),
                          module.ANSWERS[role], application, fault)
            # The one application's cases are given the launcher: for a game that begins from a calibration
            # the launcher saved, and for the copy of a staged request the launcher plays. The stand-in in
            # the launcher's role, which does nothing wrong.
            launcher = (program(programs, "premise-%d" % count[0], answers_of("launcher"), module.ANSWERS["launcher"],
                                False) if application else None)
            # A stand-in's pause is short: how long the process stands stopped, and how long it is then watched.
            context = module.Context(cli, application, source, START, scratch / ("run-%d" % count[0]),
                                     str(snapshot), patience=60, launcher=launcher, staged=str(staged),
                                     control=control, held=HELD,
                                     pace=calibration.Pace(still=0.2, quiet=0.2, settle=0.2, key_quiet=0.3),
                                     finalizer=finalizer(programs, "finalizer-%d" % count[0], unpublished))
            with contextlib.redirect_stdout(io.StringIO()):
                return module.play_case(context, case)

        def accepted(case, application, what, fault=None, control=None):
            try:
                return play(case, application, fault, control)
            except AssertionError as refused:
                expect(False, "%s: %s is accepted: %s" % (what, case, str(refused)[:1200]))
            return None

        def refused(fault, case, application, *named):
            role = "the one application" if application else "the launcher"
            try:
                play(case, application, fault)
            except AssertionError as error:
                said = str(error)
                expect(all(word in said for word in named),
                       "%s in %s's role: %s refuses it for %s: %s" % (fault, role, case, named, said[:700]))
            else:
                expect(False, "%s in %s's role: %s refuses it" % (fault, role, case))

        # A program that frames as each of the two does is accepted by every case, in the roles that play it.
        found = {}
        for case in module.CASES:
            for application in (False, True):
                role = "one" if application else "launcher"
                if case in module.NOT_PLAYED.get(role, {}):
                    continue
                found[case, role] = accepted(case, application, "the %s's role" % role)
        expect(len(module.CASES) == 37, "thirty-seven cases")
        expect(module.NOT_PLAYED == {"launcher": {"view_width_own": module.NOT_PLAYED["launcher"]["view_width_own"]}},
               "one case is the application's alone")
        try:
            play("view_width_own", False)
        except AssertionError as error:
            expect("not played by this program" in str(error) and "saves its state" in str(error),
                   "a case a role does not play is refused with its sentence")
        else:
            expect(False, "a case a role does not play is refused")

        # What a case found is each program's own where the table says so.
        def held(rows, which):
            for case, role, key, value in rows:
                got = (which.get((case, role)) or {}).get(key)
                expect(got == value, "%s by the %s: %s is %r, expected %r" % (case, role, key, got, value))

        widths = (("view_width", "launcher", "width", "solves"), ("view_width", "one", "width", "reframes"),
                  ("view_width_same", "launcher", "same", "plays"), ("view_width_same", "launcher", "again", "plays"),
                  ("view_width_same", "one", "same", "reframes"), ("view_width_same", "one", "again", "plays"),
                  ("view_width_unnamed", "launcher", "unnamed", "solves"),
                  ("view_width_unnamed", "one", "unnamed", "reframes"),
                  ("view_width_choice", "launcher", "choice", "solves"),
                  ("view_width_choice", "one", "choice", "refuses"))
        held((("class_leveling", "launcher", "mask", "omitted"), ("class_leveling", "one", "mask", "pending"),
              ("view_width_kept", "launcher", "width", "solves"), ("view_width_kept", "one", "width", "reframes"),
              # The pairs against the line's limit and the graph they were said in, each program's own: the
              # launcher's passes say the limit's, the graph the application keeps says more.
              ("view_width_kept", "launcher", "limit", 15), ("view_width_kept", "one", "limit", 15),
              ("view_width_kept", "launcher", "frames", 15), ("view_width_kept", "one", "frames", 22),
              ("view_width_kept", "launcher", "graph", "passes"), ("view_width_kept", "one", "graph", "kept"),
              # The same under a preview: the stitched monitor on the panorama's line, by a saved request and
              # by the line's width, and Program's preview.
              ("view_monitor_kept", "launcher", "limit", 15), ("view_monitor_kept", "one", "limit", 15),
              ("view_monitor_kept", "launcher", "frames", 15), ("view_monitor_kept", "one", "frames", 22),
              ("view_width_monitor_kept", "launcher", "width", "solves"),
              ("view_width_monitor_kept", "one", "width", "reframes"),
              ("view_width_monitor_kept", "launcher", "frames", 15), ("view_width_monitor_kept", "one", "frames", 22),
              ("view_width_kept_preview", "launcher", "width", "solves"),
              ("view_width_kept_preview", "one", "width", "reframes"),
              # The application's launch of it is two seconds long and is paused once under the scoreboard
              # layout's variable: it says its limit's pairs and some more, and its pause keeps the cropper's
              # sentence. The launcher's is a quarter of a second, with no pause.
              ("view_width_kept_preview", "launcher", "limit", 15), ("view_width_kept_preview", "one", "limit", 120),
              ("view_width_kept_preview", "launcher", "frames", 15), ("view_width_kept_preview", "one", "frames", 127),
              ("view_width_kept_preview", "launcher", "kept", None),
              ("view_width_kept_preview", "one", "kept", "Select the four scoreboard corners first."),
              # The width's line stopped inside what it makes, then the same line: the launcher calibrates
              # again, the application plays the request its configurator staged.
              ("view_width_stop", "launcher", "stopped", 130), ("view_width_stop", "one", "stopped", 1),
              ("view_width_stop", "launcher", "again", "solves"), ("view_width_stop", "one", "again", "reframes"),
              ("view_width_stop", "launcher", "frames", 15), ("view_width_stop", "one", "frames", 15),
              ("view_width_own", "one", "own", "solves"),
              ("view_stop", "launcher", "stopped", 130), ("view_stop", "one", "stopped", 1),
              ("view_tool_fails", "launcher", "failed", 1), ("view_tool_fails", "one", "failed", 13),
              ("view_review", "one", "prompts", ["leveling", "crop"]),
              ("view_forced", "launcher", "frames", 15), ("view_forced", "one", "frames", 15),
              ("view_saved", "one", "same", 13), ("class_tools", "one", "same", 9),
              ("view_saved", "one", "launcher_by", "a copy played here")) + widths, found)
        # A view framed in the launch's own graph before a board that is drawn. With no four real points in
        # the game's file both programs make the view and ask at one page, held open, with no pair ahead of its
        # answer: the application in the graph it keeps (more pairs than the line's limit) and in the graph it
        # makes again, the launcher in passes. With four real points the launcher solves and asks, and the
        # application refuses both launches.
        for case in ("view_own_page", "view_own_zeros"):
            for role, did, graphs, pairs in (("launcher", "solves", ("passes", "passes"), (15, 15)),
                                             ("one", "reframes", ("kept", "rebuild"), (22, 15))):
                got = found.get((case, role)) or {}
                for game, graph, frames in zip(("kept", "again"), graphs, pairs):
                    part = got.get(game) or {}
                    expect(part.get("did") == did and part.get("graph") == graph and part.get("frames") == frames
                           and part.get("limit") == 15
                           and part.get("page") == dict(line=part["page"]["line"], held=HELD, pairs_before_answer=0),
                           "%s by the %s, %s: %s" % (case, role, game, part))
        # A view framed in passes before a board that asks, on three sets of sinks: the page on each, by both
        # programs, the archives written and the preview's channel shown behind it. The application says how
        # many pictures the channel drew, and the launcher says no such count.
        for role, did, counts in (("launcher", "solves", False), ("one", "reframes", True)):
            got = found.get(("view_page_outputs", role)) or {}
            drew = (got.get("preview") or {}).get("drawn")
            expect(all((got.get(name) or {}).get("did") == did and (got.get(name) or {}).get("frames") == 15
                       and ((got.get(name) or {}).get("page") or {}).get("pairs_before_answer") == 0
                       for name in ("discards", "archives", "preview"))
                   and (got.get("archives") or {}).get("archives") and ((drew or 0) > 0 if counts else drew is None),
                   "view_page_outputs by the %s: %s" % (role, got))
        got = found.get(("view_own_corners", "launcher")) or {}
        expect(all((got.get(game) or {}).get("did") == "solves" and (got.get(game) or {}).get("page")
                   for game in ("kept", "again")), "view_own_corners by the launcher: %s" % got)
        got = found.get(("view_own_corners", "one")) or {}
        expect(all((got.get(game) or {}).get("did") == "refuses" and "page" not in (got.get(game) or {})
                   and (got.get(game) or {}).get("frames") == 0 for game in ("kept", "again")),
               "view_own_corners by the one application: %s" % got)
        for case in ("view_saved", "class_in_process", "class_tools", "class_crop", "class_leveling"):
            for role in ("launcher", "one"):
                expect((found.get((case, role)) or {}).get("frames") == 15, "%s by the %s plays" % (case, role))
            expect(len((found.get((case, "launcher")) or {}).get("published", {})) == 13,
                   "%s by the launcher says what it published" % case)
        # The base every staged request begins from, as the launcher's stand-in calibrates it: made into the
        # staged directory, where the width's cases then find it and begin from a copy.
        count[0] += 1
        context = module.Context(
            program(programs, "base-%d" % count[0], answers_of("launcher"), module.ANSWERS["launcher"], False), False,
            source, START, scratch / ("run-%d" % count[0]), str(snapshot), patience=60, staged=str(staged))
        with contextlib.redirect_stdout(io.StringIO()):
            made = module.make_base(context, staged / "base")
        saved = yaml.safe_load((staged / "base" / "_hockeymon" / "config.yaml").read_text())
        state = saved["hstream_ui"]["stitching_calibration"]
        expect(state["status"] == "complete" and state["invalidation_id"] == made["owner"],
               "the base is saved complete under its owner")
        expect((staged / "base" / "_hockeymon" / "mapping_0000.tif").is_file(), "the base holds its maps")
        expect((saved.get("stitching") or {}).get("control_point_filtering") == [False, False] and
               "max_output_width" not in (saved.get("stitching") or {}),
               "the base's settings name its two filters, both off, and no width")
        again = {}
        for case in ("view_width", "view_width_same", "view_width_unnamed", "view_width_choice"):
            for application in (False, True):
                again[case, "one" if application else "launcher"] = accepted(
                    case, application, "from the staged base, the %s's role" % ("one" if application else "launcher"))
        held(widths, again)
        # What the launcher published, read from its own run's lines in place of a copy played beside the
        # application: the same staged state, the same bytes; and a line whose bytes are others is refused.
        theirs = accepted("view_saved", False, "the launcher's run for the control")
        lines = scratch / "launcher-lines.txt"
        lines.write_text("=== not a result\n%s\n{not json\n" % json.dumps(theirs))
        control = module.control_of(lines)
        expect(sorted(control) == ["view_saved"] and len(control["view_saved"]) == 13,
               "the launcher's lines give what each case published")
        before = count[0]
        mine = accepted("view_saved", True, "against the launcher's own run", control=control)
        expect((mine or {}).get("launcher_by") == "its own run of the cases" and (mine or {}).get("same") == 13,
               "the application is compared with the launcher's own run")
        tampered = {"view_saved": dict(control["view_saved"], **{"seam_file.png": "0" * 16})}
        try:
            play("view_saved", True, control=tampered)
        except AssertionError as error:
            expect("the two programs published other bytes" in str(error) and "seam_file.png" in str(error),
                   "other bytes than the launcher's own run's are refused by the file's name")
        else:
            expect(False, "other bytes than the launcher's own run's are refused")
        # A case named by hand that is none.
        try:
            play("view_nothing", False)
        except AssertionError as error:
            expect("no such case" in str(error), "a case that is none is refused by name")
        else:
            expect(False, "a case that is none is refused")
        # The same program doing one thing wrong: the case that has to refuse it, in the roles named, for the
        # reason named.
        both = (False, True)
        for fault, case, roles, named in (
                ("reframe_solves", "view_saved", both, ("the stages of a reframe",)),
                ("points_change", "class_in_process", both, ("the control points or the lenses changed",)),
                ("view_keeps_maps", "class_crop", both, ("the reframe did not make again",)),
                ("request_left", "view_saved", both, ("the saved state after a reframe",)),
                ("owner_other", "class_tools", both, ("the owner after a reframe",)),
                ("solver_called", "view_saved", both, ("pto_gen or autooptimiser was called",)),
                ("stop_changes", "view_stop", both, ("the launch changed what the game publishes",)),
                ("stop_drops_request", "view_stop", both, ("the request's",)),
                ("stop_status", "view_stop", both, ("the status",)),
                ("failed_on_stop", "view_stop", both, ("a failed record",)),
                ("claim_left", "view_stop", both, ("claimed",)),
                ("tool_ignored", "view_tool_fails", both, ("the tool's failure is not said",)),
                ("width_other", "view_width", both, ("the table says",)),
                ("width_other", "view_width_kept", both, ("the table says",)),
                ("same_plays", "view_width_same", (True,), ("the launch plays; the table says reframes",)),
                ("width_unsaved", "view_width_same", (True,), ("the launch reframes; the table says plays",)),
                ("limits_ignored", "view_width_unnamed", (True,), ("the launch is refused; the table says reframes",)),
                ("unnamed_fits", "view_width_unnamed", (False,), ("the launch plays; the table says solves",)),
                ("choice_solves", "view_width_choice", (True,), ("the table says refuses",)),
                ("review_unasked", "view_review", both, ("the prompts asked",)),
                ("forced_keeps_request", "view_forced", both, ("the request is still there",)),
                ("mask_after_other", "class_leveling", both, ("the mask's state after a reframe",)),
                ("programs_differ", "view_saved", (True,), ("the two programs published other bytes",)),
                ("fewer_pairs", "class_leveling", both, ("the pairs",)),
                # The alignment's own files are not a view's: the input project and both stills.
                ("reframe_changes_still", "view_saved", both, ("the reframe changed", "left.png")),
                ("reframe_changes_project", "class_in_process", both, ("the reframe changed", "hm_project.pto")),
                # A reframe that did not finish leaves the calibration pending from the stage that frames.
                ("stop_completes", "view_stop", both, ("the saved state",)),
                ("stop_completes", "view_tool_fails", both, ("the saved state",)),
                # A view the configurator stages: every map written again, the view the game had included; under
                # a new owner; and the record names the width the launch asked for.
                ("same_view_untouched", "view_width_same", (True,), ("the maps were not written again",)),
                ("view_keeps_maps", "view_width_same", (True,), ("the maps were not written again",
                                                                 "mapping_0000.tif")),
                ("staged_owner_kept", "view_width", (True,), ("the owner of a view the configurator staged",)),
                ("recorded_width_other", "view_width", (True,), ("the width the maps are of",)),
                # The graph that goes on playing: the pairs against the line's limit by role, and the
                # application's own record that it kept the graph.
                ("kept_at_limit", "view_width_kept", (True,), ("the pairs against the line's limit",)),
                ("kept_past_limit", "view_width_kept", (False,), ("the pairs against the line's limit",)),
                ("graph_rebuilt", "view_width_kept", (True,), ("the restart's own record of its graph",)),
                # The same under a preview (unit 30m's second part): the channel shown, its picture's size, no
                # file, the pairs by role, and the application's own record.
                ("kept_at_limit", "view_monitor_kept", (True,), ("the pairs against the line's limit",)),
                ("kept_past_limit", "view_monitor_kept", (False,), ("the pairs against the line's limit",)),
                ("graph_rebuilt", "view_monitor_kept", (True,), ("the restart's own record of its graph",)),
                ("monitor_archives", "view_monitor_kept", both, ("the archives written",)),
                ("picture_unfitted", "view_monitor_kept", both, ("the size of the channel's first picture",)),
                ("reframe_solves", "view_monitor_kept", both, ("the stages of a reframe",)),
                ("request_left", "view_monitor_kept", both, ("the saved state after a reframe",)),
                ("kept_at_limit", "view_width_monitor_kept", (True,), ("the pairs against the line's limit",)),
                ("graph_rebuilt", "view_width_monitor_kept", (True,), ("the restart's own record of its graph",)),
                ("width_other", "view_width_monitor_kept", both, ("the table says",)),
                ("monitor_archives", "view_width_monitor_kept", both, ("the archives written",)),
                ("picture_unfitted", "view_width_monitor_kept", both, ("the size of the channel's first picture",)),
                ("kept_at_limit", "view_width_kept_preview", (True,), ("the pairs against the line's limit",)),
                ("kept_past_limit", "view_width_kept_preview", (False,), ("the pairs against the line's limit",)),
                ("graph_rebuilt", "view_width_kept_preview", (True,), ("the restart's own record of its graph",)),
                ("preview_archives", "view_width_kept_preview", both, ("the archives written",)),
                ("picture_unfitted", "view_width_kept_preview", both, ("the size of the channel's first picture",)),
                ("recorded_width_other", "view_width_kept_preview", (True,), ("the width the maps are of",)),
                # The application's pause of that launch under the scoreboard layout's variable, on a game
                # without corners: it keeps the cropper's sentence and no picture. A program that keeps
                # nothing, a picture all the same or another owner's sentence; a pause that fails, that says a
                # pair, or whose resume is said twice.
                ("layout_keeps_nothing", "view_width_kept_preview", (True,), ("what the pause kept of a game",)),
                ("layout_keeps_picture", "view_width_kept_preview", (True,), ("what the pause kept of a game",)),
                ("layout_other_sentence", "view_width_kept_preview", (True,), ("what the pause kept of a game",)),
                ("layout_other_number", "view_width_kept_preview", (True,),
                 ("the pause the kept description names",)),
                ("pause_fails", "view_width_kept_preview", (True,), ("the pause failed",)),
                ("pause_says_pairs", "view_width_kept_preview", (True,),
                 ("a pair was said while the process was paused",)),
                ("resume_twice", "view_width_kept_preview", (True,), ("the acknowledgments",)),
                # The width's line stopped inside what it makes, and the same line again.
                ("stop_status", "view_width_stop", both, ("stopped inside it", "the status")),
                ("failed_on_stop", "view_width_stop", both, ("stopped inside it", "a failed record")),
                ("stop_changes", "view_width_stop", (True,), ("the launch changed what the game publishes",)),
                ("stop_completes", "view_width_stop", (True,), ("stopped inside it", "the saved state")),
                ("staged_owner_kept", "view_width_stop", (True,),
                 ("the owner of the request the configurator staged",)),
                ("width_unsaved", "view_width_stop", (True,), ("the width the request asks for and the game's own",)),
                ("own_width_refused", "view_width_stop", (True,), ("the same line after the stop", "the status")),
                ("recorded_width_other", "view_width_stop", (True,), ("the same line after the stop",
                                                                     "the width the maps are of")),
                # Under outputs (the unit's second part): the archives and the preview's channel.
                ("archive_missing", "view_saved_outputs", both, ("the archives written",)),
                ("archive_missing", "view_saved_archive", both, ("the archives written",)),
                ("archive_short", "view_saved_archive", both, ("the pictures of",)),
                ("preview_archives", "view_saved_preview", both, ("the archives written",)),
                ("monitor_archives", "view_monitor", both, ("the archives written",)),
                ("retired_writes", "view_width_outputs", (True,), ("the archives written",)),
                ("retired_shows", "view_width_outputs", (True,), ("the channels that said a first picture",)),
                ("reframe_solves", "view_saved_outputs", both, ("the stages of a reframe",)),
                ("archive_missing", "view_stop_outputs", both, ("the archives written",)),
                ("stop_status", "view_stop_outputs", both, ("the status",)),
                ("archive_missing", "view_tool_fails_outputs", both, ("the archives written",)),
                ("tool_ignored", "view_tool_fails_outputs", both, ("the tool's failure is not said",)),
                ("archive_short", "view_review_outputs", both, ("the pictures of",)),
                ("review_unasked", "view_review_outputs", both, ("the prompts asked",)),
                # In a managed run: the receipt, the working directory, what is published.
                ("finalizer:receipt_open", "view_width_managed", both, ("the run's receipt",)),
                ("finalizer:work_left", "view_width_managed", both, ("the run's working directory is left",)),
                ("finalizer:publishes_nothing", "view_width_managed", both, ("the archives published",)),
                ("finalizer:game_debris", "view_width_managed", both, ("what the game's directory gained",)),
                ("archive_short", "view_width_managed", both, ("the pictures of the published",)),
                ("width_other", "view_width_managed", both, ("the table says",)),
                # And in the launch's own graph, in a managed run.
                ("finalizer:receipt_open", "view_own_managed", both, ("the run's receipt",)),
                ("finalizer:work_left", "view_own_managed", both, ("the run's working directory is left",)),
                ("archive_short", "view_own_managed", both, ("the pictures of the published",)),
                ("retired_shows", "view_own_managed", (True,), ("the channels that said a first picture",)),
                # That run with the telemetry on beside its archives: one database, under the archives' number,
                # holding the run that played and nothing of the graph the application retired.
                ("finalizer:receipt_open", "view_own_managed_recording", both, ("the run's receipt",)),
                ("archive_short", "view_own_managed_recording", both, ("the pictures of the published",)),
                ("retired_shows", "view_own_managed_recording", (True,), ("the channels that said a first picture",)),
                ("finalizer:telemetry_unpublished", "view_own_managed_recording", both,
                 ("the databases the run published",)),
                ("finalizer:telemetry_twice", "view_own_managed_recording", both,
                 ("the databases the run published",)),
                ("telemetry_retired_run", "view_own_managed_recording", both, ("the database holds one run",)),
                ("telemetry_failed", "view_own_managed_recording", both, ("what the database says of its run",)),
                ("telemetry_short", "view_own_managed_recording", both, ("what the database says of its run",)),
                ("telemetry_late", "view_own_managed_recording", both,
                 ("the database's samples against the pairs the run said",)),
                # A saved request in a managed run.
                ("finalizer:receipt_open", "view_saved_managed", both, ("the run's receipt",)),
                ("archive_short", "view_saved_managed", both, ("the pictures of the published",)),
                ("reframe_solves", "view_saved_managed", both, ("the stages of a reframe",)),
                # What the cases under outputs hold and a program could do otherwise: a graph that frames again
                # writes no archive, which a stop or a failing tool would leave; Program's channel says its first
                # picture in a managed run beside a preview; a run's archives are published under one number.
                ("reframe_writes", "view_stop_outputs", both, ("an archive was written",)),
                ("reframe_writes", "view_tool_fails_outputs", both, ("an archive was written",)),
                ("channel_silent", "view_width_managed", both, ("the channels that said a first picture",)),
                ("finalizer:two_numbers", "view_width_managed", (True,), ("the archives published",)),
                # The scoreboard layout's variable, which the application's launches carry as the desktop's do:
                # a view edit is played with it, and its directory is left empty.
                ("layout_refused", "view_saved_outputs", (True,), ("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR",)),
                ("layout_frame_kept", "view_saved", (True,), ("the scoreboard layout's directory is left empty",)),
                # And a managed run into archives alone.
                ("finalizer:publishes_nothing", "view_width_managed_archives", both, ("the archives published",)),
                ("archive_short", "view_width_managed_archives", both, ("the pictures of the published",)),
                # A view framed in the launch's own graph before a board that is drawn. The application plays a
                # game whose file holds four real corners, at them; the view keeps the corners it replaced; no
                # page comes; a pair comes while the page stands; the page saves nothing; the application says
                # that it made again a graph it keeps.
                ("own_corners_played", "view_own_corners", (True,), ("the launch reframes; the table says refuses",)),
                ("view_keeps_corners", "view_own_zeros", both, ("the pages announced",)),
                ("view_keeps_corners", "view_own_corners", (False,), ("the pages announced",)),
                ("no_page", "view_own_page", both, ("the pages announced",)),
                ("pair_at_page", "view_own_page", both, ("a pair came ahead of the page's answer",)),
                ("pair_at_page", "view_own_zeros", (True,), ("a pair came ahead of the page's answer",)),
                ("page_unsaved", "view_own_page", both, ("the corners saved",)),
                ("graph_rebuilt", "view_own_page", (True,), ("the restart's own record of its graph",)),
                ("kept_at_limit", "view_own_zeros", (True,), ("the pairs against the line's limit",)),
                # And framed in passes, on three sets of sinks.
                ("no_page", "view_page_outputs", both, ("the pages announced",)),
                ("pair_at_page", "view_page_outputs", both, ("a pair came ahead of the page's answer",)),
                ("archive_missing", "view_page_outputs", both, ("the archives written",)),
                ("channel_silent", "view_page_outputs", both, ("the channels that said a first picture",)),
                ("ready_before_page", "view_page_outputs", both,
                 ("a first picture was shown before the page was answered",)),
        ):
            for application in roles:
                refused(fault, case, application, *named)
    print("%d cases played, %d failed expectations" % (count[0], len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
