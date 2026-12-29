#!/usr/bin/env python3
"""A program that records and replays as Program does, without a device, a finalizer and a plan's tool beside it.

    AmdRestStandIn.py -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=FAKE|ARCHIVE[,ARCHIVE...]
        --start-time=S [-t=L] [-c FILE] [--require-telemetry-replay] [--options=KEY=VALUE]...
    AmdRestStandIn.py --finalize --game-dir GAME --work-root ROOT --run-id ID [--telemetry-only] -- PROGRAM ...
    AmdRestStandIn.py --plan DATABASE GAME RUN

It is what amd_rest_case_test plays the recording cases against (AmdRestCases.py): the cases' expectations are
held to a program that meets them in each of the two roles, and to the same program doing one thing wrong.

REST_STAND_IN is a JSON document:
    rate         [numerator, denominator]: the pairs a second
    phase_ns     the time of the recording's pair 0
    pairs        how many pairs the recording holds
    application  true: the one application's role; false: the AMD launcher's
    schema       the telemetry database's schema (src/libs/recording/schema.sql)
    structural   the one structural file a launch may name
    pace         seconds between two pairs
    fault        the one thing it does wrong, or nothing (the names are the branches below)

The program. It claims the game while it plays and leaves what a playback writes. Given a telemetry directory
it records NAME_telemetry-N.db there, announced once: one sample for each pair at the pair's time from the
first, two detections a sample, and from the second sample on a track, a `fast` and a `program` rectangle, each
a function of what came before it in the same sample, so that a replay that is given a recording's detections
or tracks records the recording's own tracks and rectangles again. The run's configuration is stored with it
as each program stores it. Given `telemetry.reuse.mode` it reads the recording the launch names in the game's
directory and replays it, says which run it replays and asks the model cache for nothing. A camera planned over
the recording is the launcher's admission's to refuse; the application plans it, says so, and records the
plan's frame as `program` and the follower's as `program-native`.

A seek (`@seek PLACE GENERATION` as a line of its input) in a run that replays is carried out by neither
program: the launcher refuses it with its reason for a run that records where the run records too, and with
its reason for a run that replays otherwise; the application answers as for every run a seek is not local to.
The run plays on. A replay that records nothing counts the recording's tracks in its last record all the same.

A termination. The launcher cancels: status 143, nothing under an archive's name, the game unclaimed, the
database marked failed. The application dies by the signal: its claim, what it wrote of its archive and its
database are left as they were.

An archive under a manifest is the 4K copy: the program says the bitrate it opens it at (each program its
own, or the one the launcher's own key names), writes it into the run's working directory and registers it;
what it holds is a text that says how many pictures and what was in them, the camera's frames. A run that
plans its camera marks its manifest.

Unit 31b's launches. A line may name several archives (the Program archive, the 4K copy, the mobile copy, the
stitched archive), each by its file. The Program archive and the 4K copy are opened at the launcher's own key's
number where the line names the key and no bitrate of the archive's own sink; an archive's text says what it was
encoded at and what bit rate its header states. With the rink map on, each archive's text says that the map is
drawn, with its lines, and on which frames it has players: from the second on for a Program archive, never for the
stitched one; a game whose map's file is gone gets no map and one line that says so. A camera framed by the rink map
says that the map is prepared and then ready, and records the framed camera as `program` beside the native one, its
settings and the game's directory; with every adjustment off, and for a game without its map's file, the launch is
refused, and for a map of another calibration it is refused once the game is claimed, when the map's load has bound
the generation's identity to the copy of the game it read, as a playback's first launch on a copy does. A detector
with an interval of one detects on every other sample, and the track is carried over the rest; an interval below
nought or of the tracker's budget is refused. A container that is not MP4, a profile the outputs do not write and
the launcher's key beside an H.264 archive are refused. Each refusal is each program's own: the launcher's once it
has started, with status 1 and its words; the application's at its start-up, one line around the same words and
status 78, with the game untouched.

The finalizer runs a program under a manifest, for the telemetry alone or for archives, keeps what the program
prints in the run's working directory (`pipeline.log`) and publishes what the program registered into the
game with a receipt: each output under the game's name, its kind's, the word a planned run has and the game's
next number, a video with a sidecar. The plan's tool prints, for each frame of a recording, the frame the
stand-in plans.
"""
from decimal import Decimal
from fractions import Fraction
import json
import math
import os
from pathlib import Path
import re
import shutil
import signal
import sqlite3
import subprocess
import sys
import threading
import time
import uuid

