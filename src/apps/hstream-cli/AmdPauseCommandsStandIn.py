#!/usr/bin/env python3
"""A program that behaves as a Program launch does when it is paused and talked to, without a device.

    AmdPauseCommandsStandIn.py -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=SINKS --start-time=S
        [-t=L] [--clip-end-time=E] [--options=KEY=VALUE]... [--progress-ui] [--progress-ui-refresh-ms=N]

It is what amd_pause_commands_case_test plays the pause, property, tone and progress cases against
(AmdPauseCommandCases.py): the cases' expectations are held to a program that meets them in either role, and to
the same program doing one thing wrong.

PAUSE_COMMANDS_STAND_IN is a JSON document:
    rate         [numerator, denominator]: the pairs a second
    phase_ns     the time of the recording's pair 0
    pairs        how many pairs the recording holds
    application  true: it answers as the one application does; false: as the AMD launcher does
    pace         seconds between two pairs
    timeout      seconds an output waits for its next picture before it fails: the clock a pause has to stop
    interval     seconds between two playback records in the application's role; its progress screen has its
                 rows from the first of them on, four intervals into the run
    plays_first  in the application's role, the pairs it reports before it reads its input: the application
                 reads its commands once its graph plays (2 where this is not given; the launcher reads
                 them before its first pair)
    ends         [first, last]: seconds after the last pair of a run that plays to the recording's end at
                 which the first and the last branch of its sinks end ([0.02, 0.1] where this is not given)
    ends_of_archives  the same for a run whose branches are all archives, where it is given: archives can be
                 whole together, where a sink that drops pictures ends ahead of an archive beside it
    stop_wait    seconds a stop waits for the pipeline's end before the run fails (0.5 where not given)
    fault        the one thing it does wrong, or nothing (the names are the branches below)

A pair K has the time phase_ns + K periods; a run plays the pairs from the first one at or after its start, and
a bounded run ceil(length x rate) of them. A run with no bound plays to the recording's last pair, and then each
branch of its sinks ends in its turn: an archive when it is whole, the sink that drops Program's pictures
beside the stitched archive at once. In the application's role the run reads its keys until the last branch
has ended: `p` makes its sinks' bin forget the ends it was given, and at `r` each branch that has ended says
its end again; the bin's own end, and with it the run's, comes once it has every branch's. Where the launch
asks for GStreamer's log of its bins (GST_DEBUG=bin:5) the bin's lines are written as GStreamer writes them. The
launcher is past its commands at its last pair. A command is taken between two pairs, once its line has ended. A
paused run reports no pair until it is resumed or stopped, but for the application's two pairs under way
where Program's picture has no output to wait behind; the time it is paused for does not count against its
outputs' clock. An archive is a text here: how many pictures it holds, each picture's level, which follows
the exposure its pair was stitched under, and the players' layers each was drawn with. The game is claimed
while the run plays and is left with what a playback writes.
"""
import base64
from decimal import Decimal
from fractions import Fraction
import json
import math
import os
from pathlib import Path
import queue
import signal
import sys
import threading
import time

REFUSED = "runtime command failed: unsupported or malformed AMD Program command"
TONE = (("Bring_Up_Shadows", "Bring up shadows (%)", 0, 100, "shadow-lift", 1),
        ("Lift_Shadow_Black_Point", "Lift black point too (stronger)", 0, 1, "shadow-lift-black-point", 1),
        ("Exposure_x100", "Exposure x100", 0, 130, "exposure", 100))
# What a command may set, with the range of each.
ALLOWED = {
    "hmstitcher0": {"exposure": (0, 1.3), "shadow-lift": (0, 100), "shadow-lift-black-point": (0, 1)},
    "playcropper0": {"exposure": (0, 1.3), "shadow-lift": (0, 100), "shadow-lift-black-point": (0, 1),
                     "scoreboard-perspective-polygon": None},
    "dsplaytracker0": {"dynamic-acceleration-scaling": (0, 10)},
}


def say(text):
    sys.stdout.write(text + "\n")
    sys.stdout.flush()


