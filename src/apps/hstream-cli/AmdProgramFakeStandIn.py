#!/usr/bin/env python3
"""A program that behaves as Program into the sink that discards does, without a device.

    AmdProgramFakeStandIn.py -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=FAKE --start-time=S [-t=L]
        --options=pipeline.primary-gie.config-file=FILE
        --options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=DIRECTORY
        --options=pipeline.ds-playtracker.private-properties.telemetry-game-id=NAME
        --options=runtime.amd.model_cache.directory=CACHE

It is what amd_program_fake_case_test plays the lifecycle harness's Program cases against: the cases'
expectations are held to a program that meets them, and to the same program doing one thing wrong.

PROGRAM_FAKE_STAND_IN is a JSON document:
    rate         [numerator, denominator]: the pairs a second
    phase_ns     the time of the recording's pair 0
    pairs        how many pairs the recording holds
    application  true: the one application's role; false: the AMD launcher's
    key          the name the program gives its compiled detector in the model cache (64 hexadecimal digits)
    schema       the telemetry database's schema (src/libs/recording/schema.sql)
    pace         seconds between two pairs
    fault        the one thing it does wrong, or nothing (the names are the branches below)

The detector. The program asks the model cache for its key and says `MIGraphX cache hit: KEY` or `miss: KEY`
on its standard error. On a miss it compiles: a moment in which a stop ends the launch, after which the entry
is there, with bytes that are another compile's each time. What the program then records depends on the
bytes of the compiled detector it loaded, as a real one's numbers depend on its compile: two programs that
loaded one entry record the same detections, tracks and rectangles, and two that compiled their own do not.

The recording is a telemetry database NAME_telemetry-1.db in DIRECTORY, of one run with an identifier of its
own: one sample for each pair, at the pair's time from the first; a `program` and a `fast` rectangle and a
track for each sample but the first; two detections for each sample. A `q` is a stop when its line has ended, an interrupt is one at once, and a
stopped run ends after the pair it is in, with its recording complete. The game is claimed while it plays and
left with what a playback writes.

In the application's role a field mask named on another device than the launch's is refused before the game
is claimed, with status 78 and the game as it was; and a game whose project file is newer than its maps is
invalidated, and its calibration ends where the solve looks for the frames its plan retained, with no detector
prepared.
"""
from decimal import Decimal
from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import signal
import sqlite3
import sys
import threading
import time
import uuid


