#!/usr/bin/env python3
"""The desktop's main window's lines that calibrate, for the AMD launcher and for the one application.

    AmdWindowCalibrationCases.py CLI SNAPSHOT [--one --launcher=LAUNCHER] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build) or, with `--one`, the one
application (`hstream-cli-one`). SNAPSHOT, LAUNCHER and the environment are the calibration's cases' own
(AmdCalibrationCases.py), and so is each case's game: a private recording that holds the two cameras and
nothing else, made of links.

Each case launches one line as the desktop's main window writes it for a calibration it has still to make,
word for word and in the window's order, with the variables the window gives its runner: the lines are built
from the list of the window's words (amd_sides/WindowLine.py), which a test holds to the window's source in
the places it reads, with every control at the value the game resolves. The desktop is not started. Before it
launches, the window plans the calibration itself: it makes the calibration's owner, invalidates what the game
holds, writes the solve's inputs and the cameras' optics as it read them into the game's settings, publishes
the game pending under that owner from the plan's stage with the two numbers it holds the calibration to,
cleans for the owner in its own process, and marks the cleanup done. A case stages its game so (`staged`):
the settings a desktop left for such a launch, which are a kept record's (amd_cases/window_records, written
down by AmdWindowRecorder.py from a desktop whose operator had switched the scoreboard off;
amd_window_calibration_record_test holds the list's builder to each record's line), with the first recording
of each camera, and the calibration pending under an owner of the case's own. The records are of one pair of
cameras: the cases' recording is that pair's. A new game has nothing to clean. A game that holds a
calibration has, and a case is no desktop: it asks the program under test's own cleaner for the cleanup
(`cleaned`), which removes what the window's cleanup removes, by the same function of the stitching library.

    new_discard     Play of a game the window has still to calibrate, as a desktop that embeds no window
                    writes it with Render off and nothing on: Program into the sink that discards. The
                    window's line asks the leveling and the crop (the baseline's two switches); each is asked
                    once and answered, the calibration is made in passes of its own with the baseline's mask of
                    a selected time, and Program plays
    new_preview     the same Play under the embedded windows with Render on and the DriveGPT database off: the
                    passes discard whatever the line's sinks are, so the prompts are asked as into the sink
                    that discards, and the launch's own graph is then a calibrated game's playback under the
                    preview
    new_stitched    Stitching Calibration mode of such a game under the embedded windows, with the two dialogs
                    switched off: the panorama's line with the group and the count; the alignment is made
                    in the launch's own graph, which is made again behind it, and the stitched picture plays.
                    The case is of a start behind the recording's beginning, and refuses another: from the
                    beginning, not paced, the application keeps the graph it calibrates in, which is another
                    launch (`kept_stitched`)
    restart         Restart Stage, which the window forces for a run in Stitching Calibration mode alone. A
                    game calibrated in that mode by a desktop that embeds no window, with Render off (the
                    panorama's line into the sink that discards, the leveling and the crop asked and
                    answered), is published pending under a new owner as the window's plan of a Restart
                    publishes it, cleaned for that owner, and calibrated again by the window's forced line:
                    under the window's owner, which a forced line that names its owner keeps. The leveling is
                    asked and answered as before, and the crop is then not asked: the game holds that
                    geometry as reviewed
    eight_bits      `new_discard` with the precision's box at eight bits. Both programs calibrate and play,
                    each at its own precision: the application at the eight bits the key names, which it says
                    with every graph it configures and by which the frame its rink mask keeps is of eight
                    bits; the launcher at ten bits whatever the key says, its kept frame of ten
    sensors         `new_discard` with the cameras synchronized by their motion sensors alone. Two recordings
                    whose sensors give no offset, as the cases' recording's give none, end the launch in the
                    stitching library's words, with a failed status, before anything of a calibration is made:
                    no prompt is asked, no pair is played, and the game stays pending under the window's
                    owner. Recordings whose sensors give one are calibrated and played, synchronized by them

Three cases play the window's lines FROM THE RECORDING'S BEGINNING, whatever start the cases are given, as the
window writes them with its Playback start as shipped: there, not paced, the application makes the calibration
in the graph the line asks for and goes on playing in that graph, with the launch's preview on it, where the
launcher calibrates in passes and plays. Both dialogs are on, as shipped, and each is answered while the
preview's channel stands selected with no picture yet: its first picture comes behind the last prompt.

    kept_stitched   Stitching Calibration mode of a game the window has still to calibrate, under the embedded
                    windows: the window's own launch of a new game as shipped. The leveling and the crop are
                    asked and answered; the process is paused while the solve runs and again while the
                    panorama plays, each time as the desktop pauses it: the command, the acknowledgment, the
                    process stopped for a while, and the resume. With the scoreboard layout's variable, which
                    the window gives every launch, the application asks its pipeline to wait before it
                    acknowledges. Where a pause sent during a solve lands is each program's own (`place`):
                    the application prepares it at once, in the graph that still calibrates; the launcher
                    reads no command while it calibrates and prepares it behind the calibration. The
                    application's solve goes on behind that acknowledgment whenever the process is not
                    stopped, so a prompt of its is answered wherever it is asked, ahead of the pause's resume
                    or behind it. Each pause keeps a description alone for the layout's editor, which says in
                    the program's own words why there is no picture (`stitched`): no frame yet, or no corners,
                    which a game has none of behind a calibration that made its output. No pair is said while
                    the process is paused. The window's `q` then ends the launch
    kept_restart    the same mode without a pause, and Restart Stage there: the game is published pending under
                    a new owner as the window's plan of a Restart publishes it, cleaned for that owner, and
                    calibrated again by the window's forced line under the stitched monitor. The leveling is
                    asked again and the crop is not: the game holds that geometry as reviewed
    kept_program    Play of such a game whose rink mask is of the first frame, a choice the window saves in
                    the game's settings, under the embedded windows with Render on, the DriveGPT database off
                    and the ice mask's review on: the window's Program line. A mask of the first frame is made
                    in the graph the line asks for, so the application keeps that graph with Program's preview
                    on it. The leveling, the crop and the ice mask's review are asked and answered, and the
                    launch is paused as `kept_stitched` is; what each pause keeps is the program's own
                    (`program`)

A launch has no limit of time, as the window's has none: a case stops it with the window's own `q` once its
pairs have come. The window's variable of its own process names the launch's parent, as either program
requires: the case's process. What both programs are held to alike is written once; where the answer is one
program's own, the case names what each says (ANSWERS).

What a case's line leaves out of the window's: the failure analysis's binding, which the builder does not
give; the desktop's claim of the game, since no case is a desktop; and a managed run's variables, since none
is a managed run. The directory of the scoreboard layout's frame, which the window gives every launch, is one
of the case's own, and every launch that is not paused has to leave it empty: a paused run alone keeps
something there, and the cases that pause theirs (`kept_stitched`, `kept_program`) hold what.

It needs HM_GAME_DIR and HSTREAM_AMD_TEST_GAME_ID for the recording the cases' games are made of,
HSTREAM_AMD_TEST_START_SECONDS, and PyYAML. Every preview draws into no window, and the default sound device
of a launch is one that plays nothing. With HSTREAM_AMD_TEST_LOGS, a directory, what each launch printed is
kept there.

amd_window_calibration_case_test plays every case against a stand-in program
(AmdWindowCalibrationStandIn.py): no GPU.
"""

