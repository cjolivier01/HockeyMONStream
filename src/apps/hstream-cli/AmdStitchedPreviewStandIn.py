#!/usr/bin/env python3
"""A program that behaves as a stitched playback with the render sink does, without a device.

    AmdStitchedPreviewStandIn.py -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=RENDER[,FAKE]
        --stitching-calibration-only [--start-time=S] [-t=L]
        [--ui-preview-windows=CHANNEL:WINDOW,... --ui-preview-active=CHANNEL | --render-window-id=WINDOW]
        [--render-realtime] [--options=KEY=VALUE[,KEY=VALUE]...]...

It is what amd_stitched_preview_case_test plays the stitched preview's cases against
(AmdStitchedPreviewCases.py): the cases' expectations are held to a program that meets them in either role, and
to the same program doing one thing wrong.

STITCHED_STAND_IN is a JSON document:
    rate         [numerator, denominator]: the pairs a second
    phase_ns     the time of the recording's pair 0
    pairs        how many pairs the recording holds
    application  true: it answers as the one application does; false: as the AMD launcher does
    pace         seconds between two pairs of a run that is not paced
    canvas       [width, height] of the stitched panorama
    cameras      [[width, height], [width, height]]: each camera's picture as it is displayed
    plays_first  in the application's role, the pairs it reports before it reads its input: the application
                 reads its commands once its graph plays (2 where this is not given; the launcher reads them
                 before its first pair)
    answer_in    in the application's role, how many pairs of the new place it reports before it answers a
                 seek (8 where this is not given; the launcher answers before the new place's first pair),
                 and it takes no further seek until then
    ends         [first, last]: seconds after the last pair of a run that plays to the recording's end at
                 which the first and the last branch of its sinks end ([0.02, 0.1] where this is not given)
    stop_wait    seconds a stop waits for the pipeline's end before the run fails (0.5 where not given)
    input        a file: it keeps there what it found in its environment of a launch that is read in step,
                 and every line of its input
    fault        the one thing it does wrong, or nothing (the names are the branches below)

A launch that finds STAND_IN_READ_IN_STEP=1 in its environment is read in step (AmdPauseCommandCases.py, play):
its input says how many of its lines its case has read (`#read N`), and the run stands behind each line it
says until that line is read, so a command finds the run where the line that asked for it left it; the time
in which the branches of a run that plays out end stands with it. With the fault `out_of_step` it takes no
such word: it plays on, its run is over before it takes a line of its input, and so are both ends of a run
that plays out before it takes a key.

A pair K has the time phase_ns + K periods; a run plays the pairs from the first one at or after its start, and
a bounded run ceil(length x rate) of them. A paced run reports a pair no sooner than a period after the one
before it. A command is taken between two pairs, once its line has ended. In the application's role the key
`p` makes the run wait and `r` lets it go on; in the launcher's each is a command it has not, and says so.

A run that is launched as a desktop's child says its playback records, which say the recording's length. A run
with no bound plays to the recording's last pair, and then each branch of its sinks ends in its turn: the sink
that discards at once, the monitor's channel when its output has drawn to its end. In the application's role
the run reads its keys until the last branch has ended, as the pause cases' stand-in does
(AmdPauseCommandsStandIn.py): `p` makes its sinks' bin forget the ends it was given, at `r` each branch that
has ended says its end again, and the bin's own end comes once it has every branch's; where the launch asks
for GStreamer's log of its bins (GST_DEBUG=bin:5) the bin's lines are written. The launcher is past its
commands at its last pair.

The stage's stream is the panorama, and the render sink's output is the stitched monitor: it takes every
picture, plays the sound and keeps the pace, and draws the pictures its window shows. Launched with the
desktop's channels it is the channel `stitched`, beside a camera's channel for each window the launch names;
every channel starts hidden, and the route owner's rules select among them (a newer request only; the shown
channel armed again; the channel that is left says that it is switched off; `none`; a channel without a
window). A camera's channel converts only what it shows. A channel answers `ready` at the first picture its
window draws after it was selected or armed. A window launched without channels shows the monitor and has
nothing to select. The run says at its end what each channel's draws did.

Where the two programs differ: the launcher says the monitor's size before it plays, serves its commands and
makes its selection before it reads a pair, answers a seek before the new place's first pair, gives a capture
of `main` the monitor's picture with its identity and refuses a channel the stage has not with a reason. The
application says which stage it plays, announces and arms the launch's channel under request 2 once its graph
plays, answers a seek some pairs into the new place and takes none meanwhile, gives a capture of `main` a
picture with no identity and refuses a channel the stage has not without a reason.

The game is claimed while the run plays and is left with what a playback writes.
"""
from decimal import Decimal
from fractions import Fraction
import json
import math
import os
from pathlib import Path
import queue
import sys
import threading
import time