LOOK_AHEAD_REFUSED = "AMD Program does not yet support the look-ahead camera; disable rink.camera.look_ahead.enabled"
# The launcher's own key for an archive's bitrate.
LAUNCHERS_BITRATE = "runtime.amd.output.bitrate_kbps"
# Unit 31b. The archives a line may name: the sink, the option that names its file, its section, and what
# each program opens it at where nothing names a bitrate, in kbit/s.
ARCHIVES = {
    "program": ("ENCODE_FILE", "video_out.output_video_path", "sink2", {True: 29506, False: 29372}),
    "program-4k": ("ENCODE_PROGRAM_4K_FILE", "pipeline.sink6.output-file", "sink6", {True: 29506, False: 29372}),
    "program-mobile": ("ENCODE_PROGRAM_MOBILE_FILE", "pipeline.sink7.output-file", "sink7",
                       {True: 24000, False: 24000}),
    "stitched": ("ENCODE_STITCHED_FILE", "pipeline.sink5.output-file", "sink5", {True: 67142, False: 61000}),
}
RINK_CAMERA = "pipeline.ds-playtracker.private-properties.rink-camera-"
NO_ADJUSTMENT = "Select a rink-framing adjustment or turn off rink-aware framing"
CANNOT_START = ("Rink-aware framing cannot start: %s. Open Rink map and goals to review and save the map, or turn off "
                "rink-aware framing.")
NO_MAP = "Save a reviewed rink map before using rink-aware framing or the mini-map"
OLDER_MAP = "The rink map belongs to an older calibration; review and save it again"
LAUNCHER_REFUSES = "a Program launch the AMD launcher refuses: "
ADMISSION_REFUSES = "what the AMD launcher's admission refuses: "
# The highest bitrate an encoder takes, in kbit/s.
ENCODERS_HIGHEST = 2048000
# The tracker's lost-frame budget, which bounds a detector's interval.
LOST_FRAMES = 30
# A published output's name, by its kind in a manifest.
PUBLISHED = {"telemetry": ("_telemetry", ".db"), "program-4k": ("-program_4k_output-with-audio", ".mp4")}


def track_of(detections):
    """The one track a sample has, from its detections."""
    left = sum(box[0] for box in detections) / len(detections)
    return ("7", left + 0.25, 20.0, 30.0, 60.0, 0.9, 0)


def rectangles_of(sample, track):
    """The play target and the follower's frame of a sample, from its track."""
    centre = track[1] + sample / 3
    return {"fast": (centre, 40.5, 300.0, 200.0), "program": (centre - 400.0, 10.25, 1920.0, 1080.0)}


def planned(frame, rectangles):
    """The frame the stand-in plans for a recording's frame, counted from nought, from the frame's recorded
    rectangles; nothing for a frame that has no play target."""
    if "fast" not in rectangles:
        return None
    left, top, width, height = rectangles["program"]
    return (left + 17.5 + frame / 7, top + 3.0, width * 0.9, height * 0.9)


def rows(database, text, *values):
    connection = sqlite3.connect("file:%s?mode=ro" % database, uri=True)
    try:
        return connection.execute(text, values).fetchall()
    finally:
        connection.close()


def recorded(database, run):
    """A recording's samples in their order: each one's detections, its track and its rectangles."""
    samples = {}
    for (sample,) in rows(database, "SELECT sample_id FROM frames WHERE run_id=? ORDER BY sample_id", run):
        samples[sample] = dict(detections=[], track=None, rectangles={})
    for sample, *box in rows(database, "SELECT sample_id,left,top,width,height,score,class_id FROM detections "
                             "WHERE run_id=? ORDER BY sample_id,ordinal", run):
        samples[sample]["detections"].append(tuple(box))
    for sample, *track in rows(database, "SELECT sample_id,tracking_id,left,top,width,height,score,class_id FROM "
                               "tracks WHERE run_id=?", run):
        samples[sample]["track"] = tuple(track)
    for sample, role, *box in rows(database, "SELECT sample_id,role,left,top,width,height FROM cameras WHERE "
                                   "run_id=?", run):
        samples[sample]["rectangles"][role] = tuple(box)
    return [samples[sample] for sample in sorted(samples)]


def plan_tool(words):
    database, _, run = words
    print("frame,left,top,width,height")
    for frame, sample in enumerate(recorded(database, run)):
        box = planned(frame, sample["rectangles"])
        print(str(frame) + "," + (",".join(repr(number) for number in box) if box else ",,,"))
    return 0