import importlib.util
import json
import os
from pathlib import Path
import re
import sys
import tempfile
import time
import traceback
import uuid

import yaml

import AmdCalibrationCases as calibration
import AmdPromptCases as prompts
from AmdPromptCases import CROP, CROPPED, LEVEL, LEVELED, Operator, STROKE


def module(name, directory=""):
    """A file beside this one, loaded once."""
    if name not in module.loaded:
        spec = importlib.util.spec_from_file_location(name, Path(__file__).parent / directory / (name + ".py"))
        module.loaded[name] = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module.loaded[name])
    return module.loaded[name]


module.loaded = {}

# The window's words (amd_sides/WindowLine.py), and the reader of a launch that can be told to stop
# (AmdPauseCommandCases.py).
window = module("WindowLine", "amd_sides")


def launches():
    return module("AmdPauseCommandCases")


CASES = ["new_discard", "new_preview", "new_stitched", "restart", "eight_bits", "sensors", "kept_stitched",
         "kept_restart", "kept_program"]

# How many pairs a launch has reported, after its preview's first picture where it shows one, when it is told
# to stop.
STOPPED_AFTER = 30

# What each program says where the answer is one program's own.
#   precision, kept
#               the window's line of a game it has still to calibrate with the precision's box at eight bits:
#               the record of the stitch's precision the launch says (HSTREAM_HIGH_BIT_DEPTH), and the format
#               of the frame the game's rink mask then keeps. The application stitches at the eight bits the
#               key names: it says so with every graph it configures, and keeps an `rgba8` frame. The launcher
#               stitches at ten bits whatever the key says: it says no such record on this line (None), or
#               ten bits forced, and keeps a `half4-bits` frame
#   sensors_status, sensors_record
#               the status a launch ends with whose cameras' sensors give no offset, the method being the
#               sensors alone: the stitching library's refusal, as each program's own end; and whether the
#               program says the refusal as a calibration that failed, in a record of its own. The launcher
#               has reserved its calibration when it synchronizes the cameras, and says so; the application
#               synchronizes in its configurator, before a calibration begins, and says the sentence alone
#   paused      a launch from the recording's beginning, paused while its solve runs and again while it plays,
#               with the scoreboard layout's variable. `place`: where the pause sent during the solve is
#               prepared. The application reads its commands while its graph calibrates and prepares the
#               pause at once, ahead of the calibration's end; the launcher reads none while it calibrates
#               and prepares it behind the calibration's completion, ahead of its restart's record and of the
#               first pair. `stitched` and `program`: the words of the description each pause keeps, the one
#               during the solve and the one in the playback, on the panorama's line and on Program's. On
#               the panorama's line the picture is the stitcher's by both programs, whose panorama is the
#               shared graph's: it has no frame before a first picture, and no corners for its output
#               behind one. On Program's line the application's picture is its cropper's, which has no frame
#               while the graph calibrates and no corners in the playback, in a sentence of its own; the
#               launcher's is its own runner's, which finds no corners for the recording wherever it is asked
PRECISION = "HSTREAM_HIGH_BIT_DEPTH "
FORCED_ON = r"mode=forced-on enabled=1 "
FORCED_OFF = r"mode=forced-off enabled=0 sources=0 unknown=0 minimum-source-bit-depth=0"
# The two formats a rink mask's frame is kept in.
TEN_BITS, EIGHT_BITS = "half4-bits", "rgba8"
NO_FRAME = "Waiting for a current scoreboard frame."
NO_CORNERS = "Select the scoreboard corners for this recording."
OF_THE_OUTPUT = "Select the scoreboard corners for the current stitched output."
ANSWERS = {
    "launcher": dict(precision=None, kept=TEN_BITS, sensors_status=1, sensors_record=True,
                     paused=dict(place="behind", stitched=(NO_FRAME, OF_THE_OUTPUT), program=(NO_CORNERS, NO_CORNERS))),
    "one": dict(precision=FORCED_OFF, kept=EIGHT_BITS, sensors_status=9, sensors_record=False,
                paused=dict(place="at once", stitched=(NO_FRAME, OF_THE_OUTPUT),
                            program=(NO_FRAME, "Select the four scoreboard corners first."))),
}
# The stitching library's sentence for two recordings whose sensors give no offset (ImuSynchronization.cpp).
NO_OFFSET = "IMU correlation is weak or constant; use audio or record shared rig movement"

# The kept records of the window's launches (amd_cases/window_records/NAME.yaml), and the record whose game a
# line of each kind is staged from: Program's, and the panorama's (Stitching Calibration mode).
RECORDS = Path(__file__).parent / "amd_cases" / "window_records"
PROGRAMS_RECORD, PANORAMAS_RECORD = "program_archive", "stitched_archive"
# What a cleanup for a calibration that is made again from its input removes, as far as a case looks: the
# project, the maps with their seam and their record, and the identity of the maps.
CLEANED = ["hm_project.pto", "mapping_0000.tif", "mapping_0001.tif", "seam_file.png", "stitching_canvas_provenance",
           "stitching_generation_id"]

# The settings of a game whose operator switched the scoreboard off in the window: no board is drawn or read,
# and no timeline is kept. A line of such a game names none of the scoreboard's settings, and a launch of it
# asks for no corners.
NO_BOARD = dict(rink=dict(scoreboard=dict(display="none", readings=dict(layout=None, record=False))))
# The two dialogs of a calibration, switched off in the window.
NO_DIALOGS = dict(hstream_ui=dict(show_crop_dialog=False, show_leveling_dialog=False))