IN_STEP = "STAND_IN_READ_IN_STEP"
# Whether the launch is read in step, the lines it has said, how many of them its case has read, whether its
# input has ended, and how long the run has stood to be read.
STEP = dict(on=False, said=0, read=0, closed=False, stood=0.0)


def stand(text):
    """In a launch that is read in step, the run stands behind what it has just said until its case has read
    it, and has sent what it made the case send."""
    STEP["said"] += text.count("\n") + 1
    if STEP["on"]:
        began = time.monotonic()
        while STEP["read"] < STEP["said"] and not STEP["closed"]:
            time.sleep(0.0002)
        STEP["stood"] += time.monotonic() - began


def clock():
    """The run's own time: it stands while the run stands to be read."""
    return time.monotonic() - STEP["stood"]


def say(text):
    sys.stdout.write(text + "\n")
    sys.stdout.flush()
    stand(text)


def complain(text):
    print(text, file=sys.stderr, flush=True)
    stand(text)


def main():
    told = json.loads(os.environ["STITCHED_STAND_IN"])
    STEP["on"] = os.environ.get(IN_STEP) == "1" and told.get("fault") != "out_of_step"
    heard = open(told["input"], "a") if told.get("input") else None
    if heard:
        heard.write("%s=%s\n" % (IN_STEP, os.environ.get(IN_STEP, "")))
        heard.flush()
    fault, application = told.get("fault") or "", told["application"]
    game, start, limit, sinks, options = None, Decimal(0), None, "", {}
    windows, active, realtime, stage, named_window, words = [], None, False, False, False, sys.argv[1:]
    while words:
        word = words.pop(0)
        if word == "-g":
            game = words.pop(0)
        elif word.startswith("--start-time="):
            start = Decimal(word.split("=", 1)[1])
        elif word.startswith("-t="):
            limit = Fraction(word.split("=", 1)[1])
        elif word.startswith("--enable-sinks="):
            sinks = word.split("=", 1)[1]
        elif word.startswith("--ui-preview-windows="):
            windows = [named.split(":", 1)[0] for named in word.split("=", 1)[1].split(",")]
        elif word.startswith("--ui-preview-active="):
            active = word.split("=", 1)[1]
        elif word.startswith("--render-window-id="):
            named_window = True
        elif word == "--render-realtime":
            realtime = True
        elif word == "--stitching-calibration-only":
            stage = True
        elif word.startswith("--options="):
            for assignment in word.split("=", 1)[1].split(","):
                key, value = assignment.split("=", 1)
                options[key] = value
        elif word != "--enable-sources=URI-MULTIPLE":
            complain(f"no stitched playback: {word}")
            return 78
    kinds = set(sinks.split(","))
    if game is None or not stage or "RENDER" not in kinds or not kinds <= {"RENDER", "FAKE"}:
        complain("no stitched playback with the render sink")
        return 78
    if windows and ("stitched" not in windows or "program" in windows or active is None or named_window):
        complain("the desktop's channels of a stitched playback need Stitched's window and an initial channel")
        return 78
    if os.environ.get("HSTREAM_AMD_PROGRAM_RUNNER"):
        if not application:
            complain("a stitched playback is launched under no runner's name")
            return 78
        # The application has one Program graph: it plays under the launcher's runner variable and says so.
        complain("AMD session: HSTREAM_AMD_PROGRAM_RUNNER=%s is ignored: this program has one Program graph."
                 % os.environ["HSTREAM_AMD_PROGRAM_RUNNER"])
    if os.environ.get("HSTREAM_AMD_PREVIEW_OFFSCREEN") != "1":
        complain("the stand-in has no window to draw into")
        return 78
    if any(key.startswith(("pipeline.primary-gie", "runtime.amd.model_cache")) for key in options):
        complain("a stage without a model is given no detector and no model cache")
        return 78

    rate = Fraction(*told["rate"])
    period = Fraction(10**9) / rate
    phase = Fraction(told["phase_ns"])
    origin = Fraction(start) * 10**9
    first = max(0, math.ceil((origin - phase) / period))
    if fault == "first_late":
        first += 1
    count = max(0, told["pairs"] - first)
    if limit is not None:
        count = min(count, math.ceil(limit * rate)) + (fault == "one_more")

    state = Path(os.environ["HM_GAME_DIR"]) / game / "_hockeymon"
    claim = state / "game-operation.yaml"
    claim.write_text("owner: stand-in\n")
    sound = options.get("pipeline.hmaudio.enable") != "0"
    paced = realtime
    desktop = bool(windows)
    mask_file = state / "rink_mask_0.png"
    asked = os.environ.get("HSTREAM_UI_PREVIEW_OVERLAYS", "").split(",")

    def native(picture):
        """A picture as a preview shows it: in its own shape, as large as the launch's budget for one preview
        allows, never enlarged, both sides even. A launch that names no budget has all it asks for."""
        budget = int(options.get("desktop_preview.max_gpu_bytes", 2**62))
        side = min(int(options.get("desktop_preview.max_width", 16384)),
                   int(options.get("desktop_preview.max_height", 16384)))
        pool = int(options.get("runtime.amd.output_pool_frames", 8))

        def stored(width, height):
            return ((width * 4 + 255) & ~255) * height * (pool + 2)
        width, height = picture
        scale = min(1.0, side / width, side / height)
        size = max(2, int(width * scale) & ~1), max(2, int(height * scale) & ~1)
        while stored(*size) > budget:
            scale *= min(0.999, math.sqrt(budget / stored(*size)))
            size = max(2, int(width * scale) & ~1), max(2, int(height * scale) & ~1)
        return size

    pictures = {"stitched": tuple(told["canvas"]), "source0": tuple(told["cameras"][0]),
                "source1": tuple(told["cameras"][1])}
    channels = {}
    for name in (windows if desktop else ["stitched"]):
        size = native(pictures[name])
        if fault == "wrong_size" and name == "source1":
            size = (size[0] + 2, size[1])
        # With `monitor_size` the monitor's own picture is not the budget's: the launcher says that size in
        # its record, and the monitor's channel says it in its answers.
        if fault == "monitor_size" and name == "stitched":
            size = (size[0] + 2, size[1])
        channels[name] = dict(shown=not desktop, request=0, owed=False, again=False, pictures=0, cleared=0,
                              size=size, mask=False, drawn=0, captures=[])
    run = dict(at=first, end=first + count, sequence=0, pairs=0, paused=False, stopping=False, closed=False,
               operation=0, selected="", overlay=0, layers=[word in asked for word in ("players", "play", "rink")],
               pause=0, epoch=1, due=time.monotonic(), waits=False, waited_from=None, burst=0, answer=None,
               paused_picture=None)

    lines = queue.Queue()

    def read():
        for line in sys.stdin:
            line = line.rstrip("\n")
            if heard:
                heard.write(line + "\n")
                heard.flush()
            if line.startswith("#read "):
                # How many of the run's lines its case has read: the word of a launch that is read in step.
                STEP["read"] = int(line.split()[1])
            else:
                lines.put(line)
        STEP["closed"] = True
        lines.put(None)

    threading.Thread(target=read, daemon=True).start()

    def answer(channel, status, request, message):
        say("HSTREAM_PREVIEW channel=%s status=%s generation=%d message=%s" % (channel, status, request, message))

    def presented(name):
        """A channel answers that its window has drawn a picture of the selection."""
        channel = channels[name]
        request = channel["request"] - 1 if fault == "old_request" else channel["request"]
        answer(name, "ready", request, "First GPU frame presented resolution=%dx%d" % channel["size"])

    def select(name, request):
        """The route owner's rules, with the launcher's records for the channel that is left."""
        if not desktop:
            if fault == "window_hidden" and name == "none":
                channels["stitched"]["shown"] = False
            if application:
                complain("runtime preview activation failed: GPU-native UI previews are not configured")
            if not application or fault == "window_records":
                answer(name, "unavailable", request, "Desktop preview windows were not configured")
            return
        if request <= run["operation"] and fault != "stale_served":
            answer(name, "stale", request, "activation generation is not newer than %d" % run["operation"])
            return
        previous = run["selected"]
        if previous and previous == name:
            run["operation"] = request
            channels[name].update(request=request, owed=True)
            if fault == "ready_first":
                channels[name]["owed"] = False
                presented(name)
            answer(name, "activated", request, "GPU preview branch re-armed")
            return
        if previous:
            channels[previous].update(shown=False, owed=False)
            if fault != "no_deactivated":
                answer(previous, "deactivated", request, "GPU preview hidden and idle")
        run["selected"], run["operation"] = "", request
        if name == "none":
            answer(name, "deactivated", request, "all GPU preview branches are inactive")
            return
        if name not in channels:
            answer(name, "unavailable", request, "the requested camera source is unavailable")
            return
        run["selected"] = name
        channels[name].update(shown=True, request=request, owed=True)
        if fault == "ready_first":
            channels[name]["owed"] = False
            presented(name)
        answer(name, "activated", request, "GPU preview branch activated")

    def captured(asked_as, name, path):
        """A capture's records: the picture's size, and its identity, which is the request the channel is
        shown under and the time of the newest picture on its timeline. A paused run shows one picture."""
        channel = channels[name]
        at = run["pairs"] if fault == "capture_carries_on" else run["sequence"]
        if run["paused"]:
            # With `paused_changes` the window of a paused run goes on to another picture between two captures.
            at = run["paused_picture"]
            if fault == "paused_changes":
                run["paused_picture"] += 1
        Path(path).write_bytes(b"picture %d of timeline %d\n" % (at, run["epoch"]))
        moment = round(max(0, at - 1) * period)
        if fault == "capture_stands":
            moment = run.setdefault("stood", moment)
        say("runtime preview frame channel=%s path=%s width=%d height=%d" % ((asked_as, path) + channel["size"]))
        # A capture of `main` by the application is the render sink's picture: no identity.
        plain = asked_as == "main" and (application != (fault == "main_other"))
        if not plain:
            say("runtime preview frame identity channel=%s path=%s generation=%d pipeline-pts-ns=%d" % (
                asked_as, path, channel["request"] - (fault == "capture_old_request"), moment))

    def capture(asked_as, path):
        """A picture of what a channel's window presents. `main` is the monitor's window. A channel the stage
        has not is refused, by the launcher with a reason; a channel that is not shown has no picture; one
        that has drawn nothing on its timeline yet, as straight behind a seek, is answered at its next draw."""
        name = "stitched" if asked_as == "main" else asked_as
        if name not in channels:
            reason = ("" if application != (fault == "program_other")
                      else " message=This run has no preview of that channel")
            say("runtime preview frame unavailable channel=%s path=%s%s" % (asked_as, path, reason))
        elif (not channels[name]["shown"] and not (fault == "hidden_captured" and name == "source0")) or (
                fault == "capture_unavailable" and run["epoch"] > 1) or (
                fault == "main_no_picture" and asked_as == "main"):
            say("runtime preview frame unavailable channel=%s path=%s message=GPU preview has not presented "
                "a frame" % (asked_as, path))
        elif channels[name]["drawn"] or fault == "hidden_captured":
            captured(asked_as, name, path)
        else:
            channels[name]["captures"].append((asked_as, path))

    def command(line):
        words = line.split()
        if not words:
            return
        name = words[0]
        if name == "q" and len(words) == 1:
            run["stopping"] = True
        elif name == "@set-preview-active" and len(words) == 3:
            select(words[1], int(words[2]))
        elif name == "@set-preview-overlays" and len(words) == 5:
            generation, chosen = int(words[1]), [word == "1" for word in words[2:]]
            shown = "players=%d play=%d rink=%d" % tuple(chosen)
            if generation <= run["overlay"] and fault != "stale_layers_applied":
                say("HSTREAM_PREVIEW_OVERLAYS status=failed generation=%d %s reason=stale-generation"
                    % (generation, shown))
            else:
                run["overlay"], run["layers"] = generation, chosen
                say("HSTREAM_PREVIEW_OVERLAYS status=applied generation=%d %s" % (generation, shown))
        elif name == "@set-render-audio-muted" and len(words) == 2:
            if sound and fault != "mute_no_branch":
                say("HSTREAM_RENDER_AUDIO muted=%s branches=1" % words[1])
            elif application:
                complain("runtime command failed: no local render-audio branch is active")
            else:
                say("HSTREAM_RENDER_AUDIO muted=%s branches=0" % words[1])
        elif name == "@reset-progress-rate" and len(words) == 2:
            say("HSTREAM_PROGRESS status=reset generation=%s stage=0" % words[1])
        elif name in ("@process-pause", "@process-resume") and len(words) == 2 and words[1].isdigit():
            generation, pause = int(words[1]), name == "@process-pause"
            if not ((pause and generation > run["pause"]) or (not pause and generation == run["pause"])):
                say("runtime command ignored: stale process pause/resume generation=%d" % generation)
                return
            if not pause and fault == "refused_resume" and sound and paced:
                complain("ERROR: Program audio device refused resume")
                claim.unlink()
                os._exit(1)
            run["pause"], run["paused"] = generation, pause and fault != "pause_plays_on"
            run["paused_picture"] = run["sequence"]
            if not pause:
                run["due"] = time.monotonic()
            if fault == "no_resumed" and not pause:
                return
            # With `pause_late` the run stands at once and says so later than a desktop waits for it.
            if fault == "pause_late" and pause:
                time.sleep(told.get("late", 5.5))
            say("HSTREAM_PROCESS_PAUSE status=%s generation=%d" % ("prepared" if pause else "resumed", generation))
        elif name in ("p", "r") and len(words) == 1:
            # The application's two keys: its pipeline waits in PAUSED, and plays again. The launcher has none.
            if not application:
                if fault != "key_unanswered":
                    complain("runtime command failed: unsupported or malformed AMD Program command")
            elif name == "p":
                run["waits"] = fault != "key_plays_on"
                run["waited_from"] = time.monotonic()
            else:
                # With `key_late_pictures` the monitor's clock ran on while the pipeline waited: every picture
                # it is given afterwards is late, and each is shown as it comes until the time is made up.
                if fault == "key_late_pictures" and run["waited_from"] is not None:
                    run["burst"] = int((time.monotonic() - run["waited_from"]) * rate)
                run["waits"] = False
                run["due"] = time.monotonic()
        elif name in ("@seek", "@seek-relative") and len(words) == 3:
            if run["answer"] is not None:
                # The application takes no seek until it has answered the one before.
                say("HSTREAM_SEEK status=rejected generation=%s reason=seek-in-progress" % words[2])
                return
            if name == "@seek-relative":
                # A jump counts from where the run stands: the next pair's place. With `jump_forward` a jump
                # back goes forward.
                stands = int(round(phase + run["at"] * period) - origin)
                delta = int(words[1])
                words[1] = str(max(0, stands + (abs(delta) if fault == "jump_forward" else delta)))
            target = origin + int(words[1])
            run["at"] = max(0, math.ceil((target - phase) / period)) + (fault == "seek_elsewhere")
            # With `ahead_after_seek` a paced run's first pairs of the new place come at once.
            if fault == "ahead_after_seek" and paced:
                run["burst"] = 45
            run["end"] = min(told["pairs"], run["at"] + count)
            run["sequence"] = 0
            run["epoch"] += 1
            for channel in channels.values():
                channel["drawn"] = 0
            # A seek starts the previews' timelines again: the selection is ready again once it has drawn.
            # With `seek_no_ready` it is not.
            if run["selected"] and fault != "seek_no_ready":
                channels[run["selected"]]["owed"] = True
            # With `seek_said_elsewhere` a seek to a place is acknowledged a second further on than the place
            # it was asked for, and lands where it was asked.
            said_at = int(words[1]) + (10**9 if fault == "seek_said_elsewhere" and name == "@seek" else 0)
            answered = "HSTREAM_SEEK status=ok generation=%s position_ns=%d" % (words[2], said_at)
            if not application:
                # The launcher answers before it reads a pair of the new place.
                say(answered)
            elif fault != "seek_unanswered":
                # The application answers behind the new place's first picture: here `answer_in` pairs into
                # the place, by when the window has drawn there.
                run["answer"] = [answered, told.get("answer_in", 8)]
                if run["answer"][1] <= 0:
                    say(answered)
                    run["answer"] = None
        elif name == "@capture-preview-frame" and len(words) == 3:
            capture(words[1], words[2])
        else:
            complain("runtime command failed: unsupported or malformed command")

    def serve(until):
        """Takes the commands that come until the next pair is due; a paused run waits for its resume or
        its stop."""
        while not run["stopping"]:
            wait = until - time.monotonic()
            held = run["paused"] or run["waits"]
            if run["closed"]:
                if held:
                    run["stopping"] = True
                    return
                if wait <= 0:
                    return
                time.sleep(wait)
                continue
            if held:
                wait = 0.02
            try:
                line = lines.get(timeout=wait) if wait > 0 else lines.get_nowait()
            except queue.Empty:
                if wait <= 0 and not held:
                    return
                continue
            if line is None:
                run["closed"] = True
            else:
                command(line)

    def converts(name):
        """The monitor converts a picture: it says once, where the Rink layer is asked for, that it has the
        layer's mask."""
        channel = channels[name]
        if desktop and run["layers"][2] and name == "stitched" and not channel["mask"]:
            channel["mask"] = True
            say("HSTREAM_PREVIEW_OVERLAY channel=%s rink-mask=%s status=loaded" % (name, mask_file))

    def draws(name):
        """The window draws a picture; the first of a selection is answered, and so is a capture that waited
        for the timeline's first picture."""
        channel = channels[name]
        channel["pictures"] += 1
        channel["drawn"] += 1
        for asked_as, path in channel["captures"]:
            captured(asked_as, name, path)
        channel["captures"] = []
        if channel["again"]:
            channel["again"] = False
            presented(name)
        if channel["owed"]:
            channel["owed"] = False
            presented(name)
            channel["again"] = fault == "extra_ready" and name == "stitched"

    def pair():
        if fault == "restarts" and run["pairs"] == 6:
            run["sequence"] = 0
        if fault == "pair_skipped" and run["sequence"] == 7:
            run["at"] += 1
        sequence = run["sequence"]
        if fault == "gap" and sequence >= 5:
            sequence += 1
        moment = round(phase + run["at"] * period)
        say("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (sequence, moment))
        run["at"] += 1
        run["sequence"] += 1
        run["pairs"] += 1
        if os.environ.get("HSTREAM_UI_PARENT_PID") == str(os.getppid()):
            # A playback record, which says the recording's length from the launch's start.
            processed = round(run["pairs"] * period)
            total = round(count * period) if limit is not None else round(phase + told["pairs"] * period - origin)
            say("HSTREAM_PROGRESS processed_ns=%d total_ns=%d remaining_ns=%d eta_ns=%d speed_x=1.000000 "
                "fps=60.000000 fps_avg=60.000000 fraction=%.6f stage=0 instance=aggregate instances=1 "
                "generation=1%s" % (processed, total, max(0, total - processed), max(0, total - processed),
                                    processed / max(1, total), " topology=1" if application else ""))
        # The application's answer to a seek, here some pairs into the new place.
        if run["answer"] is not None:
            run["answer"][1] -= 1
            if run["answer"][1] <= 0:
                say(run["answer"][0])
                run["answer"] = None
        # With `map_drawn`, the monitor says of each picture that it drew the desktop's rink map on it.
        if mapped and fault == "map_drawn":
            say("HSTREAM_RINK_MAP_FRAME channel=stitched run=7 status=ready players=0")
        # The monitor takes every picture, and draws the ones its window shows.
        monitor = channels["stitched"]
        converts("stitched")
        if monitor["shown"]:
            draws("stitched")
        else:
            monitor["cleared"] += 1
        # A camera's channel converts what it shows, and nothing else.
        for name in ("source0", "source1"):
            if name in channels and channels[name]["shown"]:
                draws(name)

    # With `map_said`, a run whose environment asks for the desktop's rink map says that it has prepared
    # one, as Program's preview does; a stitched playback says nothing of a map.
    mapped = os.environ.get("HSTREAM_UI_PREVIEW_RINK_MAP") == "1"
    if mapped and fault == "map_said":
        say("HSTREAM_RINK_MAP status=ready teams=unknown run=%s" %
            os.environ.get("HSTREAM_UI_PREVIEW_RINK_MAP_RUN", "0"))
    # The start: what each program says of the stage, the announcement and the launch's own selection.
    if not application and fault != "no_size":
        say("HSTREAM_AMD_STITCHED_PREVIEW width=%d height=%d" % channels["stitched"]["size"])
    if application or fault == "stage_said":
        if fault != "no_stage":
            say("HSTREAM_PIPELINE_MODE mode=stitching-calibration-only downstream-video-stages=disabled")
    if application and fault == "size_said":
        say("HSTREAM_AMD_STITCHED_PREVIEW width=%d height=%d" % native(pictures["stitched"]))
    if desktop:
        if application:
            # The launch's channel is the route owner's under 1, without a word, and is announced and
            # selected again once the graph is asked to play.
            run["operation"] = 1
            if active in channels:
                run["selected"] = active
                channels[active].update(shown=True, request=1)
        first_request = 2 if application else 1
        if fault != "no_runtime":
            say("HSTREAM_PREVIEW_RUNTIME status=ready channel=%s generation=%d" % (active, first_request))
        select(active, first_request)
    if not application:
        # The launcher serves the commands it finds before it reads a pair.
        time.sleep(0.05)
        if fault != "window_answers_late":
            serve(time.monotonic())
    played_first = told.get("plays_first", 2) if application else (2 if fault == "window_answers_late" else 0)
    pace = float(period) / 10**9 if paced else told["pace"]
    # With `plays_ahead`, a paced run's first pairs come at once: three quarters of a second of video.
    run["burst"] = 45 if fault == "plays_ahead" and paced else 0
    while run["at"] < run["end"]:
        if run["burst"] > 0:
            run["burst"] -= 1
            time.sleep(0.001)
        elif played_first > 0:
            played_first -= 1
            time.sleep(pace)
        elif fault != "out_of_step":
            serve(run["due"])
        if run["stopping"]:
            if fault == "plays_on_after_stop":
                # A run that does not stop at its stop: it plays six seconds on, a pair every half second.
                run["stopping"], run["end"], pace = False, min(told["pairs"], run["at"] + 13), 0.5
                fault = ""
                continue
            break
        pair()
        run["due"] = max(run["due"], time.monotonic()) + pace

    def bin_says(text):
        """GStreamer's own log of the sinks' bin, where the launch asked for it."""
        if application and "bin:5" in os.environ.get("GST_DEBUG", "") and fault != "no_bin_lines":
            complain("0:00:%012.9f %d 0x55d0c0de DEBUG                    bin "
                     "gstbin.c:1:gst_bin_stand_in:<sink_bin> %s" % (time.monotonic() % 60, os.getpid(), text))

    def play_out():
        """The recording's own end: whether the pipeline's end came."""
        # The sink that discards ends at once; the monitor's channel when its output has ended.
        branches = ["sink_sub_bin%d" % place for place in range(len(kinds))]
        early, late = told.get("ends", [0.02, 0.1])
        if fault == "ends_at_once":
            late = early
        times = [early + (late - early) * place / max(1, len(branches) - 1) for place in range(len(branches))]
        # The branches end by the run's own time, which stands while the run stands to be read: a key that
        # an end is answered with is in before the next end comes.
        began, ended, kept, waits, stop = clock(), [], set(), False, None
        while clock() - began < 20:
            for name, at in zip(branches, times):
                if name not in ended and clock() - began >= at:
                    ended.append(name)
                    kept.add(name)
                    bin_says("[msg 0x7f00] handling child %s message of type eos" % name)
            if kept == set(branches) and not waits:
                bin_says("all sinks posted EOS, posting seqnum #1")
                # A pipeline goes down behind its end, and GStreamer's bin lets go of its ends once more on
                # that way: a real launch's log has this line behind the bin's own end, every time. It is no
                # forgetting between two ends, and the case's reading has to tell the two apart.
                bin_says("clearing EOS elements")
                return True
            if stop is not None and clock() >= stop:
                return False
            if fault == "out_of_step" and len(ended) < len(branches):
                # It takes no key before both ends have come.
                time.sleep(0.002)
                continue
            try:
                line = lines.get(timeout=0.005)
            except queue.Empty:
                continue
            if not application or line not in ("p", "r", "q"):
                # The launcher is past its commands.
                continue
            if line == "p" and not waits:
                # The bin on its way to PAUSED forgets every end it was given.
                waits = True
                kept.clear()
                bin_says("clearing EOS elements")
            elif line in ("r", "q") and waits:
                # Every sink at its end says it again when the pipeline plays; a stop plays a pipeline that
                # waits. With the fault the bin drops the ends that are said again.
                waits = False
                for name in ended:
                    if fault != "end_lost":
                        kept.add(name)
                        bin_says("[msg 0x7f00] handling child %s message of type eos" % name)
            if line == "q":
                stop = clock() + told.get("stop_wait", 0.5)
        return False

    lost = False
    if limit is None and not run["stopping"]:
        lost = not play_out()
    for name in sorted(channels):
        if fault == "no_drawn_record" and name == "stitched":
            continue
        drawn = 0 if fault == "drawn_zero" and name == "stitched" else channels[name]["pictures"]
        if fault == "drawn_one" and name == "stitched":
            # A monitor that stops drawing behind its first picture.
            drawn = 1
        if fault == "drawn_three_more" and name == "stitched":
            # A monitor that draws three pictures it has no pair for.
            drawn += 3
        cleared = channels[name]["cleared"] + (fault == "window_cleared" and name == "stitched")
        say("HSTREAM_AMD_PREVIEW_DRAWN channel=%s pictures=%d cleared=%d" % (name, drawn, cleared))
    if fault == "error_line":
        complain("ERROR from element hmstitcher0: Internal data stream error.")
    if fault == "miopen_error":
        complain("MIOpen Error: /cache/x.ukdb: unable to open database file")
    if fault != "no_complete":
        say("HSTREAM_AMD_COMPLETE frames=%d track-observations=%d" % (run["pairs"], 5 if fault == "tracks" else 0))
    if lost:
        # The monitor's output had ended, and the pipeline's end did not come: the stop gives up on it. A
        # launch without an archive has no file to finish and ends well all the same.
        complain("Display-only pipeline did not post EOS before shutdown; stopping without output finalization")

    # What a playback leaves in the game.
    for journal in (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1"):
        (state / journal).write_bytes(b"")
    (state / "manifest.json").write_bytes((state / "manifest.json").read_bytes())
    if application:
        (state / "config.yaml").write_bytes((state / "config.yaml").read_bytes())
    if fault == "stranger":
        (state / "left-behind.txt").write_text("left\n")
    if fault != "claim_left":
        claim.unlink()
    if fault == "leaves_a_process":
        if os.fork() == 0:
            for descriptor in (0, 1, 2):
                os.close(descriptor)
            time.sleep(4)
            os._exit(0)
    return 3 if fault == "status" else 0


if __name__ == "__main__":
    sys.exit(main())