def finalize(words):
    """The finalizer: a manifest, the program under it with what it prints kept in the working directory, and
    the publication of what the program registered."""
    told = json.loads(os.environ["REST_STAND_IN"])
    fault = told.get("fault")
    separator = words.index("--")
    command = words[separator + 1:]
    alone = "--telemetry-only" in words[:separator]
    game = Path(words[words.index("--game-dir") + 1])
    run_id = words[words.index("--run-id") + 1]
    work = Path(words[words.index("--work-root") + 1]) / game.name / "runs" / run_id
    work.mkdir(parents=True)
    manifest = work / "run.yaml"
    manifest.write_text(json.dumps(dict(state="running", telemetry_required=alone, telemetry_only=alone,
                                        game_dir=str(game), outputs=[])) + "\n")
    # The run is admitted in the game before its program starts, under the publication's lock.
    receipt_path = game / "_hockeymon" / ("hstream-job-" + run_id + ".yaml")
    (game / "_hockeymon" / ".hm-output-publication.lock").write_bytes(b"")
    receipt_path.write_text(json.dumps(dict(state="admitted")) + "\n")
    print("Encoding job; log: " + str(work / "pipeline.log"), flush=True)
    with open(work / "pipeline.log", "w") as log:
        done = subprocess.run(command, env=dict(os.environ, HSTREAM_JOB_MANIFEST=str(manifest)),
                              stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
    if done.returncode != 0:
        return done.returncode
    run = json.loads(manifest.read_text())
    planned = bool(run.get("planned_camera"))
    numbers = [int(match.group(1)) for path in game.iterdir()
               for match in [re.search(r"-(\d+)\.(?:mp4|db|jsonl)$", path.name)] if match]
    number = max(numbers, default=0) + 1 + (1 if fault == "number_off" else 0)
    label = "--lookahead" if planned != (fault in ("label_missing", "label_planned")) else ""
    artifacts = []
    for output in run["outputs"]:
        stem, ending = PUBLISHED[output["kind"]]
        destination = game / ("%s%s%s-%d%s" % (game.name, stem, label, number, ending))
        shutil.copy2(output["path"], destination)
        artifacts.append(dict(kind=output["kind"], destination=str(destination)))
        if ending == ".mp4" and fault != "no_sidecar":
            sidecar = Path(str(destination) + ".hstream-archive.json")
            sidecar.write_text(json.dumps(dict(
                schema=1, game_id=game.name, kind="program" if fault == "sidecar_kind" else "program_4k",
                start_time_ms=0)) + "\n")
            artifacts.append(dict(kind="sidecar", video_kind=output["kind"], destination=str(sidecar)))
    if fault == "publishes_a_video":
        video = game / (game.name + "-program_output-with-audio-1.mp4")
        video.write_text("{}\n")
        artifacts.append(dict(kind="program", destination=str(video)))
    if fault == "publishes_nothing":
        for artifact in artifacts:
            Path(artifact["destination"]).unlink()
        artifacts = []
    recorded_too = any(artifact["kind"] == "telemetry" for artifact in artifacts)
    receipt = dict(state="failed" if fault == "receipt_state" else "complete",
                   telemetry_required=(alone or recorded_too) and fault != "receipt_not_required",
                   telemetry_only=alone and fault != "receipt_not_alone", artifacts=artifacts)
    if planned and fault != "no_mark":
        receipt["planned_camera"] = True
    receipt_path.write_text(json.dumps(receipt) + "\n")
    if fault != "work_left":
        shutil.rmtree(work)
    return 0


def program(words):
    told = json.loads(os.environ["REST_STAND_IN"])
    fault, application = told.get("fault"), told["application"]
    game, start, limit, sinks, options, files, required = None, None, None, None, {}, [], False
    while words:
        word = words.pop(0)
        if word == "-g":
            game = words.pop(0)
        elif word == "-c":
            files.append(words.pop(0))
        elif word.startswith("--start-time="):
            start = Decimal(word.split("=", 1)[1])
        elif word.startswith("-t="):
            # A length of time is a decimal number of seconds, as the programs read one: a ratio is none.
            text = word.split("=", 1)[1]
            if not re.fullmatch(r"\d+(\.\d+)?", text):
                print("hstream-cli: INVALID_ARGUMENT: Invalid seconds in time string: " + text, flush=True)
                return 1
            limit = Fraction(text)
        elif word.startswith("--enable-sinks="):
            sinks = word.split("=", 1)[1]
        elif word == "--require-telemetry-replay":
            required = True
        elif word.startswith("--options="):
            key, value = word[len("--options="):].split("=", 1)
            options[key] = value
        elif word != "--enable-sources=URI-MULTIPLE":
            print("no Program the stand-in plays: " + word, file=sys.stderr)
            return 78
    by_sink = {sink: kind for kind, (sink, _, _, _) in ARCHIVES.items()}
    kinds = [] if sinks == "FAKE" else [by_sink.get(sink) for sink in (sinks or "").split(",")]
    if game is None or start is None or sinks is None or None in kinds:
        print("no Program the stand-in plays", file=sys.stderr)
        return 78
    manifest = os.environ.get("HSTREAM_JOB_MANIFEST")
    # An archive's file is the one the line names; the 4K copy of a managed run that names none is the run's.
    for kind in kinds:
        if ARCHIVES[kind][1] not in options and not (kind == "program-4k" and manifest):
            print("no Program the stand-in plays: an archive without its file: " + kind, file=sys.stderr)
            return 78
    # The application refuses a line under a runner's name and a structural file that is not the one.
    if application and os.environ.get("HSTREAM_AMD_PROGRAM_RUNNER"):
        print("The AMD application does not yet support starting a launch", file=sys.stderr)
        return 78
    if files and (len(files) > 1 or os.path.realpath(files[0]) != os.path.realpath(told["structural"])):
        print("a structural file of the launch's own", file=sys.stderr)
        return 78 if application else 1
    mode = options.get("telemetry.reuse.mode", "off")
    plans = options.get("rink.camera.look_ahead.enabled") == "true"
    if required and mode == "off":
        print("Historical telemetry was required but no reuse mode was selected", file=sys.stderr)
        return 78 if application else 1
    # A planned camera: the launcher's admission refuses the key before anything is claimed.
    if plans and (not application or fault == "application_refuses_plan") and fault != "launcher_plans":
        print("hstream-cli: UNIMPLEMENTED: " + LOOK_AHEAD_REFUSED, file=sys.stderr)
        if fault == "refusal_claims":
            (Path(os.environ["HM_GAME_DIR"]) / game / "_hockeymon" / "game-operation.yaml").write_text("owner: x\n")
        return 0 if fault == "refusal_status" else 1

    root = Path(os.environ["HM_GAME_DIR"]) / game
    state = root / "_hockeymon"
    claim = state / "game-operation.yaml"

    def bound_to_this_copy():
        """The generation's identity says where the calibration's artifacts are. The first launch on a copy of
        a game that loads them writes it again for that copy, whichever program makes it; a later launch finds
        it bound and leaves it as it is."""
        identity = state / "stitching_generation_id"
        bound = "bound to %s\n" % state
        text = identity.read_text()
        if not text.endswith(bound):
            identity.write_text(text.splitlines(keepends=True)[0] + bound)

    def written_by_a_playback():
        bound_to_this_copy()
        for journal in (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1"):
            (state / journal).write_bytes(b"")
        for written in ["manifest.json"] + (["config.yaml"] if application else []):
            (state / written).write_bytes((state / written).read_bytes())
        if application:
            (state / "hstream-runtime").mkdir(exist_ok=True)
            (state / "hstream-runtime" / "play_tracker_config-e32c484523e4ee9.yaml").write_text("camera: {}\n")

    place = options.get("pipeline.ds-playtracker.private-properties.telemetry-db-dir")

    def refuse(words, lead=LAUNCHER_REFUSES, claimed=False, status=9):
        """A launch that is refused for what it asks, by each program in its own way. `claimed`: both refuse it
        once the game is claimed, the application with `status`."""
        if fault == "refusal_makes" and place:
            Path(place).mkdir(parents=True, exist_ok=True)
        if application and not claimed:
            if fault == "refusal_says_more":
                print("AMD runtime: a note of the selection", file=sys.stderr)
            print("The AMD application does not yet support %s%s (hm::application::StartUp)" % (lead, words),
                  file=sys.stderr)
            if fault == "refusal_touches":
                (state / "manifest.json").write_bytes((state / "manifest.json").read_bytes())
            return 0 if fault == "refusal_status" else 78
        # The launcher has claimed the game by then, and both have where the game's map is asked for: the
        # map's load reads the calibration's artifacts, and binds their identity to a copy it finds unbound.
        claim.write_text("owner: stand-in\n")
        print("hstream-cli: FAILED_PRECONDITION: " + words, file=sys.stderr)
        if claimed and not (application and fault == "stale_leaves_less"):
            bound_to_this_copy()
        for journal in (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1"):
            (state / journal).write_bytes(b"")
        (state / "manifest.json").write_bytes((state / "manifest.json").read_bytes())
        if application and fault == "stale_leaves_more":
            (state / "config.yaml").write_bytes((state / "config.yaml").read_bytes())
        if fault != "refusal_claims":
            claim.unlink()
        if fault == "refusal_status":
            return 0
        return status if application else 1

    # A container that is not MP4 and a profile the outputs do not write, named for the sink of one of the
    # line's archives; and the launcher's own bitrate key beside an archive the launcher does not write.
    for kind in kinds:
        section = ARCHIVES[kind][2]
        outputs = "AMD archives currently require Main10 HEVC in MP4"
        if options.get("pipeline.%s.container" % section, "1") != "1" and fault != "container_written":
            if application:
                return refuse("an archive in a container other than MP4 (pipeline.%s.container)" % section, "")
            return refuse(outputs)
        if kind != "program-mobile" and options.get("pipeline.%s.profile" % section, "1") != "1":
            if application:
                return refuse("an archive's profile that the AMD outputs do not write (pipeline.%s.profile)" % section,
                              "")
            return refuse(outputs)
        if (kind in ("program", "program-4k") and options.get("pipeline.%s.codec" % section) == "1" and
                (LAUNCHERS_BITRATE in options or not application)):
            return refuse("AMD archives require a nonnegative sink ID and hardware HEVC")
    # A detector's interval: the launcher's admission's bound.
    interval = int(options.get("pipeline.primary-gie.interval", "0"))
    if fault != "interval_unbounded":
        if interval < 0:
            return refuse("pipeline.primary-gie.interval must not be negative", ADMISSION_REFUSES)
        if interval >= LOST_FRAMES:
            return refuse("pipeline.primary-gie.interval=%d waits %d frames for the next detection, which "
                          "runtime.amd.tracker.keep_lost_frames=%d does not let a track that missed one live" % (
                              interval, interval + 1, LOST_FRAMES), ADMISSION_REFUSES)
    # A program without the bound plays the launch: one below nought as with no interval.
    interval = max(interval, 0)
    # A camera framed by the rink map: with no adjustment, without the map's file, and, once the game is
    # claimed, with a map of another calibration.
    framed = options.get(RINK_CAMERA + "enable", "0") in ("1", "true")
    adjustments = [setting for setting in ("anticipate", "frame-goals", "adaptive-zoom")
                   if options.get(RINK_CAMERA + setting, "1" if setting == "anticipate" else "0") in ("1", "true")]
    saved_map = state / "rink-map.yaml"
    if framed and fault != "framing_unchecked":
        if not adjustments:
            return refuse(NO_ADJUSTMENT)
        if not saved_map.exists():
            return refuse(CANNOT_START % NO_MAP)
        if re.search(r"^calibration_revision: 0+$", saved_map.read_text(), re.M):
            return refuse(CANNOT_START % OLDER_MAP, claimed=True)

    rate = Fraction(*told["rate"])
    period = Fraction(10**9) / rate
    phase = Fraction(told["phase_ns"])
    first = max(0, math.ceil((Fraction(start) * 10**9 - phase) / period))
    count = max(0, told["pairs"] - first)
    if limit is not None:
        count = min(count, math.ceil(limit * rate))
    if fault == "one_more" and limit is not None:
        count += 1

    claim.write_text("owner: stand-in\n")

    saying = threading.Lock()

    def say(text):
        with saying:
            sys.stdout.write("\n" + text + "\n")
            sys.stdout.flush()

    # The recording a replay reads: in the game's directory, by its file's name and its run.
    source = None
    if mode != "off":
        replayed_run = options["telemetry.reuse.run_id"]
        source = recorded(root / options["telemetry.reuse.database"], replayed_run)
        if count > len(source):
            print("Telemetry replay: recording does not cover the requested end", file=sys.stderr)
            claim.unlink()
            return 1
        if fault != "replay_no_record":
            say("HSTREAM_TELEMETRY_REPLAY mode=%s run=%s" % (
                "detections" if fault == "replay_other_mode" else mode,
                str(uuid.uuid4()) if fault == "replay_wrong_run" else replayed_run))
        if fault == "replay_asks_cache":
            print("MIGraphX cache hit: " + "0" * 64, file=sys.stderr, flush=True)
    else:
        # A launch that detects asks the model cache for its detector.
        print("MIGraphX cache hit: " + "0" * 64, file=sys.stderr, flush=True)
    if plans and fault != "plan_no_record":
        say("HSTREAM_LOOK_AHEAD_CAMERA status=planned run=%s ms=3" % (
            str(uuid.uuid4()) if fault == "plan_wrong_run" else options["telemetry.reuse.run_id"]))
        if fault == "plan_twice":
            say("HSTREAM_LOOK_AHEAD_CAMERA status=planned run=%s ms=3" % options["telemetry.reuse.run_id"])
    if plans and manifest and fault != "plan_unmarked":
        # The play tracker marks a managed run whose camera is planned.
        marked = json.loads(Path(manifest).read_text())
        marked["planned_camera"] = True
        Path(manifest).write_text(json.dumps(marked) + "\n")

    # The archives, as the stand-in writes one: a text that says how many pictures it holds. Each is written
    # whole at each picture, so that a run that dies leaves what was written of it. `archive` is the first: the
    # one a line with one archive writes.
    archives, bitrates = {}, {}
    for kind in kinds:
        _, names, section, opened_at = ARCHIVES[kind]
        archives[kind] = (Path(options[names]) if names in options
                          else Path(manifest).parent / (game + "-program_4k_output.mp4"))
        bitrate = opened_at[application]
        own = options.get("pipeline.%s.bitrate" % section)
        if own and not (kind == "program-4k" and fault == "copys_own_ignored"):
            bitrate = (int(own) + 999) // 1000
        elif kind in ("program", "program-4k") and LAUNCHERS_BITRATE in options and fault not in (
                "ignores_bitrate", "key_ignored"):
            bitrate = int(options[LAUNCHERS_BITRATE])
        bitrates[kind] = bitrate
        # The stitched archive is opened, and said, at the first panorama.
        if kind != "stitched" and (kind != "program" or len(kinds) > 1 or LAUNCHERS_BITRATE in options):
            say("HSTREAM_AMD_ARCHIVE sink=%s width=3840 height=2160 bitrate-kbps=%d" % (
                "3" if kinds == ["program-4k"] else section[4:], bitrate))
    archive = archives[kinds[0]] if kinds else None
    bitrate = bitrates["program-4k"] if kinds == ["program-4k"] else None
    # A key's number that no encoder takes ends the launch, each program its own way: the launcher where it
    # opens the archive, with status 1; the application where its sinks are made, with status 13. Neither
    # plays a pair or leaves a file under the archive's name.
    past = [kind for kind in kinds if kind in ("program", "program-4k") and LAUNCHERS_BITRATE in options and
            not options.get("pipeline.%s.bitrate" % ARCHIVES[kind][2]) and bitrates[kind] > ENCODERS_HIGHEST]
    if past and fault != "encoder_holds":
        words = "Archive bitrate or key interval exceeds the selected encoder's limits"
        if fault == "encoder_other_words":
            words = "The encoder takes no such bitrate"
        if application:
            print("The sinks' bin could not be made: %s (create_sink_bin)" % words, file=sys.stderr, flush=True)
        else:
            print("hstream-cli: INVALID_ARGUMENT: " + words, file=sys.stderr, flush=True)
        if fault == "encoder_leaves_archive":
            archives[past[0]].write_text(json.dumps(dict(frames=0, partial=True)) + "\n")
        written_by_a_playback()
        if fault != "encoder_claims":
            claim.unlink()
        if fault == "encoder_status":
            return 0
        return 13 if application else 1

    def write_archive(told, path=None):
        path = path or archive
        beside = path.with_name(path.name + ".next")
        beside.write_text(json.dumps(told) + "\n")
        os.replace(beside, path)

    for path in archives.values():
        write_archive(dict(frames=0, partial=True), path)

    # The rink map on the archives: drawn where the launch asks for it and the game has its map's file; a game
    # without one gets one line and no map.
    mapped = options.get("output.rink-map.enable") == "true" and bool(kinds)
    if mapped and not saved_map.exists():
        if fault != "unavailable_silent":
            words = "another reason" if fault == "unavailable_other_words" else "FAILED_PRECONDITION: " + NO_MAP
            for _ in range(2 if fault == "unavailable_twice" else 1):
                print("HSTREAM_OUTPUT_RINK_MAP status=unavailable message=" + words, file=sys.stderr, flush=True)
        mapped = fault == "unavailable_draws"
    elif mapped and fault == "says_unavailable":
        print("HSTREAM_OUTPUT_RINK_MAP status=unavailable message=FAILED_PRECONDITION: " + NO_MAP, file=sys.stderr,
              flush=True)
    if fault == "map_not_drawn":
        mapped = False
    if framed and fault != "framing_no_prepared":
        say("HSTREAM_RINK_CAMERA status=prepared")

    # The recording, where the launch names a place for it: announced when it is begun.
    label = options.get("pipeline.ds-playtracker.private-properties.telemetry-game-id", game)
    database, run = None, "run-of-the-source" if fault == "same_run" and mode != "off" else str(uuid.uuid4())
    if fault == "same_run" and mode != "off":
        run = options["telemetry.reuse.run_id"]
    if place and fault != "no_recording":
        directory = Path(place)
        directory.mkdir(parents=True, exist_ok=True)
        number = 1
        while (directory / ("%s_telemetry-%d.db" % (label, number))).exists():
            number += 1
        database = directory / ("%s_telemetry-%d.db" % (label, number))
        connection = sqlite3.connect(database)
        connection.executescript(Path(told["schema"]).read_text())
        connection.execute("INSERT INTO runs(run_id,game_id,started_utc,producer,source_config,effective_config) "
                           "VALUES(?,?,?,?,?,?)", (run, label, "2026-12-28T00:00:00Z", "hstream", "{}", "{}"))
        connection.execute("INSERT INTO geometries VALUES(?,1,12348,3258,'original_stitched_pixels','revision',"
                           "NULL,NULL,NULL,'{}')", (run,))
        connection.commit()
        say("HSTREAM_TELEMETRY manifest=" + str(database))
        if fault == "announces_twice":
            say("HSTREAM_TELEMETRY manifest=" + str(database))

    def input_lines():
        # The input by its descriptor: a thread that waits in the interpreter's own reader holds that reader's
        # lock, which the interpreter wants when the program ends.
        kept = b""
        while True:
            try:
                read = os.read(0, 4096)
            except OSError:
                return
            if not read:
                return
            kept += read
            while b"\n" in kept:
                line, kept = kept.split(b"\n", 1)
                yield line.decode("utf-8", "replace")

    def answer_seeks():
        # A seek in a run that replays: each program's own refusal, and nothing is carried out.
        for line in input_lines():
            words = line.split()
            if len(words) != 3 or words[0] != "@seek" or mode == "off" or fault == "seek_unanswered":
                continue
            launchers = (not application) != (fault == "seek_of_the_other_role")
            if fault == "seek_answered_ok":
                say("HSTREAM_SEEK status=ok generation=%s position_ns=%s" % (words[2], words[1]))
            elif launchers:
                say("HSTREAM_SEEK status=failed generation=%s reason=%s" % (
                    words[2], "recording-telemetry" if place else "historical-telemetry"))
            else:
                say("HSTREAM_SEEK status=rejected generation=%s reason=nonlocal-output-active" % words[2])
            if fault == "seek_says_more":
                say("HSTREAM_SEEK_TRACKER source=last-position")

    threading.Thread(target=answer_seeks, daemon=True).start()

    terminated = threading.Event()
    if not application or fault == "application_cancels":
        signal.signal(signal.SIGTERM, lambda *_: terminated.set())
    elif fault == "abort_unclaims":
        signal.signal(signal.SIGTERM, lambda *_: (claim.unlink(missing_ok=True), os.kill(os.getpid(), signal.SIGKILL)))

    times = []
    for index in range(count):
        if terminated.is_set():
            break
        moment = round(phase + (first + index) * period)
        sequence = len(times) + (1 if fault == "gap" and len(times) >= 3 else 0)
        say("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (sequence, moment))
        times.append(moment)
        for path in archives.values():
            write_archive(dict(frames=len(times), partial=True), path)
        if len(times) == 1:
            if framed and fault != "framing_no_ready":
                say("HSTREAM_RINK_CAMERA status=ready")
            if "stitched" in kinds:
                say("HSTREAM_AMD_ARCHIVE sink=5 width=7680 height=2000 bitrate-kbps=%d" % bitrates["stitched"])
        time.sleep(told["pace"])

    if terminated.is_set():
        # The launcher's cancellation.
        if database is not None and fault != "abort_outcome":
            connection.execute("UPDATE runs SET outcome='failed' WHERE run_id=?", (run,))
            connection.commit()
        if fault != "abort_leaves_archive":
            for path in archives.values():
                path.unlink()
        written_by_a_playback()
        if fault != "abort_claim":
            claim.unlink()
        if fault == "abort_completes":
            say("HSTREAM_AMD_COMPLETE frames=%d track-observations=0" % len(times))
        return 0 if fault == "abort_status" else 143

    samples = len(times) - (1 if fault == "fewer_samples" else 0)
    tracks = 0
    pictures = []
    carried = None
    if database is not None:
        for sample in range(1, samples + 1):
            if source is not None:
                kept = source[sample - 1]
                detections = kept["detections"]
                track = kept["track"] if mode == "tracks" else (track_of(detections) if sample > 1 else None)
            elif interval and (sample - 1) % (interval + 1) and fault != "interval_ignored":
                # A pair the detector passes by: no detection, and the track the tracker carries over it.
                detections = []
                track = None if fault == "interval_loses_tracks" else carried
            else:
                detections = [(10.5 * ordinal + first + sample, 20.0, 30.0, 60.0, 0.9, 0) for ordinal in range(2)]
                track = track_of(detections) if sample > 1 else None
            carried = track if track is not None else (track_of(detections) if detections else carried)
            if fault == "replay_other_detection" and source is not None and sample == 3:
                detections = [(detections[0][0] + 1e-6, *detections[0][1:]), *detections[1:]]
            if fault == "replay_other_track" and source is not None and sample == 4:
                track = (track[0], track[1] + 1e-6, *track[2:])
            pts = times[sample - 1] - times[0] + (7 if fault == "sample_time" and sample == 4 else 0)
            connection.execute("INSERT INTO frames VALUES(?,?,0,?,NULL,NULL,?,NULL,0,0,1,?,?)",
                               (run, sample, sample - 1, pts, len(detections), 1 if track else 0))
            for ordinal, box in enumerate(detections):
                connection.execute("INSERT INTO detections VALUES(?,?,?,?,?,?,?,?,?)", (run, sample, ordinal, *box))
            if track is None:
                continue
            if fault != "no_tracks":
                connection.execute("INSERT INTO tracks VALUES(?,?,?,?,?,?,?,?,?,?,'{}')", (run, sample, 0, *track))
                tracks += 1
            rectangles = rectangles_of(first + sample, track)
            if fault == "replay_other_rectangle" and source is not None and sample == 5:
                rectangles["program"] = (rectangles["program"][0] + 1e-6, *rectangles["program"][1:])
            if plans:
                # The plan is over the recording's frames: the replay's sample is the recording's frame.
                native = rectangles["program"]
                frame = planned(sample - 1, source[sample - 1]["rectangles"])
                if fault == "plan_off" and sample == 6:
                    frame = (frame[0] + 0.02, *frame[1:])
                if fault != "plan_no_native":
                    rectangles["program-native"] = native
                rectangles["program"] = native if fault == "plan_is_follower" else frame
            if framed:
                # The camera the run framed with is recorded as `program`, the native policy's beside it.
                native = rectangles["program"]
                if fault != "framing_no_native":
                    rectangles["program-native"] = native
                rectangles["program"] = (native[0] + 11.0 + (1e-6 if fault == "framed_differs" else 0), native[1] + 2.0,
                                         native[2] * 0.95, native[3] * 0.95)
            if fault == "no_program":
                del rectangles["program"]
            # A picture is what the camera's frame shows of the pair.
            pictures.append([sample, *rectangles.get("program", ())])
            for role, box in rectangles.items():
                connection.execute("INSERT INTO cameras VALUES(?,?,?,?,?,?,?)", (run, sample, role, *box))
        # The run's configuration, as each program stores it.
        launch = {"start-time-ns": int(Fraction(start) * 10**9) + (5 if fault == "envelope_start" else 0),
                  "stage-index": 0, "ui-preview": False}
        configuration = {"schema": "hstream-run-configuration-v1", "launch": launch,
                         "source-files": {"left": [], "right": []},
                         "resolved": {"hstream_ui": {"job": {"capture_telemetry": True}},
                                      "pipeline": {"ds-playtracker": {"private-properties": {
                                          "telemetry-db-dir": "/elsewhere" if fault == "settings_directory" else place,
                                          "telemetry-game-id": label}}}}}
        if framed:
            # The settings the play tracker framed with, once, and the directory it read the map from.
            chosen = "anticipate=1;frame-goals=1;adaptive-zoom=%d" % (0 if fault == "framing_settings" else 1)
            connection.execute(
                "INSERT INTO config_events VALUES(?,2,0,'rink-camera','settings',?,'','')", (run, chosen))
            configuration["resolved"]["pipeline"]["ds-playtracker"]["private-properties"][
                "rink-camera-game-directory"] = "/elsewhere" if fault == "framing_directory" else str(root)
        launchers = (not application) != (fault == "envelope_of_the_other")
        if launchers:
            launch["first-sample-time-ns"] = times[0] if times else 0
            launch["configuration-files"] = {"application": told["structural"], "play-tracker": "/p.yaml",
                                             "detector": "/d.yaml"}
            configuration["input-layers"] = {"defaults": {}, "user": {}, "game": {}, "launch": {}}
        else:
            launch["gpu-override"] = -1
            configuration["input-layers"] = {"baseline": {}, "baseline-path": "/b.yaml", "user": {}, "game": {}}
            configuration["input-documents"] = [{"path": told["structural"], "role": "structural"}]
        if fault == "no_source_files":
            del configuration["source-files"]
        connection.execute("INSERT INTO config_events VALUES(?,1,0,'run-configuration','','','run.yaml',?)",
                           (run, json.dumps(configuration)))
        connection.execute("UPDATE runs SET completed=?, outcome=?, sample_count=? WHERE run_id=?",
                           (0 if fault == "incomplete" else 1, "failed" if fault == "outcome" else "end-of-stream",
                            samples, run))
        connection.commit()
        connection.close()
        # A managed run registers what it recorded with its supervisor.
        if manifest and fault != "registers_nothing":
            held = json.loads(Path(manifest).read_text())
            held["outputs"].append(dict(path=str(database), kind="telemetry"))
            Path(manifest).write_text(json.dumps(held) + "\n")

    if database is None and source is not None:
        # A replay that records nothing observes the recording's tracks for the part it played all the same.
        tracks = sum(1 for index, kept in enumerate(source[:samples])
                     if (kept["track"] is not None if mode == "tracks" else index > 0))
        tracks += 1 if fault == "seek_other_counts" else 0

    if fault == "other_picture" and pictures:
        pictures[-1] = pictures[-1] + [1]
    for kind, path in archives.items():
        whole = dict(frames=len(times) - (1 if fault == "archive_short" else 0))
        if kinds == ["program-4k"]:
            whole.update(bitrate=bitrate, pictures=pictures)
        if kinds != ["program"] or mapped or LAUNCHERS_BITRATE in options or framed or interval:
            # What unit 31b's cases read of an archive: its kind, the bitrate its header states, what its
            # pictures showed, and its rink map: whether it is drawn, with its lines, on which frames it has
            # players, and whether the picture changed outside it.
            players = [mapped and index >= 1 and kind != "stitched" and fault != "no_players"
                       for index in range(len(times))]
            if fault == "stitched_players" and kind == "stitched":
                players = [mapped and index >= 1 for index in range(len(times))]
            whole.update(kind=kind, bitrate=20000 if fault == "header_flat" else bitrates[kind],
                         encoded_at=20000 if fault == "encoded_flat" else bitrates[kind],
                         pictures=pictures + ([[0]] if fault == "other_picture" and not pictures else []),
                         map=dict(drawn=mapped, lines=mapped and fault != "no_map_lines", players=players,
                                  spills=mapped and fault == "map_everywhere"))
        write_archive(whole, path)
    if kinds == ["program-4k"] and manifest and fault != "registers_no_archive":
        held = json.loads(Path(manifest).read_text())
        held["outputs"].append(dict(path=str(archive), kind="program-4k"))
        Path(manifest).write_text(json.dumps(held) + "\n")
    if fault == "leaves_a_process":
        subprocess.Popen(["sleep", "4"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)
    written_by_a_playback()
    if fault == "artifact":
        (state / "hm_project.pto").write_bytes((state / "hm_project.pto").read_bytes())
    if fault == "stranger":
        (state / "left-behind.txt").write_text("left\n")
    if fault != "claim_left":
        claim.unlink()
    if fault != "no_complete":
        say("HSTREAM_AMD_COMPLETE frames=%d track-observations=%d" % (len(times), tracks + (5 if fault == "track" else 0)))
    return 3 if fault == "status" else 0


def main():
    words = sys.argv[1:]
    if words and words[0] == "--finalize":
        return finalize(words[1:])
    if words and words[0] == "--plan":
        return plan_tool(words[1:])
    return program(words)


if __name__ == "__main__":
    sys.exit(main())