def number(text):
    """A value as the elements keep it: the text of a number without a trailing nought."""
    value = float(text)
    return str(int(value)) if value == int(value) else repr(value)


def main():
    told = json.loads(os.environ["PAUSE_COMMANDS_STAND_IN"])
    fault, application = told.get("fault") or "", told["application"]
    game, start, limit, clip_end, sinks, options = None, None, None, None, "", {}
    screen, words = False, sys.argv[1:]
    while words:
        word = words.pop(0)
        if word == "-g":
            game = words.pop(0)
        elif word.startswith("--start-time="):
            start = Decimal(word.split("=", 1)[1])
        elif word.startswith("-t="):
            limit = Fraction(word.split("=", 1)[1])
        elif word.startswith("--clip-end-time="):
            clip_end = Decimal(word.split("=", 1)[1])
        elif word.startswith("--enable-sinks="):
            sinks = word.split("=", 1)[1]
        elif word.startswith("--options="):
            key, value = word.split("=", 2)[1:]
            options[key] = value
        elif word == "--progress-ui":
            screen = True
        elif word != "--enable-sources=URI-MULTIPLE" and not word.startswith("--progress-ui-refresh-ms="):
            print(f"no Program launch: {word}", file=sys.stderr)
            return 78
    named = {"ENCODE_FILE": "video_out.output_video_path", "ENCODE_PROGRAM_4K_FILE": "pipeline.sink6.output-file",
             "ENCODE_PROGRAM_MOBILE_FILE": "pipeline.sink7.output-file",
             "ENCODE_STITCHED_FILE": "pipeline.sink5.output-file"}
    if game is None or start is None or not sinks or (sinks != "FAKE" and not set(sinks.split(",")) <= set(named)):
        print("no Program launch", file=sys.stderr)
        return 78
    if not application and os.environ.get("HSTREAM_AMD_PROGRAM_RUNNER") != "streaming":
        print("the launcher was not asked for the shared graph", file=sys.stderr)
        return 78
    if application and os.environ.get("HSTREAM_AMD_PROGRAM_RUNNER"):
        # The application has one Program graph: it plays under the launcher's runner variable and says so.
        print("AMD session: HSTREAM_AMD_PROGRAM_RUNNER=%s is ignored: this program has one Program graph."
              % os.environ["HSTREAM_AMD_PROGRAM_RUNNER"], file=sys.stderr)

    rate = Fraction(*told["rate"])
    period = Fraction(10**9) / rate
    first = max(0, math.ceil((Fraction(start) * 10**9 - Fraction(told["phase_ns"])) / period))
    if fault == "first_late":
        first += 1
    count = max(0, told["pairs"] - first)
    bounded = limit is not None
    if bounded:
        count = min(count, math.ceil(limit * rate)) + (fault == "one_more")
    elif clip_end is not None:
        count = min(count, math.ceil((Fraction(clip_end) - Fraction(start)) * rate))
    elif fault == "ends_early":
        count = max(0, count - 1)
    total_ns = round(count * period)
    if not bounded and clip_end is None:
        # A run with no bound says the recording's length from its start.
        total_ns = round(Fraction(told["phase_ns"]) + told["pairs"] * period - Fraction(start) * 10**9)

    state = Path(os.environ["HM_GAME_DIR"]) / game / "_hockeymon"
    claim = state / "game-operation.yaml"
    claim.write_text("owner: stand-in\n")
    archives = [] if sinks == "FAKE" else [options[named[sink]] for sink in sinks.split(",")]
    program_outputs = sinks != "FAKE" and set(sinks.split(",")) != {"ENCODE_STITCHED_FILE"}
    archive = archives[0] if archives else None
    if application:
        # The application writes into the files it made when its sinks were made; the launcher's files are
        # not under their names before they are whole.
        for path in archives:
            Path(path).write_bytes(b"")

    elements = {
        "hmstitcher0": {"exposure": number(options.get("video_out.tone.exposure", "0")), "shadow-lift": "0",
                        "shadow-lift-black-point": "0", "config-file": "saved.yaml"},
        "playcropper0": {"exposure": "0", "shadow-lift": "0", "shadow-lift-black-point": "0",
                         "scoreboard-perspective-polygon": ""},
        "dsplaytracker0": {"dynamic-acceleration-scaling": "1"},
    }
    paths = {name: "pipeline/%s_bin/%s" % (name.rstrip("0"), name) for name in elements}
    run = dict(pairs=0, levels=[], drawn=[], layers=0, generation=0, paused=False, keyed=False, stopping=False,
               interrupted=False, drawing=0, tone_request=0, progress=1, excluded=0.0, since=time.monotonic(),
               record=time.monotonic(), position=0)
    terminal = screen and os.isatty(2)
    if screen and not terminal and fault != "no_notice":
        print("--progress-ui requested, but stderr is not an interactive terminal; using regular output"
              if application else "--progress-ui could not take the terminal, which it needs stderr to be: the run "
              "prints as it does without it", file=sys.stderr, flush=True)
    if terminal:
        sys.stderr.write("\x1b[?1049h\x1b[?25l")
        sys.stderr.flush()

    lines = queue.Queue()

    def read():
        for line in sys.stdin:
            lines.put(line.rstrip("\n"))
        lines.put(None)

    threading.Thread(target=read, daemon=True).start()

    def interrupt(*_):
        run["stopping"] = run["interrupted"] = True
    signal.signal(signal.SIGINT, interrupt)

    def inspector(kind, request, status, session=(0, 1), **more):
        say("HSTREAM_PIPELINE_INSPECTOR " + json.dumps(dict(
            version=1, kind=kind, requestId=request, status=status, stage=session[0], generation=session[1], **more)))

    def fail(launcher, one):
        print("runtime command failed: " + (one if application else launcher), file=sys.stderr, flush=True)

    def assign(element, name, value, check_only=False):
        """One assignment of a command: what is wrong with it, or nothing once it is applied."""
        allowed = ALLOWED.get(element, {})
        if name not in allowed:
            return ("%s %s" % (element, name), "property is not live-mutable here: %s.%s" % (element, name))
        if name == "scoreboard-perspective-polygon":
            if not application:
                # The corners are the selector's to save, not a command's.
                return ("%s %s is not a command's to set" % (element, name), "")
        elif not allowed[name][0] <= float(value) <= allowed[name][1]:
            return ("%s %s=%s is out of range" % (element, name, value),
                    "value out of range for %s.%s=%s" % (element, name, value))
        if check_only:
            return None
        # Under a ten-bit stitch the stitcher holds the tone: the launcher applies a tone property that is
        # addressed to the cropper there, the application where it was addressed.
        routed = not application and element == "playcropper0" and name in ALLOWED["hmstitcher0"]
        if fault == "cropper_tone_swapped" and element == "playcropper0" and name in ALLOWED["hmstitcher0"]:
            routed = not routed
        target = elements["hmstitcher0" if routed else element]
        target[name] = value if name == "scoreboard-perspective-polygon" else number(value)
        return None

    def properties(element):
        listed = []
        for name, value in elements[element].items():
            text = name == "config-file"
            listed.append(dict(name=name, kind="string" if text else "float", applyMode="playing",
                               editable=not text,
                               value="[redacted]" if text and fault != "text_property_shown" else value))
        return listed

    def tone(words, query):
        request, stage, generation = (int(word) for word in words[:3])
        reply = dict(version=1, kind="descriptor" if query else "set-result", requestId=request)

        def answer(**more):
            say("HSTREAM_TONE_CONTROLS " + json.dumps(dict(reply, **more)))
        if request <= run["tone_request"] and fault != "typed_reapplied":
            return answer(status="error", stage=stage, generation=generation, reason="stale-request", message="")
        run["tone_request"] = request
        if (stage, generation) != (0, 1):
            return answer(status="error", stage=stage, generation=generation, reason="stale-session", message="")
        owner = "playcropper0" if fault == "typed_wrong_owner" else "hmstitcher0"
        if query:
            controls = [dict(id=control, value=round(float(elements[owner][name]) * divisor), label=label,
                             minimum=low, maximum=high, step=1, divisor=divisor)
                        for control, label, low, high, name, divisor in TONE]
        else:
            controls = []
            for word in words[3:]:
                control, value = word.split("=")
                name, divisor = next((spec[4], spec[5]) for spec in TONE if spec[0] == control)
                elements[owner][name] = number(str(int(value) / divisor))
                controls.append(dict(id=control, value=int(value)))
        return answer(status="ok", stage=stage, generation=generation, element=owner, highBitDepth=True,
                      controls=controls)

    def command(line):
        words = line.split()
        if not words:
            return
        name = words[0]
        if name == "q" and len(words) == 1:
            run["stopping"] = True
            # A stop behind the key's pause: a faulty application does not end well there.
            run["stopped_keyed"] = run["keyed"]
        elif name in ("p", "r") and len(words) == 1 and application:
            if fault == "key_refused":
                say(REFUSED)
            if fault != "key_plays_on":
                if name == "p" and not run["keyed"]:
                    run["began"] = time.monotonic()
                if name == "r" and run["keyed"]:
                    run["excluded"] += time.monotonic() - run["began"]
                run["keyed"] = name == "p"
        elif name in ("@process-pause", "@process-resume") and len(words) == 2 and words[1].isdigit():
            generation, pause = int(words[1]), name == "@process-pause"
            if not ((pause and generation > run["generation"]) or (not pause and generation == run["generation"])):
                say("runtime command ignored: stale process pause/resume generation=%d" % generation)
                return
            if pause and fault in ("no_acknowledgment", "wrong_word"):
                # The pause is not taken: the run plays on, with no word or with another.
                if fault == "wrong_word":
                    say("HSTREAM_PROCESS_PAUSE status=paused generation=%d" % generation)
                return
            run["generation"], run["paused"] = generation, pause
            if pause:
                run["began"] = time.monotonic()
                # The application answers with pairs under way. They wait behind a paused output; where
                # Program's picture has none (the stitched archive alone, the sink that discards) they come
                # out after the acknowledgment.
                run["under_way"] = 2 if application and not program_outputs else 0
                if fault == "slow_acknowledgment":
                    time.sleep(told["timeout"])
                if fault == "opens_while_paused" and archive and run["pairs"] == 0:
                    Path(archive).write_bytes(b"opened")
            else:
                run["excluded"] += time.monotonic() - run["began"]
            if pause or fault != "no_resume":
                say("HSTREAM_PROCESS_PAUSE status=%s generation=%d" % ("prepared" if pause else "resumed", generation))
            if pause and fault == "frame_after_pause":
                pair()
        elif name == "@set-properties" and len(words) >= 3:
            assignments = [part.split(None, 1) for part in line.split(None, 1)[1].split(";")]
            assignments = [(element, *rest.split("=", 1)) for element, rest in assignments]
            wrong = next((found for found in (assign(*one, check_only=True) for one in assignments) if found), None)
            if wrong and fault == "batch_partial":
                assign(*assignments[0])
            if wrong:
                return fail(*wrong)
            for element, key, value in assignments:
                if fault != "tone_ignored":
                    assign(element, key, value)
                say("runtime property %s %s=%s" % (element, key, value))
        elif name == "@set-property" and len(words) == 3:
            key, value = words[2].split("=", 1)
            wrong = assign(words[1], key, value)
            if wrong:
                return fail(*wrong)
            say("runtime property %s %s=%s" % (words[1], key, value))
        elif name == "@set-player-drawing" and len(words) == 3:
            generation, layers = int(words[1]), int(words[2])
            if generation <= run["drawing"] and fault != "drawing_not_stale":
                say("HSTREAM_PLAYER_DRAWING status=failed generation=%d layers=%d reason=stale-generation"
                    % (generation, layers))
            elif fault != "drawing_unanswered":
                run["drawing"] = generation
                if fault != "drawing_ignored":
                    run["layers"] = layers
                say("HSTREAM_PLAYER_DRAWING status=applied generation=%d layers=%d" % (generation, layers))
        elif name == "@inspect-pipeline" and len(words) == 4:
            request, session = int(words[1]), (int(words[2]), int(words[3]))
            if session != (0, 1) and fault != "stale_session_served":
                return inspector("graph", request, "error", session,
                                 message="Stale pipeline inspector stage/generation; wait for the current session "
                                 "and refresh")
            nodes = [dict(name=element, path=path, id="0:" + path, appIndex=0) for element, path in paths.items()]
            ids = [node["id"] for node in nodes]
            edges = [] if fault == "unlinked" else [dict(source=ids[0], sink=ids[2]), dict(source=ids[2], sink=ids[1])]
            inspector("graph", request, "ok", nodes=nodes, edges=edges)
        elif name == "@inspect-properties" and len(words) in (5, 6):
            path = base64.b64decode(words[5]).decode() if len(words) == 6 else ""
            element = next((element for element, known in paths.items() if known == path), None)
            if element is None:
                return inspector("properties", int(words[1]), "error", message="Unknown pipeline element")
            inspector("properties", int(words[1]), "ok", properties=properties(element))
        elif name == "@inspect-set-property" and len(words) == 8:
            path, key, value = (base64.b64decode(word).decode() for word in words[5:])
            element = next(element for element, known in paths.items() if known == path)
            if fault != "set_ignored":
                elements[element][key] = number(value)
            inspector("set-result", int(words[1]), "ok")
        elif name == "@reset-progress-rate" and len(words) == 2:
            generation = int(words[1])
            if generation < run["progress"] and fault != "stale_reset_accepted":
                say("HSTREAM_PROGRESS status=stale-reset generation=%d active_generation=%d stage=0 "
                    "instance=aggregate instances=1" % (generation, run["progress"]))
            else:
                if fault != "reset_not_carried":
                    run["progress"] = generation
                say("HSTREAM_PROGRESS status=reset generation=%d stage=0 instance=aggregate instances=1" % generation)
        elif name in ("@query-tone-controls", "@set-tone-controls") and len(words) >= 4 and (
                application or fault == "typed_answered"):
            tone(words[1:], name == "@query-tone-controls")
        else:
            say(REFUSED)

    def serve(wait):
        """Takes the commands that have come, waiting `wait` seconds for the first; a paused run waits for
        its resume or its stop."""
        while True:
            try:
                line = lines.get(timeout=wait)
            except queue.Empty:
                line = ""
            if line:
                command(line)
            if run["stopping"]:
                return
            if run["paused"] or run["keyed"]:
                if run["paused"] and (run.get("under_way") or fault == "not_held") and run["pairs"] < count:
                    time.sleep(told["pace"])
                    run["under_way"] = max(0, run.get("under_way", 0) - 1)
                    pair()
                wait = 0.02
                continue
            if not line:
                return
            wait = 0

    def pair():
        now, sequence = time.monotonic(), run["pairs"]
        run.setdefault("played", now)
        # The time a pause has lasted so far is no part of an output's wait, as the time of an earlier one.
        standing = now - run["began"] if run["paused"] or run["keyed"] else 0.0
        waited = now - run["since"] - (0 if fault == "clock_runs" else run["excluded"] + standing)
        if sequence and waited > told["timeout"]:
            # An output's own clock ran through a pause.
            print("ERROR from element sink_sub_bin_sink0: Program output pool stalled", file=sys.stderr, flush=True)
            claim.unlink()
            os._exit(1)
        run["since"], run["excluded"] = now, -standing
        if fault == "gap" and sequence == 5:
            sequence = 6
        moment = round(Fraction(told["phase_ns"]) + (first + run["pairs"]) * period)
        say("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (sequence, moment))
        gain = (1 + float(elements["hmstitcher0"]["exposure"])) * (1 + float(elements["playcropper0"]["exposure"]))
        run["levels"].append(100.0 if fault == "tone_flat" else 100.0 * gain)
        run["drawn"].append(run["layers"])
        run["pairs"] += 1
        processed = round(run["pairs"] * period)
        if fault == "position_falls" and run["pairs"] == 3:
            processed = 1
        if fault == "past_length" and run["pairs"] == 3:
            processed = total_ns + 1
        fields = ("processed_ns=%d total_ns=%d remaining_ns=%d eta_ns=%d speed_x=1.000000 fps=60.000000 "
                  "fps_avg=60.000000 fraction=%.6f stage=0 instance=aggregate instances=1 generation=%d" % (
                      processed, total_ns, max(0, total_ns - processed), max(0, total_ns - processed),
                      processed / max(1, total_ns), run["progress"]))
        if fault == "record_field":
            fields = fields.replace(" eta_ns=%d" % max(0, total_ns - processed), "")
        if not application or fault == "records_a_pair":
            say("HSTREAM_PROGRESS " + fields + (" topology=1" if application else ""))
        elif os.environ.get("HSTREAM_UI_PARENT_PID") == str(os.getppid()) and now - run["record"] >= told["interval"]:
            run["record"] = now
            say("HSTREAM_PROGRESS " + fields + " topology=1")
        if terminal:
            rows = "Output FPS 60.0  Dataset length 00:00:10  Processed 00:00:01  Remaining 00:00:09  Speed 1.0x"
            if fault != "screen_row_missing":
                rows += "  Stitching ENABLED"
            if application and now - run["played"] < 4 * told["interval"]:
                # The application's screen has no row before its first playback interval.
                rows = "Status starting"
            panel = "  streammux sink0:FAKE" if application else "  hmstitcher0 dsplaytracker0 playcropper0"
            sys.stderr.write("\x1b[H%s  %s%s\n" % (game, rows, panel))
            sys.stderr.flush()

    # Each program's own precision record; with the fault, the other program's.
    say("HSTREAM_HIGH_BIT_DEPTH mode=%s enabled=1 sources=%d unknown=0 minimum-source-bit-depth=%d" % (
        ("auto", 2, 10) if application != (fault == "others_precision") else ("forced-on", 0, 0)))
    inspector("session", 0, "ok")
    if fault == "pair_before_pause":
        pair()
    for _ in range(min(count, told.get("plays_first", 2) if application else 0)):
        time.sleep(told["pace"])
        pair()
    while run["pairs"] < count:
        serve(told["pace"])
        if run["stopping"]:
            break
        pair()
    if run["paused"] or run["keyed"]:
        # A stop ends a pause: the time the run was paused for is not its outputs' either.
        run["excluded"] += time.monotonic() - run["began"]
    if bounded and not run["stopping"]:
        # A pause that comes with the last pair: the application takes it and ends all the same; the
        # launcher is past its commands.
        try:
            line = lines.get(timeout=0.3)
        except queue.Empty:
            line = None
        if line and line.startswith("@process-pause ") and fault == "at_end_refuses":
            say("HSTREAM_PROCESS_PAUSE status=failed generation=%s reason=ending" % line.split()[1])
        elif line and line.startswith("@process-pause ") and application:
            say("HSTREAM_PROCESS_PAUSE status=prepared generation=%s" % line.split()[1])
    if run["stopping"] and application:
        # The pairs in flight when the stop came are played out.
        for _ in range(min(2, count - run["pairs"])):
            pair()
    if fault == "second_pause_late" and run["generation"] == 10:
        for _ in range(min(100, count - run["pairs"])):
            pair()
    if clip_end is not None:
        reason = "interrupted" if run["stopping"] and fault != "clip_reason" else "end-boundary"
        say("HSTREAM_CLIP_RESULT reason=" + reason)
    if terminal and fault != "screen_not_restored":
        sys.stderr.write("\x1b[?1049l\x1b[?25h")
        sys.stderr.flush()
    def bin_says(text):
        """GStreamer's own log of the sinks' bin, where the launch asked for it."""
        if application and "bin:5" in os.environ.get("GST_DEBUG", "") and fault != "no_bin_lines":
            print("0:00:%012.9f %d 0x55d0c0de DEBUG                    bin "
                  "gstbin.c:1:gst_bin_stand_in:<sink_bin> %s" % (time.monotonic() % 60, os.getpid(), text),
                  file=sys.stderr, flush=True)

    def play_out():
        """The recording's own end: whether the pipeline's end came."""
        if set(sinks.split(",")) == {"ENCODE_STITCHED_FILE"}:
            # The sink that drops Program's pictures ends at once; the archive when it is whole.
            branches = ["sink_sub_bin1", "stitched_archive"]
        else:
            branches = ["sink_sub_bin%d" % place for place in range(len(archives) or 1)]
        first, last = told.get("ends", [0.02, 0.1])
        if branches[-1] != "stitched_archive":
            first, last = told.get("ends_of_archives", [first, last])
        if fault == "ends_at_once":
            last = first
        times = [first + (last - first) * place / max(1, len(branches) - 1) for place in range(len(branches))]
        began, ended, kept, waits, stop = time.monotonic(), [], set(), False, None
        while time.monotonic() - began < 20:
            for name, at in zip(branches, times):
                if name not in ended and time.monotonic() - began >= at:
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
            if stop is not None and time.monotonic() >= stop:
                return False
            try:
                line = lines.get(timeout=0.005)
            except queue.Empty:
                continue
            if not application or line not in ("p", "r", "q"):
                # The launcher is past its commands.
                continue
            if line == "p" and fault == "key_refused_at_end":
                say(REFUSED)
            elif line == "p" and not waits:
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
                stop = time.monotonic() + told.get("stop_wait", 0.5)
        return False

    lost = False
    if not bounded and clip_end is None and not run["stopping"]:
        lost = not play_out()
    for place, path in enumerate(archives):
        # The copy that holds a picture less is the first, or with `copy_short` the last.
        short = (fault == "fewer_pictures" and place == 0) or (fault == "copy_short" and place == len(archives) - 1)
        pictures = run["pairs"] - short
        # A second run of one launch makes the same pictures; with `unsteady_picture` the control's does not.
        unsteady = 1000 if fault == "unsteady_picture" and "-again" in Path(path).name else 0
        Path(path).write_text(json.dumps(dict(frames=pictures, levels=run["levels"][:pictures],
                                              drawn=run["drawn"][:pictures], unsteady=unsteady)))
    if fault == "error_line":
        print("ERROR from element hmstitcher0: Internal data stream error.", file=sys.stderr, flush=True)
    if fault == "miopen_error":
        print("MIOpen Error: /cache/x.ukdb: unable to open database file", file=sys.stderr, flush=True)
    if fault != "no_complete":
        say("HSTREAM_AMD_COMPLETE frames=%d track-observations=%d" % (run["pairs"], 7 * run["pairs"]))
    if lost:
        # Every output was whole, and the pipeline's end did not come: the stop gives up on it.
        print("Pipeline EOS finalization timed out; encoded output may be incomplete", file=sys.stderr, flush=True)

    # What a playback leaves in the game.
    for journal in (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1"):
        (state / journal).write_bytes(b"")
    (state / "manifest.json").write_bytes((state / "manifest.json").read_bytes())
    if application:
        (state / "config.yaml").write_bytes((state / "config.yaml").read_bytes())
    if fault == "stranger":
        (state / "left-behind.txt").write_text("left\n")
    if fault == "artifact":
        (state / "hm_project.pto").write_text("changed\n")
    if fault not in ("claim_left", "screen_claim_left") or (fault == "screen_claim_left" and not run["interrupted"]):
        claim.unlink()
    if fault == "leaves_a_process":
        if os.fork() == 0:
            for descriptor in (0, 1, 2):
                os.close(descriptor)
            time.sleep(4)
            os._exit(0)
    if fault == "key_stop_fails" and run.get("stopped_keyed"):
        return 70
    return 255 if lost else 3 if fault == "status" else 0


if __name__ == "__main__":
    sys.exit(main())