def main():
    told = json.loads(os.environ["PROGRAM_FAKE_STAND_IN"])
    fault, application = told.get("fault"), told["application"]
    game, start, limit, options = None, None, None, {}
    words = sys.argv[1:]
    while words:
        word = words.pop(0)
        if word == "-g":
            game = words.pop(0)
        elif word.startswith("--start-time="):
            start = Decimal(word.split("=", 1)[1])
        elif word.startswith("-t="):
            limit = Fraction(word.split("=", 1)[1])
        elif word.startswith("--options="):
            key, value = word[len("--options="):].split("=", 1)
            options[key] = value
        elif word not in ("--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"):
            print(f"no Program into the sink that discards: {word}", file=sys.stderr)
            return 78
    if game is None or start is None:
        print("no Program into the sink that discards", file=sys.stderr)
        return 78

    rate = Fraction(*told["rate"])
    period = Fraction(10**9) / rate
    phase = Fraction(told["phase_ns"])
    first = max(0, math.ceil((Fraction(start) * 10**9 - phase) / period))
    count = max(0, told["pairs"] - first)
    if limit is not None:
        count = min(count, math.ceil(limit * rate))
    if fault == "one_more" and limit is not None:
        count += 1

    state = Path(os.environ["HM_GAME_DIR"]) / game / "_hockeymon"
    claim = state / "game-operation.yaml"
    # A stage named on another device than the launch's, in the application's role: what model preparation
    # would refuse is refused before the game is claimed, and nothing of the game is written. A faulty program
    # refuses it where model preparation did, with the game claimed and written as a playback writes it.
    device = options.get("pipeline.ds-fieldmask.gpu-id")
    words = (f"pipeline.ds-fieldmask.gpu-id is {device} and runtime.amd.gpu_id is 0: an AMD launch runs on one "
             "device (hm::application::PrepareModels)")
    if application and device not in (None, "0") and fault not in ("refused_plays", "refused_late"):
        if fault == "refused_asks_cache":
            print("MIGraphX cache miss: " + told["key"], file=sys.stderr)
        if fault == "refused_stranger":
            (state / "left-behind.txt").write_text("left\n")
        if fault == "refused_claim":
            claim.write_text("owner: stand-in\n")
        if fault != "refused_silent":
            print("The AMD application does not yet support what an AMD side refuses once the game is claimed "
                  f"(the launch's own graph): {words} (hm::application::StartUp)", file=sys.stderr)
        return 0 if fault == "refused_status" else 78
    claim.write_text("owner: stand-in\n")

    def written_by_a_playback():
        for journal in (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1"):
            (state / journal).write_bytes(b"")
        for written in ["manifest.json"] + (["config.yaml"] if application else []):
            (state / written).write_bytes((state / written).read_bytes())
        # The application's configurator leaves the play tracker's generated configuration in the game.
        if application or fault == "tracker_file":
            (state / "hstream-runtime").mkdir(exist_ok=True)
            (state / "hstream-runtime" / "play_tracker_config-e32c484523e4ee9.yaml").write_text("camera: {}\n")

    # The faulty program's refusal where model preparation made it: the game claimed and written first.
    if application and device not in (None, "0") and fault == "refused_late":
        written_by_a_playback()
        claim.unlink()
        print(f"INVALID_ARGUMENT: {words}", file=sys.stderr)
        return 13

    stop = threading.Event()
    signal.signal(signal.SIGINT, lambda *_: stop.set())
    signal.signal(signal.SIGTERM, lambda *_: (claim.unlink(missing_ok=True), os._exit(143)))

    # A game the configurator finds stale: invalidated, and its calibration ended where the solve looks for
    # the frames its plan retained.
    stale = (state / "hm_project.pto").stat().st_mtime_ns > (state / "mapping_0000_x.tif").stat().st_mtime_ns
    if application and stale and fault != "stale_plays":
        if fault == "stale_asks_cache":
            print("MIGraphX cache miss: " + told["key"], file=sys.stderr)
        written_by_a_playback()
        settings = (state / "config.yaml").read_text()
        (state / "config.yaml").write_text(
            settings.replace("status: complete", "status: pending") + "    stale_from: input\n")
        for dropped in ("rink_mask_0.png", "s.png"):
            (state / dropped).unlink()
        claim.unlink()
        print("FAILED_PRECONDITION: The selected frame inputs were previously retained but are now missing", file=sys.stderr)
        return 13

    # The detector: the cache's entry of this program's key, or a compile. A launch that names no cache has
    # the account's, which the stand-in does not touch: it compiles.
    cache = options.get("runtime.amd.model_cache.directory")
    entry = Path(cache) / told["key"] if cache else None
    if entry is not None and (entry / "program.mxr").is_file() and fault != "compiles_its_own":
        print("MIGraphX cache hit: " + told["key"], file=sys.stderr, flush=True)
        compiled = (entry / "program.mxr").read_bytes()
    else:
        print("MIGraphX cache miss: " + told["key"], file=sys.stderr, flush=True)
        time.sleep(told.get("compile", 0.6))
        compiled = uuid.uuid4().bytes
        if entry is not None and not entry.exists():
            entry.mkdir(mode=0o700)
            (entry / "program.mxr").write_bytes(compiled)
            (entry / "sha256").write_text(hashlib.sha256(compiled).hexdigest() + "\n")
    # What this compile's numbers are off by.
    off = int.from_bytes(hashlib.sha256(compiled).digest()[:4], "big") / 2**32

    def read():
        line = ""
        while True:
            byte = os.read(0, 1)
            if not byte:
                return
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

    if fault == "calibration_record":
        say("HSTREAM_CALIBRATION stage=calibration status=complete message=Stitching calibration complete")
    if fault == "error_line":
        sys.stdout.write("ERROR from element source: Internal data stream error.\n")
    if fault == "miopen_error":
        sys.stderr.write("MIOpen Error: /sqlite_db.cpp:226: Internal error while accessing SQLite database\n")

    times = []
    for index in range(count):
        if stop.is_set():
            break
        moment = round(phase + (first + index) * period)
        sequence = len(times) + (1 if fault == "gap" and len(times) >= 3 else 0)
        say(f"HSTREAM_AMD_FRAME sequence={sequence} time-ns={moment}")
        times.append(moment)
        time.sleep(told["pace"])

    # The recording, where the launch names a place for it.
    place = options.get("pipeline.ds-playtracker.private-properties.telemetry-db-dir")
    directory = Path(place) if place else None
    name = options.get("pipeline.ds-playtracker.private-properties.telemetry-game-id", game)
    if directory is not None:
        directory.mkdir(parents=True, exist_ok=True)
    samples = len(times) - (1 if fault == "fewer_samples" else 0)
    tracks = 0
    numbers = [] if fault == "no_recording" or directory is None else [1, 2] if fault == "two_recordings" else [1]
    for number in numbers:
        database = sqlite3.connect(directory / f"{name}_telemetry-{number}.db")
        # A stand-in's recording waits for no disk (AmdRestStandIn.py has the reason).
        database.execute("PRAGMA synchronous = OFF")
        database.executescript(Path(told["schema"]).read_text())
        # A run has an identifier of its own, as a real one's is; the fault gives every recording one name.
        run = "run-of-the-stand-in" if fault == "same_run" else str(uuid.uuid4())
        database.execute(
            "INSERT INTO runs VALUES(?,?,?,?,?,?,?,?,?)",
            (run, name, "2026-12-28T00:00:00Z", "stand-in", "{}", "{}", 0 if fault == "incomplete" else 1,
             "failed" if fault == "outcome" else "end-of-stream", samples))
        database.execute("INSERT INTO geometries VALUES(?,1,12348,3258,'stitched','revision',NULL,NULL,NULL,'{}')",
                         (run,))
        tracks = 0
        for sample in range(1, samples + 1):
            pts = times[sample - 1] - times[0] + (7 if fault == "sample_time" and sample == 4 else 0)
            database.execute("INSERT INTO frames VALUES(?,?,0,?,NULL,NULL,?,NULL,0,0,1,?,?)",
                             (run, sample, first + sample, pts, 2, 1))
            for ordinal in range(2):
                left = 10.5 * ordinal + sample + off + (1e-6 if fault == "detection" and sample == 5 else 0)
                database.execute("INSERT INTO detections VALUES(?,?,?,?,?,?,?,?,?)",
                                 (run, sample, ordinal, left, 20.0, 30.0, 60.0, 0.9, 0))
            if sample == 1:
                continue
            for role in ("fast", "program"):
                if role == "program" and fault == "no_program_rectangle":
                    continue
                left = 100.25 + sample / 3 + off + (1e-6 if fault == "rectangle" and role == "program" and
                                                    sample == 6 else 0)
                database.execute("INSERT INTO cameras VALUES(?,?,?,?,?,?,?)",
                                 (run, sample, role, left, 40.5, 1920.0, 1080.0))
            if fault != "no_tracks":
                database.execute("INSERT INTO tracks VALUES(?,?,?,?,?,?,?,?,?,?,'{}')",
                                 (run, sample, 0, "7", 10.5 + off, 20.0, 30.0, 60.0, 0.9, 0))
                tracks += 1
        database.commit()
        database.close()

    if fault == "leaves_a_process":
        import subprocess
        subprocess.Popen(["sleep", "4"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)
    written_by_a_playback()
    if fault == "artifact":
        (state / "hm_project.pto").write_bytes((state / "hm_project.pto").read_bytes())
    if fault == "stranger":
        (state / "left-behind.txt").write_text("left\n")
    if fault != "claim_left":
        claim.unlink()
    said = len(times) + (1 if fault == "complete_wrong" else 0)
    if fault != "no_complete":
        say(f"HSTREAM_AMD_COMPLETE frames={said} track-observations={tracks + (5 if fault == 'track' else 0)}")
    return 3 if fault == "status" else 0


if __name__ == "__main__":
    sys.exit(main())