def merged(under, over):
    """A document with another's values over it, map by map."""
    result = dict(under)
    for key, value in over.items():
        result[key] = merged(result[key], value) if isinstance(value, dict) and isinstance(result.get(key), dict) \
            else value
    return result


def told(node, names):
    """A record's settings with the names in braces given: every text of them, a key's or a value's."""
    if isinstance(node, dict):
        return {told(key, names): told(value, names) for key, value in node.items()}
    if isinstance(node, list):
        return [told(value, names) for value in node]
    return names.get(node, node) if isinstance(node, str) else node


def window_time(seconds):
    """A start as the window writes one: hours, minutes and seconds, with thousandths where there are any."""
    thousandths = round(float(seconds) * 1000)
    whole, rest_ms = divmod(thousandths, 1000)
    text = "%02d:%02d:%02d" % (whole // 3600, whole // 60 % 60, whole % 60)
    return text + (".%03d" % rest_ms if rest_ms else "")


class Line:
    """A case's game as the window stages it for a calibration, and the window's lines on it."""

    def __init__(self, context, name):
        self.context, self.name = context, name
        self.case = prompts.Case(context, name)
        # The window names the structural file of its configuration root, a directory that holds the whole
        # configuration, and names that root to its runner.
        self.structural = Path(os.path.realpath(context.structural()))
        assert self.structural.is_file(), (name, "the cases need the structural file", str(self.structural))
        self.baseline = yaml.safe_load((self.structural.parent / "baseline.yaml").read_text())
        self.points = int(self.baseline["stitching"]["control_point_limit"])
        self.count = int(self.baseline["stitching"]["calibration_frame_count"])
        # The directory the layout's variable names: the window's is one of its own, and so is the case's.
        self.layout_frames = context.directory / ("%s-%s-layout-frames" % (name, context.role))

    def staged(self, stage="input", more=None, record=PROGRAMS_RECORD, restart=False):
        """The game as the window leaves it for the launch of a calibration it planned: the settings of the
        kept record `record` with the first recording of each camera, the playback's start, and what `more`
        adds (a switch the operator moved); the scoreboard switched off; the calibration pending from `stage`
        under a new owner, with the two numbers the window holds it to. A game that was calibrated before keeps
        what that calibration left in its settings, and is published pending again. With `restart` it is the
        game as the window's plan of a Restart publishes it, before the window cleans: a forced plan lets go of
        an edited match set and of the matches kept for inspection, and the calibration's files are still
        there, so the cleanup is not marked done (`cleaned` is what the window does next). Returns the owner."""
        case = self.case
        owner = str(uuid.uuid4())
        saved = case.saved() if case.config.is_file() else {}
        if ((saved.get("hstream_ui") or {}).get("stitching_calibration") or {}).get("status") != "complete":
            first = {side: case.context.cameras[side][0] for side in ("left", "right")}
            kept = yaml.safe_load((RECORDS / (record + ".yaml")).read_text())
            saved = told(kept["settings"], {"{OWNER}": owner, "{LEFT 1}": first["left"], "{RIGHT 1}": first["right"]})
            start = float(self.context.start)
            saved.setdefault("playback", {})["start_seconds"] = int(start) if start == int(start) else start
        saved = merged(saved, NO_BOARD)
        saved = merged(saved, more or {})
        saved.setdefault("stitching", {})["calibration_frame_count"] = self.count
        state = saved.setdefault("hstream_ui", {}).setdefault("stitching_calibration", {})
        state.update(status="pending", rink_mask_status="pending", stale_from=stage,
                     artifacts_invalidated=not restart, invalidation_id=owner, control_points=self.points,
                     frame_count=self.count)
        if restart:
            saved["stitching"].pop("manual_control_points", None)
            state.pop("match_snapshot", None)
        case.state.mkdir(parents=True, exist_ok=True)
        case.config.write_text(yaml.safe_dump(saved, sort_keys=False))
        return owner

    def cleaned(self, owner, play):
        """The cleanup the window runs, in its own process, for the owner it has just published the game
        pending under, and the mark it sets once that cleanup is complete. A case is no desktop: the program
        under test cleans, by its cleaner's line for an owner, under the variables the window gives the launch
        that follows (`play`). Held: the cleaner ends well, the calibration's files are gone, and the game is
        still pending under the owner with its cleanup not marked; the case then marks it, as the window
        does."""
        case, context = self.case, self.context
        what = "the cleanup for the owner of the Restart"
        words = [context.cli, "-g", case.game.name, "--clean", "--clean-expected-invalidation-id=" + owner,
                 "-c", str(self.structural)]
        began = time.time()
        run = launches().play(words, self.environment(play), [], context.patience)
        read = calibration.Run(run.code, [text for _, text in run.log], run.left)
        case.times = ["%.6f %s" % (began + when, text) for when, text in run.log]
        case.keep(read)
        nothing_kept(self, what)
        case.ended_well(read, what)
        left = [name for name in CLEANED if (case.state / name).exists()]
        assert not left, (self.name, what, "the cleanup left files of the calibration", left)
        state = case.state_saved()
        assert state and state["status"] == "pending" and state["invalidation_id"] == owner, (
            self.name, what, "the game is no longer pending under the window's owner", state)
        assert state.get("artifacts_invalidated") is False, (
            self.name, what, "the cleaner marked the cleanup itself", state)
        case.mark(artifacts_invalidated="true")

    def settings(self):
        """What the game resolves, by which an untouched control of the window is filled."""
        return merged(self.baseline, self.case.saved() if self.case.config.is_file() else {})

    def play(self, owner, stage="input", **switched):
        """A state of the window for this game's calibration: its paths, its start, the owner the window
        holds, and what the case switches. The two dialogs are as the game's settings have them."""
        settings = self.settings()
        ui = settings.get("hstream_ui") or {}
        switched.setdefault("crop_dialog", bool(ui.get("show_crop_dialog", True)))
        switched.setdefault("leveling_dialog", bool(ui.get("show_leveling_dialog", True)))
        # The start is the cases' own, unless the case names another (`start`, as the window writes one).
        switched.setdefault("start", window_time(self.context.start))
        return window.Play(self.case.game.name, str(self.structural),
                           pending=stage, owner=owner, control_points=self.points, frame_count=self.count,
                           **switched)

    def words(self, play):
        return [self.context.cli, *window.words(play, self.settings())]

    def environment(self, play):
        """The window's environment for the launch, with a runtime cache of the case's own, a directory of the
        case's own for the scoreboard layout's picture, a preview that draws into no window and a default
        sound device that plays nothing."""
        case, context = self.case, self.context
        cache = context.directory / (self.name + "-" + context.role + "-runtime")
        # The window's is a temporary directory of its user's own, with no bit for anybody else.
        self.layout_frames.mkdir(mode=0o700, exist_ok=True)
        env = window.environment(play, case.root, self.structural.parent, os.getpid(), runtime_cache=cache,
                                 layout_frames=self.layout_frames)
        if window.RUNTIME_CACHE in env:
            cache.mkdir(exist_ok=True)
        devices = context.directory / (self.name + "-" + context.role + "-asound.conf")
        devices.write_text("pcm.null { type null }\n"
                           "pcm.!default { type linear slave { pcm null format S16_LE } }\n")
        env.update(HSTREAM_AMD_PREVIEW_OFFSCREEN="1", ALSA_CONFIG_PATH=str(devices))
        return case.environment(env)


def nothing_kept(line, what):
    """The directory the layout's variable names holds nothing behind a launch: a paused run alone keeps a
    picture for the layout's editor there, and no case pauses its launch."""
    kept = sorted(path.name for path in line.layout_frames.iterdir())
    assert not kept, (line.name, what, "a launch that was never paused kept a picture for the layout", kept)


def shown_channel(play):
    """The channel the launch shows first, or nothing where it shows none."""
    if not (play.embedded and play.render):
        return None
    return play.active or ("stitched" if play.calibration_mode else "program")


class Watch:
    """Who stands beside a launch of the window's line: the operator who answers its prompts, and the hand
    that tells it to stop, with the window's `q`, once its playback's pairs have come."""

    def __init__(self, line, play, script):
        self.operator = Operator(line.case, script)
        channel = shown_channel(play)
        # The channel's first picture, under whichever request the program answers its launch's own selection.
        self.ready = "HSTREAM_PREVIEW channel=%s status=ready " % channel if channel else None
        self.shown = not channel
        self.pairs, self.stopped, self.found = 0, False, None

    def sees(self, text):
        if self.operator.sees(text):
            self.found = "prompt"
            return True
        if self.ready and text.startswith(self.ready):
            self.shown = True
        if text.startswith("HSTREAM_AMD_FRAME ") and self.shown:
            self.pairs += 1
        if not self.stopped and self.pairs >= STOPPED_AFTER:
            self.stopped, self.found = True, "stop"
            return True
        return False

    def acts(self, process, _found):
        if self.found == "prompt":
            self.operator.acts(process)
            return None
        return "q"

    def steps(self):
        return [(self.sees, self.acts)] * 20


def launched(line, play, script=None):
    """One launch of the window's line for `play`, its prompts answered by `script`, stopped by the window's
    `q`. Returns the launch as the calibration's cases read one, its lines with the time each was read at, and
    the operator."""
    case, context = line.case, line.context
    watch = Watch(line, play, script or {})
    began = time.time()
    run = launches().play(line.words(play), line.environment(play), watch.steps(), context.patience)
    read = calibration.Run(run.code, [text for _, text in run.log], run.left)
    # Where the cases keep a launch's output, the prompts' case keeps it a second time with each line behind
    # the time it was read at: the times of this launch's lines.
    case.times = ["%.6f %s" % (began + when, text) for when, text in run.log]
    case.keep(read)
    nothing_kept(line, "a launch of the window's line")
    assert not watch.operator.problems, (line.name, "what the operator found", watch.operator.problems,
                                         calibration.text_of(read)[-3000:])
    # What the launch said, line by line, for a case that reads more of it than the checks every case shares.
    line.said = [text.strip() for _, text in run.log]
    return read, run.log, watch.operator


def played(line, play, run, log, what):
    """What a launch of the window's line that calibrated and then played is held to, by either program: it was
    not refused, it was told to stop and ended well with no failed record, the records of a calibration's end
    and of the playback that follows are the program's own, no pair comes before the calibration is complete,
    the pairs are counted from the first with none left out, the first lies at the start, the channel it shows
    said its first picture once, and the calibration is saved as complete. Returns the pairs."""
    case, context, name = line.case, line.context, line.name
    text = calibration.text_of(run)
    tail = text[-3000:]
    assert "does not yet support" not in text, (name, what, "the line was refused", tail)
    case.ended_well(run, what)
    assert "ERROR from" not in text and "Internal data stream error" not in text, (name, what, "an error", tail)
    records = re.findall(r"^HSTREAM_CALIBRATION stage=(calibration|playback-restart) status=(\S+)", text, re.M)
    assert records == context.answers["restart"], (name, what, "the restart's records", records)
    # A graph that prepares the calibration says no pair: the first one is the playback's.
    first = text.find("HSTREAM_AMD_FRAME ")
    complete = text.index("HSTREAM_CALIBRATION stage=calibration status=complete")
    assert first > complete, (name, what, "a pair was reported before the calibration was complete")
    lines = [entry.strip() for _, entry in log]
    pairs = [dict(word.split("=", 1) for word in entry.split()[1:]) for entry in lines
             if entry.startswith("HSTREAM_AMD_FRAME ")]
    frames = [(int(pair["sequence"]), int(pair["time-ns"])) for pair in pairs]
    assert len(frames) >= STOPPED_AFTER and [sequence for sequence, _ in frames] == list(range(len(frames))), (
        name, what, "the pairs", frames[:5], len(frames), tail)
    start_ns = int(float(context.start) * 10**9)
    assert 0 <= frames[0][1] - start_ns < 10**9 // 20, (name, what, "the first pair", frames[0], context.start)
    channel = shown_channel(play)
    ready = re.findall(r"^HSTREAM_PREVIEW channel=(\S+) status=ready ", text, re.M)
    assert ready == ([channel] if channel else []), (name, what, "the preview's first picture", ready, channel)
    assert not re.search(r"^HSTREAM_PREVIEW channel=\S+ status=failed ", text, re.M), (name, what, "a channel failed")
    last = [entry for entry in lines if entry.startswith("HSTREAM_AMD_COMPLETE ")]
    counted = "HSTREAM_AMD_COMPLETE frames=%d " % len(frames)
    assert len(last) <= 1 and all(entry.startswith(counted) for entry in last), (
        name, what, "the last record", last, len(frames))
    state = case.state_saved()
    assert state and state["status"] == "complete", (name, what, "the saved state", state)
    return len(frames)


def calibrated_under(line, play, owner, script, what, mask=True, asked=("leveling", "crop")):
    """One launch of the window's line that makes the alignment under the window's owner, its prompts
    answered as `script` says, and plays. `asked` are the prompts the launch asks of those the script has an
    answer for: the crop is not asked again for a geometry the game holds as reviewed. The calibration is
    saved under the window's owner, by a forced line too: the window's forced line names its owner. Returns
    what it found."""
    case = line.case
    run, log, operator = launched(line, play, script)
    frames = played(line, play, run, log, what)
    leveling = bool(script.get("leveling"))
    case.solved_under(run, what, leveling=leveling, mask=mask)
    replies = [(prompt, script[prompt][0]) for prompt in asked if script.get(prompt)]
    case.answered(run, operator, replies, what)
    case.nothing_left(operator, what)
    if script:
        case.leveled(what, angles=LEVELED if leveling else None, crop=CROPPED if script.get("crop") else None)
    assert case.owner() == owner, (case.name, what, "the window's owner was replaced", owner, case.owner())
    record = case.record()
    accepted = record.get("calibration-frame-diagnostics", "").partition("accepted=")[2]
    assert len(accepted.split(",")) == line.count, (case.name, what, "the solve's pairs", record, line.count)
    if mask:
        frame = case.saved()["rink"]["mask_frame"]
        assert frame["selection"] == "-00:00:01", (case.name, what, "the mask's frame", frame)
    return dict(frames=frames, prompts=operator.prompts(), owner=owner)


BOTH = dict(leveling=[LEVEL], crop=[CROP])


def new_discard(line):
    owner = line.staged()
    play = line.play(owner, embedded=False, render=False, drivegpt=False)
    return calibrated_under(line, play, owner, BOTH, "the window's Play of a game still to calibrate")


def new_preview(line):
    owner = line.staged()
    play = line.play(owner, drivegpt=False)
    return calibrated_under(line, play, owner, BOTH,
                            "the window's Play of a game still to calibrate, under its windows")


def new_stitched(line):
    # From the recording's beginning the line is another launch: the application keeps a graph that is not
    # paced, starts there and has its reference there, and refuses this line before the game is claimed, for
    # the scoreboard layout's variable on a kept graph under an output.
    assert float(line.context.start) > 0, (
        line.name, "this case plays from behind the recording's beginning", line.context.start)
    owner = line.staged(more=NO_DIALOGS, record=PANORAMAS_RECORD)
    play = line.play(owner, calibration_mode=True)
    return calibrated_under(line, play, owner, {}, "Stitching Calibration mode of a game still to calibrate",
                            mask=False)


def restart(line):
    """Restart Stage of a run in Stitching Calibration mode: the game calibrated in that mode, published
    pending again and cleaned as the window does for a Restart, and then calibrated again by the window's
    forced line."""
    without_a_window = dict(calibration_mode=True, embedded=False, render=False)
    owner = line.staged(record=PANORAMAS_RECORD)
    first = calibrated_under(line, line.play(owner, **without_a_window), owner, BOTH,
                             "Stitching Calibration mode of a game still to calibrate, without a window", mask=False)
    owner = line.staged(record=PANORAMAS_RECORD, restart=True)
    play = line.play(owner, forced=True, **without_a_window)
    line.cleaned(owner, play)
    # The leveling is answered as before, and the crop is then not asked: the solve is of the frames and the
    # angles the calibration before it had, and that calibration's geometry stands in the game as reviewed.
    again = calibrated_under(line, play, owner, BOTH, "Restart Stage of the calibrated game", mask=False,
                             asked=("leveling",))
    return dict(first=first["frames"], frames=again["frames"], prompts=again["prompts"])


# THE LINES FROM THE RECORDING'S BEGINNING (unit 30m's second part): the window's Playback start as shipped,
# written as the window writes it, and the game's settings with it.
BEGINNING = "00:00:00"
AT_THE_BEGINNING = dict(playback=dict(start_seconds=0))
# A rink mask of the first frame, as the window saves the choice in the game's settings.
FIRST_FRAME = dict(stitching=dict(rink_mask_frame_time="auto"))
# Where a solve says that its features are being found: the first pause is sent there. And how many pairs
# behind the shown channel's first picture the second one is sent.
FEATURES = "HSTREAM_CALIBRATION stage=features status=started"
COMPLETE = "HSTREAM_CALIBRATION stage=calibration status=complete"
RESTARTED = "HSTREAM_CALIBRATION stage=playback-restart status=complete"
PAUSED_AFTER = 12
THREE = dict(leveling=[LEVEL], crop=[CROP], paint=[STROKE])


def kept_there(line):
    """What the directory of the layout's variable holds now: the files' names, and the description where
    there is one."""
    names = sorted(path.name for path in line.layout_frames.iterdir())
    described = json.loads((line.layout_frames / "frame.json").read_text()) if "frame.json" in names else None
    return names, described


def played_from_the_beginning(line, play, run, log, what):
    """`played` for a launch from the recording's beginning, where the application goes on playing in the graph
    that calibrated: not refused, told to stop, ended well with no failed record; the records of a
    calibration's end and of the playback behind it the program's own; no pair before the calibration is
    complete; the pairs counted from nought with none left out, each a period behind the one before, whatever
    pause lay between two; the pair they begin with the program's own (the calibration's cases' `kept_from`:
    the recording's first, or the last pair the stitcher took for the calibration); the application's record
    that it kept its graph, said once, and no such record by the launcher; the shown channel's first picture
    said once; and the calibration saved as complete. Returns the pairs."""
    case, context, name = line.case, line.context, line.name
    text = calibration.text_of(run)
    tail = text[-3000:]
    assert "does not yet support" not in text, (name, what, "the line was refused", tail)
    case.ended_well(run, what)
    assert "ERROR from" not in text and "Internal data stream error" not in text, (name, what, "an error", tail)
    records = re.findall(r"^HSTREAM_CALIBRATION stage=(calibration|playback-restart) status=(\S+)", text, re.M)
    assert records == context.answers["restart"], (name, what, "the restart's records", records)
    first = text.find("HSTREAM_AMD_FRAME ")
    complete = text.index(COMPLETE)
    assert first > complete, (name, what, "a pair was reported before the calibration was complete")
    lines = [entry.strip() for _, entry in log]
    pairs = [dict(word.split("=", 1) for word in entry.split()[1:]) for entry in lines
             if entry.startswith("HSTREAM_AMD_FRAME ")]
    frames = [(int(pair["sequence"]), int(pair["time-ns"])) for pair in pairs]
    assert len(frames) >= STOPPED_AFTER and [sequence for sequence, _ in frames] == list(range(len(frames))), (
        name, what, "the pairs", frames[:5], len(frames), tail)
    periods = sorted({later - earlier for (_, earlier), (_, later) in zip(frames, frames[1:])})
    assert periods and periods[0] > 0 and periods[-1] - periods[0] <= 1, (
        name, what, "a period between two pairs", periods)
    begins = frames[0][1] // periods[0]
    wanted = {"first": 0, "last taken": line.count - 1}[context.answers["kept_from"]]
    assert begins == wanted and frames[0][1] - begins * periods[0] < periods[0], (
        name, what, "the pair the records begin with", begins, wanted, frames[0])
    kept = re.findall(r"^HSTREAM_TIMING scope=calibration step=restart ms=\S+ detail=(\S+)$", text, re.M)
    assert kept == (["kept"] if context.answers["kept_count"] == "more" else []), (
        name, what, "the restart's own record of its graph", kept)
    channel = shown_channel(play)
    ready = re.findall(r"^HSTREAM_PREVIEW channel=(\S+) status=ready ", text, re.M)
    assert ready == ([channel] if channel else []), (name, what, "the preview's first picture", ready, channel)
    assert not re.search(r"^HSTREAM_PREVIEW channel=\S+ status=failed ", text, re.M), (name, what, "a channel failed")
    last = [entry for entry in lines if entry.startswith("HSTREAM_AMD_COMPLETE ")]
    counted = "HSTREAM_AMD_COMPLETE frames=%d " % len(frames)
    assert len(last) <= 1 and all(entry.startswith(counted) for entry in last), (
        name, what, "the last record", last, len(frames))
    state = case.state_saved()
    assert state and state["status"] == "complete", (name, what, "the saved state", state)
    return len(frames)


def calibrated_there(line, play, owner, script, run, log, operator, what, mask, asked):
    """What a launch from the recording's beginning that made the alignment under the window's owner is held
    to beside its pairs: the solve's stages and the prompts asked, each once and answered; the shown channel's
    first picture behind the last prompt, at the size its picture has; what the answers made of the game; the
    owner, and the solve's pairs. Returns what it found."""
    case = line.case
    frames = played_from_the_beginning(line, play, run, log, what)
    case.solved_under(run, what, leveling=bool(script.get("leveling")), mask=mask)
    replies = [(prompt, script[prompt][0]) for prompt in asked if script.get(prompt)]
    case.answered(run, operator, replies, what)
    case.nothing_left(operator, what)
    case.leveled(what, angles=LEVELED if script.get("leveling") else None, crop=CROPPED if script.get("crop") else None)
    if script.get("paint"):
        case.reviewed(what, strokes=True)
    channel = shown_channel(play)
    drew = calibration.shown(case, run, what, channel)
    text = calibration.text_of(run)
    asked_at = [found.start() for found in
                re.finditer(r"^HSTREAM_(?:RINK_LEVELING|PROJECTION_CROP|RINK_MASK_PAINT) status=ready ", text, re.M)]
    first = text.index("HSTREAM_PREVIEW channel=%s status=ready " % channel)
    assert asked_at and first > asked_at[-1], (
        case.name, what, "the channel's first picture stands behind the prompts", first, asked_at)
    assert case.owner() == owner, (case.name, what, "the window's owner was replaced", owner, case.owner())
    record = case.record()
    accepted = record.get("calibration-frame-diagnostics", "").partition("accepted=")[2]
    assert len(accepted.split(",")) == line.count, (case.name, what, "the solve's pairs", record, line.count)
    if mask:
        frame = case.saved()["rink"]["mask_frame"]
        assert frame["selection"] == "auto", (case.name, what, "the mask's frame", frame)
    else:
        assert not (case.state / "rink_mask_0.png").exists(), (case.name, what, "a mask was made")
    assert not case.archives(), (case.name, what, "an archive was written", case.archives())
    return dict(frames=frames, prompts=operator.prompts(), drawn=drew, owner=owner)


def paused_twice(line, play, owner, script, what, mask):
    """One launch of the window's line from the recording's beginning, its prompts answered as `script` says,
    paused while its solve runs and again while it plays, and stopped by the window's `q`. A pause is the
    desktop's: the command, the acknowledgment, the process stopped for a while, and the resume once the
    process has gone on for a moment. Where the pause sent during the solve is prepared is each program's own:
    the application prepares it at once, and the launcher behind the calibration, with its prompts answered
    by then. A solve goes on while the process is paused for as long as the process is not stopped, so where
    a prompt of the application's falls, ahead of that pause's resume or behind it, is the host's pace, and
    each is answered where it is asked. Held beside what `calibrated_there` holds: every step taken; the four
    acknowledgments, each once and in their order; the place of the first; what each pause kept in the
    layout's directory, a description alone in the program's own words, and nothing there at the end; and no
    pair between the first pause's acknowledgment and its resume's, nor between the second's and the request
    of its resume. Returns what it found, the order the launch took behind the first pause's command among
    it."""
    case, context, base = line.case, line.context, launches()
    pace, answers = context.pace, context.windows["paused"]
    words = answers["stitched" if play.calibration_mode else "program"]
    asked = [prompt for prompt in ("leveling", "crop", "paint") if script.get(prompt)]
    operator = Operator(case, script)
    # What each pause kept, and the order the first pause's acknowledgments and the prompts came in.
    seen, order = {}, []

    def keeps(tag, resumes=None):
        """A step's act at a pause's acknowledgment: what the pause kept is read and taken away, and the
        process stands still for a while. With `resumes`, a pause's number, the process then goes on for a
        moment and the act asks for that pause's resume itself: every line the launch says from the
        acknowledgment on is then read by the steps behind this one."""
        def act(process, found):
            seen[tag] = kept_there(line)
            for path in line.layout_frames.iterdir():
                path.unlink()
            base.stand_still(pace.still)(process, found)
            if resumes is None:
                return None
            time.sleep(pace.quiet)
            return "@process-resume %d" % resumes
        return act

    def acknowledged(generation):
        """A step's time: the acknowledgment of the pause `generation`. A pause the program says has failed
        is acknowledged by no line, and ends the wait for one here."""
        wanted = base.prepared(generation)

        def found(text):
            assert not text.startswith("runtime process pause failed"), (
                line.name, what, "a pause failed", generation, text.strip())
            return text == wanted
        return found

    def behind_the_first_pause():
        """The steps behind the command of the pause that is sent while the solve runs: that pause's
        acknowledgment, its resume's, and the launch's prompts, each taken where it comes. The order the two
        acknowledgments and the calibration's end have to have is the place's, held below."""
        left = {"prepared": acknowledged(1), "resumed": base.resumed(1)}
        at_the_pause = keeps("solving", resumes=1)

        def found(text):
            which = False
            if "prepared" in left and left["prepared"](text):
                which = "prepared"
            elif "resumed" in left and text == left["resumed"]:
                which = "resumed"
            elif operator.sees(text):
                which = "asked"
            if which:
                left.pop(which, None)
                order.append(which)
            return which

        def act(process, which):
            if which == "prepared":
                return at_the_pause(process, which)
            if which == "asked":
                return operator.acts(process)
            return None
        return [(found, act)] * (len(asked) + 2)

    playing = acknowledged(2)
    steps = ([(FEATURES, "@process-pause 1")] + behind_the_first_pause() +
             [("HSTREAM_PREVIEW channel=%s status=ready " % shown_channel(play), None),
              (base.More(PAUSED_AFTER), "@process-pause 2"), (playing, keeps("playing")),
              (base.After(pace.quiet), "@process-resume 2"), (base.resumed(2), None),
              (base.More(STOPPED_AFTER), "q")])
    began = time.time()
    # A stand-in's launch is read in step, where its test says so: a program's never is.
    run = base.play(line.words(play), line.environment(play), steps, context.patience,
                    in_step=getattr(context, "in_step", False))
    read = calibration.Run(run.code, [text for _, text in run.log], run.left)
    case.times = ["%.6f %s" % (began + when, text) for when, text in run.log]
    case.keep(read)
    line.said = [text.strip() for _, text in run.log]
    text = calibration.text_of(read)
    assert "does not yet support" not in text, (line.name, what, "the line was refused", text[-3000:])
    assert not operator.problems, (line.name, what, "what the operator found", operator.problems, text[-3000:])
    assert len(run.taken) == len(steps), (line.name, what, "the launch stopped answering at step", len(run.taken),
                                          len(steps), text[-3000:])
    assert "runtime process pause failed" not in text, (line.name, what, "a pause failed", text[-2000:])
    found = calibrated_there(line, play, owner, script, read, run.log, operator, what, mask, asked)
    lines = [entry for _, entry in run.log]
    told = [entry for entry in lines if entry.startswith("HSTREAM_PROCESS_PAUSE ")]
    assert told == [base.prepared(1), base.resumed(1), base.prepared(2), base.resumed(2)], (
        line.name, what, "the acknowledgments", told)
    at = lines.index(base.prepared(1))
    completed = next(index for index, entry in enumerate(lines) if entry.startswith(COMPLETE))
    restarted = next(index for index, entry in enumerate(lines) if entry.startswith(RESTARTED))
    pairs = [index for index, entry in enumerate(lines) if entry.startswith("HSTREAM_AMD_FRAME ")]
    if answers["place"] == "behind":
        assert completed < at < restarted, (line.name, what, "a pause sent during a solve is prepared behind the "
                                            "calibration", completed, at, restarted)
    else:
        assert at < completed, (line.name, what, "a pause sent during a solve is prepared at once", at, completed)
    assert at < pairs[0] < lines.index(base.prepared(2)), (
        line.name, what, "the second pause lies in the playback, the first ahead of it", at, pairs[0])
    for tag, expected in zip(("solving", "playing"), words):
        names, described = seen[tag]
        assert names == ["frame.json"] and described.get("error") == expected and "source" not in described, (
            line.name, what, "what the pause kept, " + tag, names, described, expected)
    # The first pause: from its acknowledgment to its resume's.
    between = [entry for entry in lines[at:lines.index(base.resumed(1))] if entry.startswith("HSTREAM_AMD_FRAME ")]
    assert not between, (line.name, what, "a pair was said while the process was paused", 1, between[:2])
    # The second: from its acknowledgment to the step that asks for its resume, the lines read between the two.
    at_step = next(index for index, (when, _) in enumerate(steps) if when is playing)
    between = [entry for _, entry in run.log[run.taken[at_step][1]:run.taken[at_step + 1][1]]
               if entry.startswith("HSTREAM_AMD_FRAME ")]
    assert not between, (line.name, what, "a pair was said while the process was paused", 2, between[:2])
    nothing_kept(line, what + ", behind its pauses")
    return dict(found, place=answers["place"], order=order,
                kept=[seen["solving"][1]["error"], seen["playing"][1]["error"]])


def kept_stitched(line):
    owner = line.staged(more=AT_THE_BEGINNING, record=PANORAMAS_RECORD)
    play = line.play(owner, calibration_mode=True, start=BEGINNING)
    return paused_twice(line, play, owner, BOTH, "Stitching Calibration mode of a game still to calibrate, from the "
                        "recording's beginning, paused twice", mask=False)


def there(line, play, owner, script, what, mask, asked):
    """One launch of the window's line from the recording's beginning that is not paused, stopped by the
    window's `q`: `launched`, held to what `calibrated_there` holds."""
    run, log, operator = launched(line, play, script)
    return calibrated_there(line, play, owner, script, run, log, operator, what, mask, asked)


def kept_restart(line):
    """Stitching Calibration mode of a new game under the stitched monitor from the recording's beginning, and
    Restart Stage there: the window's plan of a Restart, its cleanup, and its forced line."""
    under_the_monitor = dict(calibration_mode=True, start=BEGINNING)
    owner = line.staged(more=AT_THE_BEGINNING, record=PANORAMAS_RECORD)
    first = there(line, line.play(owner, **under_the_monitor), owner, BOTH,
                  "Stitching Calibration mode of a game still to calibrate, from the recording's beginning",
                  mask=False, asked=("leveling", "crop"))
    owner = line.staged(more=AT_THE_BEGINNING, record=PANORAMAS_RECORD, restart=True)
    play = line.play(owner, forced=True, **under_the_monitor)
    line.cleaned(owner, play)
    # The leveling is answered as before, and the crop is then not asked: the game holds that geometry as
    # reviewed.
    again = there(line, play, owner, BOTH, "Restart Stage of the calibrated game, under the stitched monitor",
                  mask=False, asked=("leveling",))
    return dict(first=first["frames"], frames=again["frames"], prompts=again["prompts"], drawn=again["drawn"])


def kept_program(line):
    owner = line.staged(more=merged(AT_THE_BEGINNING, FIRST_FRAME))
    play = line.play(owner, drivegpt=False, paint=True, start=BEGINNING)
    return paused_twice(line, play, owner, THREE, "the window's Play of a game still to calibrate with a rink mask "
                        "of the first frame, from the recording's beginning, paused twice", mask=True)


def kept_format(case):
    """The format of the frame the game's rink mask keeps, by the frame's manifest; None where the game names
    no frame or holds none of that name."""
    name = ((case.saved().get("rink") or {}).get("mask_frame") or {}).get("input_id")
    manifest = case.state / "rink-mask-input" / str(name) / "manifest.yaml"
    return (yaml.safe_load(manifest.read_text()) or {}).get("format") if name and manifest.is_file() else None


def eight_bits(line):
    """The precision's box at eight bits on a line that calibrates: both programs calibrate and play, each at
    its own precision. The application's is the key's: it says eight bits with every graph it configures, and
    the frame its rink mask keeps is of eight bits. The launcher's is ten bits whatever the key says."""
    context, case = line.context, line.case
    owner = line.staged()
    play = line.play(owner, embedded=False, render=False, drivegpt=False, precision="0")
    what = "the window's Play at eight bits by the box"
    found = calibrated_under(line, play, owner, BOTH, what)
    records = [entry[len(PRECISION):] for entry in line.said if entry.startswith(PRECISION)]
    expected = context.windows["precision"]
    if expected is None:
        assert all(re.match(FORCED_ON, record) for record in records), (
            line.name, what, "the record of the stitch's precision", records)
    else:
        assert records and all(re.match(expected, record) for record in records), (
            line.name, what, "the record of the stitch's precision", records, expected)
    kept = kept_format(case)
    assert kept == context.windows["kept"], (line.name, what, "the format of the frame the rink mask keeps", kept,
                                             context.windows["kept"])
    return dict(found, precision=sorted(set(records)), kept=kept)


def sensors(line):
    """The cameras synchronized by their motion sensors alone, on a line that calibrates: either the stitching
    library's end for recordings whose sensors give no offset, alike by both programs, or a calibration that
    is synchronized by them."""
    context, case = line.context, line.case
    by_sensors = dict(stitching=dict(sync_method="imu"),
                      hstream_ui=dict(saved_calibration_inputs=dict(stitching=dict(sync_method="imu"))))
    owner = line.staged(more=by_sensors)
    play = line.play(owner, embedded=False, render=False, drivegpt=False, sync_method="imu")
    what = "the window's Play with the cameras synchronized by their sensors"
    run, log, operator = launched(line, play, BOTH)
    text = calibration.text_of(run)
    assert "does not yet support" not in text, (line.name, what, "the line was refused", text[-3000:])
    if run.code == 0:
        # Recordings whose sensors give an offset: a calibration like any other, and the method it records
        # is the sensors.
        frames = played(line, play, run, log, what)
        identity = ((case.saved().get("game") or {}).get("stitching") or {}).get("source_identity") or {}
        assert identity.get("sync_method") == "imu" and "falling back to audio" not in text, (
            line.name, what, "synchronized by another method", identity.get("sync_method"))
        return dict(synchronized="sensors", frames=frames)
    said = [entry.strip() for _, entry in log if NO_OFFSET in entry]
    assert said, (line.name, what, "the library's sentence", text[-3000:])
    case.ended(run, context.windows["sensors_status"], what)
    assert not any(entry.startswith("HSTREAM_AMD_FRAME ") for _, entry in log), (line.name, what, "a pair was played")
    assert not operator.asked, (line.name, what, "a prompt was asked", operator.prompts())
    # Nothing of a calibration is made: no stage behind the cameras' roles, and no calibration complete. What
    # the program says of the failure is its own: a record of a calibration that failed, with the sentence.
    stages = re.findall(r"^HSTREAM_CALIBRATION stage=(\S+) status=(\S+)", text, re.M)
    assert all(stage in ("input", "orientation") or (stage, status) == ("calibration", "failed")
               for stage, status in stages), (line.name, what, "a stage of the calibration was made", stages)
    failed = [entry.strip() for _, entry in log
              if entry.startswith("HSTREAM_CALIBRATION stage=calibration status=failed ")]
    said_once = len(failed) == (1 if context.windows["sensors_record"] else 0)
    assert said_once and all(NO_OFFSET in entry for entry in failed), (
        line.name, what, "the record of a calibration that failed", failed)
    state = case.state_saved()
    assert state and state["status"] == "pending" and state["invalidation_id"] == owner, (
        line.name, what, "the game is no longer pending under the window's owner", state)
    assert not (case.state / "stitching_generation_id").exists(), (line.name, what, "maps were made")
    return dict(synchronized=None, status=run.code, said=said[0][:200])


def play_case(context, name):
    """One case, on a game of its own. Returns what it found."""
    assert name in CASES, ("the window's lines that calibrate", "no such case", name)
    line = Line(context, name)
    began = time.monotonic()
    try:
        found = globals()[name](line)
    finally:
        calibration.keep_game(line.case)
    found.update(case=name, role=context.role, seconds=round(time.monotonic() - began, 1))
    print(json.dumps(found), flush=True)
    return found


def main():
    arguments = sys.argv[1:]
    application = "--one" in arguments
    launcher = next((a.split("=", 1)[1] for a in arguments if a.startswith("--launcher=")), None)
    arguments = [a for a in arguments if a != "--one" and not a.startswith("--launcher=")]
    if len(arguments) < 2:
        print(__doc__, file=sys.stderr)
        return 2
    cli, snapshot = (str(Path(argument).resolve()) for argument in arguments[:2])
    names = arguments[2:] or CASES
    source = Path(os.environ["HM_GAME_DIR"]) / os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    failures = []
    with tempfile.TemporaryDirectory(prefix="amd-window-calibration-") as scratch:
        context = prompts.Context(cli, application, source, os.environ["HSTREAM_AMD_TEST_START_SECONDS"], scratch,
                                  snapshot, launcher=str(Path(launcher).resolve()) if launcher else None)
        context.windows = ANSWERS[context.role]
        for name in names:
            try:
                play_case(context, name)
            except Exception as error:  # A case that fails does not stop the others; an interrupt does.
                failures.append(name)
                print("=== %s FAILED: %s" % (name, str(error)[:6000]), file=sys.stderr, flush=True)
                traceback.print_exc()
    print("%d cases played, %d failed: %s" % (len(names), len(failures), " ".join(failures) or "none"), flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
