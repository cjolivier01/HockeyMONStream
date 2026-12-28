#!/usr/bin/env python3
"""A program that behaves as a stitched playback into the sink that discards does, without a device.

    AmdStitchedPlaybackStandIn.py -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=FAKE
        --stitching-calibration-only (--start-time=S | --options=playback.start_seconds=S)
        [-t=L | --clip-end-time=E]

It is what amd_stitched_playback_case_test plays the lifecycle harness's stitched playback case against: the
case's expectations are held to a program that meets them, and to the same program doing one thing wrong.

STITCHED_PLAYBACK_STAND_IN is a JSON document:
    rate         [numerator, denominator]: the pairs a second
    phase_ns     the time of the recording's pair 0
    pairs        how many pairs the recording holds
    application  true: it prints what the one application prints (the pipeline's mode, the bounded run's
                 line), and writes the settings again; false: what the AMD launcher prints (the calibration's
                 records, a playback record for each pair)
    pace         seconds between two pairs
    wait         seconds it says nothing for before its first line (a start that takes its time), or nothing
    fault        the one thing it does wrong, or nothing (the names are the branches below)

STITCHED_PLAYBACK_STAND_IN_PID, where it is set, names a file the program writes its process's number to.

The pairs are those of a recording whose pair K has the time phase_ns + K periods: the first one at or after
the start, and for a bounded run the first ceil(length x rate) from there. A line that names no start begins
at the start its `--options` gives the configuration. A `q` is a stop when its line has
ended, an interrupt is one at once, and a stopped run ends after the pair it is in. The game is claimed while
it plays and is left with what a playback writes: its two journals touched and its inventory written again,
and for the application its settings written again with the same bytes.

In the application's role a game whose project file is newer than its maps is not played: it is invalidated
as the application's configurator invalidates one (the saved calibration and its mask marked pending, the rink
mask and the stitched still removed) and the launch ends with the sources' side's refusal and status 13.
"""
from decimal import Decimal
from fractions import Fraction
import json
import math
import os
from pathlib import Path
import signal
import sys
import threading
import time


def main():
    told = json.loads(os.environ["STITCHED_PLAYBACK_STAND_IN"])
    fault = told.get("fault") or ""
    if os.environ.get("STITCHED_PLAYBACK_STAND_IN_PID"):
        Path(os.environ["STITCHED_PLAYBACK_STAND_IN_PID"]).write_text(str(os.getpid()))
    game, start, saved_start, limit, clip_end = None, None, None, None, None
    words = sys.argv[1:]
    while words:
        word = words.pop(0)
        if word == "-g":
            game = words.pop(0)
        elif word.startswith("--start-time="):
            start = Decimal(word.split("=", 1)[1])
        elif word.startswith("--options=playback.start_seconds="):
            saved_start = Decimal(word.split("=", 2)[2])
        elif word.startswith("-t="):
            limit = Fraction(word.split("=", 1)[1])
        elif word.startswith("--clip-end-time="):
            clip_end = Decimal(word.split("=", 1)[1])
        elif word not in ("--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--stitching-calibration-only"):
            print(f"no stitched playback: {word}", file=sys.stderr)
            return 78
    if start is None and saved_start is not None:
        # The line names no start: it is the configuration's, or nought for a reader that does not look there.
        start = Decimal(0) if fault == "saved_start_ignored" else saved_start
    if game is None or start is None or (limit is not None and clip_end is not None):
        print("no stitched playback", file=sys.stderr)
        return 78
    if clip_end is not None:
        limit = Fraction(clip_end) - Fraction(start)

    rate = Fraction(*told["rate"])
    period = Fraction(10**9) / rate
    phase = Fraction(told["phase_ns"])
    first = max(0, math.ceil((Fraction(start) * 10**9 - phase) / period))
    count = max(0, told["pairs"] - first)
    if limit is not None:
        count = min(count, math.ceil(limit * rate))
    if fault == "one_more" and limit is not None:
        count += 1
    if fault == "one_less" and limit is not None:
        count -= 1
    if fault == "first_late":
        first += 1
    if fault == "ends_early" and limit is None:
        count -= 1
    if fault == "stops_itself" and limit is None:
        count = min(count, 10)
    end = phase + told["pairs"] * period
    total = round(limit * 10**9) if limit is not None else round(end - Fraction(start) * 10**9)

    state = Path(os.environ["HM_GAME_DIR"]) / game / "_hockeymon"
    claim = state / "game-operation.yaml"
    claim.write_text("owner: stand-in\n")

    stale = (state / "hm_project.pto").stat().st_mtime_ns > (state / "mapping_0000_x.tif").stat().st_mtime_ns
    if told["application"] and stale and fault != "stale_plays":
        for journal in (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1"):
            (state / journal).write_bytes(b"")
        (state / "manifest.json").write_bytes((state / "manifest.json").read_bytes())
        settings = (state / "config.yaml").read_text()
        if fault != "stale_complete":
            settings = settings.replace("status: complete", "status: pending") + "    stale_from: input\n"
        if fault == "stale_other_key":
            settings += "changed: true\n"
        (state / "config.yaml").write_text(settings)
        if fault != "stale_keeps_mask":
            for dropped in ("rink_mask_0.png", "s.png"):
                (state / dropped).unlink()
        if fault == "stale_stranger":
            (state / "left-behind.txt").write_text("left\n")
        if fault != "stale_claim":
            claim.unlink()
        if fault != "stale_silent":
            print("The AMD application does not yet support calibrating a game's stitching: a calibration is "
                  "required, from the stage input (create_multi_source_bin)", file=sys.stderr)
        print("INTERNAL: Failed to create pipeline", file=sys.stderr)
        return 3 if fault == "stale_status" else 13

    stop = threading.Event()
    # The pairs stop without the run ending: what two faults do at a `q` whose line has not ended.
    no_more_pairs = threading.Event()
    signal.signal(signal.SIGINT, lambda *_: None if fault == "ignores_interrupt" else stop.set())

    def read():
        line = ""
        while True:
            byte = os.read(0, 1)
            if not byte:
                return
            if fault == "ends_at_q" and byte == b"q":
                stop.set()
            if fault == "noise_at_q" and byte == b"q":
                no_more_pairs.set()
            if fault == "pairs_stop_after_q" and byte == b"q":
                threading.Timer(0.6, no_more_pairs.set).start()
            if byte == b"\n":
                if line == "q":
                    stop.set()
                line = ""
            else:
                line += byte.decode(errors="replace")

    threading.Thread(target=read, daemon=True).start()

    def say(text):
        sys.stdout.write("\n" + text + "\n")
        sys.stdout.flush()

    time.sleep(told.get("wait") or 0)
    application = told["application"]
    if application:
        if fault != "no_mode":
            say("HSTREAM_PIPELINE_MODE mode=stitching-calibration-only downstream-video-stages=disabled")
        if limit is not None and fault != "no_bound_line":
            sys.stdout.write(f"Bounded run: the cameras deliver {count} pairs\n")
        if fault == "calibration_record":
            say("HSTREAM_CALIBRATION stage=calibration status=complete message=Stitching calibration complete")
    else:
        say("HSTREAM_CALIBRATION stage=calibration status=complete message=Stitching calibration complete")
        say("HSTREAM_CALIBRATION stage=playback-restart status=started message=Starting playback")
    if fault == "error_from":
        sys.stdout.write("ERROR from element source: the stream stopped.\n")
    if fault == "stream_error":
        sys.stdout.write("source: Internal data stream error.\n")

    said = 0
    for index in range(count):
        if stop.is_set():
            break
        if no_more_pairs.is_set():
            # No pair comes any more, and the run goes on until it is stopped.
            while not stop.is_set():
                if fault == "noise_at_q":
                    say("the stand-in says a line that is no pair")
                time.sleep(told["pace"])
            break
        moment = phase + (first + index) * period
        if fault == "period":
            moment += 2000 * index
        if fault == "shifted":
            # Half a period on: a run that is right by itself and is not the other program's.
            moment += period / 2
        sequence = said + (1 if fault == "gap" and said >= 3 else 0)
        say(f"HSTREAM_AMD_FRAME sequence={sequence} time-ns={round(moment)}")
        said += 1
        if not application:
            say(f"HSTREAM_PROGRESS processed_ns={round(said * period)} total_ns={total} remaining_ns=0 "
                "eta_ns=unknown speed_x=0.000000 fps=0.000000 fps_avg=0.000000 fraction=0.000000 stage=0 "
                "instance=aggregate instances=1 generation=0")
        time.sleep(told["pace"])
    if clip_end is not None and not stop.is_set() and fault != "clip_no_reason":
        say("HSTREAM_CLIP_RESULT reason=end-boundary")
    if fault == "reason_always" and clip_end is None:
        say("HSTREAM_CLIP_RESULT reason=end-boundary")

    if fault == "leaves_a_process":
        # A helper that outlives the launch, in the launch's session, for a few seconds.
        import subprocess
        subprocess.Popen(["sleep", "4"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)

    # What a playback leaves in the game.
    for journal in (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1"):
        (state / journal).write_bytes(b"")
    for written in ["manifest.json"] + (["config.yaml"] if application else []):
        (state / written).write_bytes((state / written).read_bytes())
    if fault.startswith("artifact:"):
        # An artifact written again with the bytes it had.
        (state / fault[9:]).write_bytes((state / fault[9:]).read_bytes())
    if fault.startswith("artifact_bytes:"):
        # An artifact with other bytes, of the size and the time it had.
        path = state / fault[15:]
        status = path.stat()
        path.write_bytes(bytes(255 - byte for byte in path.read_bytes()))
        os.utime(path, ns=(status.st_atime_ns, status.st_mtime_ns))
    if fault == "stranger":
        (state / "left-behind.txt").write_text("left\n")
    if fault == "directory":
        (state / "left-behind").mkdir()
    if fault == "dangling_link":
        os.symlink("nowhere", state / "left-behind-link")
    if fault == "never_ends":
        # The pairs are out and the run does not end, whatever it is sent.
        signal.signal(signal.SIGINT, signal.SIG_IGN)
        while True:
            time.sleep(1)
    if fault != "claim_left":
        claim.unlink()

    complete = f"HSTREAM_AMD_COMPLETE frames={said + (1 if fault == 'complete_wrong' else 0)} " \
               f"track-observations={5 if fault == 'track' else 0}"
    if fault != "no_complete":
        say(complete)
    if fault == "two_complete":
        say(complete)
    return 3 if fault == "status" else 0


if __name__ == "__main__":
    sys.exit(main())
