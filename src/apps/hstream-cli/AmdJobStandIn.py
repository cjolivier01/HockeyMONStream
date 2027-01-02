#!/usr/bin/env python3
"""A program that plays an exported job as each of the two AMD programs does, and a finalizer for it: no device.

    AmdJobStandIn.py -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=ARCHIVE[,ARCHIVE...] [--encode-job]
        [--start-time=S] [-t=L] [--output-label=TEXT] [--stitching-calibration-only] [--options=KEY=VALUE]...
    AmdJobStandIn.py --finalize --game-dir GAME (--new-run | --run-id ID) [--options KEY=VALUE]... -- PROGRAM ...

It is what amd_job_case_test plays the exported job's cases against (AmdJobCases.py), with the real exporter:
the cases' expectations are held to a program that meets them in each of the two roles, and to the same
program, or its finalizer, doing one thing wrong.

JOB_STAND_IN is a JSON document:
    rate         [numerator, denominator]: the pairs a second
    phase_ns     the time of the recording's pair 0
    pairs        how many pairs the recording holds
    application  true: the one application's role; false: the AMD launcher's
    pace         seconds between two pairs
    fault        the one thing it does wrong, or nothing (the names are the branches below); for the finalizer
                 also `log_ends_late`, which is nothing wrong: see the finalizer, below

The program. The launcher has no word for the job's flag: it says so and ends with status 1 before it opens a
game; and its parser takes no archive on the panorama's line, which it says the same way. The one application
refuses, at its start-up, a job with no manifest, a job under a browser's watch and a job that would be asked
a calibration's prompt in its managed run: one line, status 78, and nothing of the game touched. Every other
line it plays, with the flag as without; the panorama's line it plays as the stitched-only job alone: the
job's flag, the stitched archive and no other sink, with no detector and no recording.

A game that is short of its rink mask alone (the saved calibration pending from the mask's stage, the mask's
file gone) has its mask made first, on Program's line, by both programs: the mask's stage is said, started and
complete, the mask's file and the frame it was made from are written, and the calibration is complete under
the owner it had; nothing of it is in an archive.

A launch at a rotation (`--stitch-rotate-degrees`, or the rotation the game's settings name where the line
names none) that is not the one the game's saved output is of turns that output, by both programs: the saved
rink mask, the stitched still and the scoreboard's corners go, the saved output's name goes out of the
settings, and the settings hold the record of the rotation the saved output was dropped for. So does a rotated
launch of a game whose settings name no stitched output and hold no such record, or another rotation's.
Program's line then makes the turned output's mask first, as above, and its settings name the turned output;
the panorama's line makes none: its settings name no output, and the game is left without the three.
An archive says the rotation its pictures are of. A line that hides the board
(`pipeline.hmplaycropper.show-scoreboard=0`) draws and reads none and asks for no corners.

A run claims the game while it plays and leaves what a playback writes. It begins at the line's start, or at the
game's saved one (`playback.start_seconds`), with the first pair at or after it, and plays the line's limit or
to the recording's end. It asks the model cache its user configuration names for one detector: a miss by the run
that compiles it, a hit after. Each archive of the line is a text in the run's working directory that says what
it holds: its kind, how many pictures, the first and the last pair's time, the panel of the game's rink map, and
the bitrate it was opened at: the launcher's own key's where the user configuration names it, for the Program
archive and the 4K copy; the sink's own for the stitched archive where the line names one; else each program's
own. The map's panel is on an archive where the line turns the map on (`output.rink-map.enable`), at the place
the line names, and its last line says what the archive's frames carry: the players an archive of Program's
picture places; that the stitched archive of Program's line, which is taken before tracking, waits for tracks;
and that the stitched-only job's, whose frames the application gives a snapshot of no player, has no tracks. An
archive of Program's picture has the game's scoreboard drawn on it where the game saves corners that are not all
nought. A game whose corners nobody has chosen (the key null) is answered at the run's first picture, on
Program's line, by the run's environment, as the shared cropper answers it for both programs: a detached run
(HSTREAM_PROGRAM_BATCH=1) asks nobody and saves nothing; with prompts disabled (HM_NO_SCOREBOARD=1) the four
zeros are saved into the game; with neither the selector's page opens, announced on the run's standard error
with its address, and the run waits for its operator: the corners the page's Save posts are saved into the
game, and the board is drawn at them from the first pair on. Where the line also names a reading layout the
board is read, three readings a second, each printed
where the line asks for it; the application keeps their timeline, a first line that names the game and then the
readings, and registers it as the run's `scoreboard`, and the launcher keeps none and says so. The run records
where the line does not switch the recording off: a text that says the game, that it is complete, how it ended
and its samples. Under a manifest the application registers an archive when it opens it and the launcher when it
has written it; both register the recording, the line's label and, at the end, that the run is encoded.

An interrupt ends the run behind the pair it has, as a run that reached its limit ends. A termination: the
launcher cancels, with status 143, nothing under an archive's name and the game unclaimed; the application
dies by the signal, and its claim and what it wrote of its archives stay.

The finalizer admits a run in the game (a receipt that binds it, under the publication's lock), runs the program
under the run's manifest in a process group of its own, which is terminated when the finalizer ends, with what
it prints kept in the working directory
(`pipeline.log`), hands an interrupt or a termination on to that group and then counts the run failed whatever
the program returned, and publishes what an encoded run registered: each output under the game's name, its
kind's, the run's label and the game's next number, a video with a sidecar, a recording and a scoreboard's
timeline with none; then the working directory goes and the receipt says the run is complete.

The working directory goes with the log in it, as hstream-finalize's does, so whoever reads the log by its name
has what it read before that. With `log_ends_late` the finalizer writes the log itself and gives it what its
program printed from its last pair's record on only when the working directory is gone, through the descriptor
it kept: a reader that kept the log has its end, and a reader by the log's name never sees it. That is the
order a run's end can take under any finalizer, made certain.
"""

import ctypes
from decimal import Decimal
from fractions import Fraction
import hashlib
import http.server
import json
import math
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import threading
import time
import uuid

REFUSED_AT_THE_START = "The AMD application does not yet support %s (hm::application::StartUp)"
REFUSED = dict(
    direct="an encode job outside a managed run (--encode-job without HSTREAM_JOB_MANIFEST): run the script "
           "hstream-job exports",
    watch="watching a batch run in a browser (--encode-job under HSTREAM_BATCH_PREVIEW_DIR): export the job "
          "without --watch-program",
    prompts="an encode job of a game that would be calibrated first: {} (the saved rink mask is not marked reviewed "
            "and HSTREAM_RINK_MASK_PAINT_FLOW asks for its review (rink.mask_frame.manually_reviewed)): a job has "
            "no operator to answer a calibration's prompt (HSTREAM_RINK_MASK_PAINT_FLOW)")
# The archives a line may name: the sink, the name of its file, the kind its sidecar states, its sink's
# number, its size, and what each program opens it at where nothing names a bitrate, in kbit/s.
ARCHIVES = {
    "program": ("ENCODE_FILE", "program_8k_output", "program", 2, (4096, 2304), {True: 29506, False: 29372}),
    "program-4k": ("ENCODE_PROGRAM_4K_FILE", "program_4k_output", "program_4k", 6, (3840, 2160),
                   {True: 29506, False: 29372}),
    "program-mobile": ("ENCODE_PROGRAM_MOBILE_FILE", "program_mobile_output", "program_mobile", 7, (3840, 2160),
                       {True: 24000, False: 24000}),
    "stitched": ("ENCODE_STITCHED_FILE", "stitched_output", "stitched", 5, (7680, 2160), {True: 67142, False: 61000}),
}
PUBLICATION_LOCK = ".hm-output-publication.lock"


def read(path):
    return json.loads(Path(path).read_text())


def write(path, document):
    Path(path).write_text(json.dumps(document) + "\n")


def normalized(label):
    """A label as the names carry it: letters and numbers, with one `_` for what stands between them."""
    return "_".join(part for part in re.split(r"[ _-]+", label) if part)


def under_its_finalizer(ends_with_it):
    """What the finalizer gives the program it starts (Publication.cpp), as Popen's `preexec_fn`: a process
    group of its own, and the kernel's termination when the finalizer ends. A test that is killed has its
    run's group ended (AmdProgramLifecycleTest.py, launched_apart), which is the script's and the
    finalizer's and not the program's: with this a finalizer that is killed leaves no program playing. The
    stand-in has one thread, which waits for the program."""
    finalizer = os.getpid()
    prctl = ctypes.CDLL(None, use_errno=True).prctl

    def before_the_program():
        os.setpgid(0, 0)
        if ends_with_it:
            prctl(1, signal.SIGTERM)  # PR_SET_PDEATHSIG
            if os.getppid() != finalizer:
                os._exit(125)

    return before_the_program


def finalize(words):
    """The finalizer: a run admitted in the game, the program under its manifest, and the publication of what
    an encoded run registered. The program ends when its finalizer does."""
    fault = json.loads(os.environ["JOB_STAND_IN"]).get("fault")
    separator = words.index("--")
    command, own = words[separator + 1:], words[:separator]
    game = Path(own[own.index("--game-dir") + 1])
    run_id = own[own.index("--run-id") + 1] if "--run-id" in own else uuid.uuid4().hex
    root = os.environ.get("HM_OUTPUT_WORK_DIR")
    if not root:
        print("hstream-finalize: A new run requires a working output root", file=sys.stderr)
        return 1
    work = Path(root) / game.name / "runs" / run_id
    work.mkdir(parents=True)
    manifest = work / "run.yaml"
    run = dict(schema=1, id=run_id, game_dir=str(game), game_id=game.name, work=str(work), state="running",
               supervised=True, telemetry_only=False, telemetry_required=False, outputs=[])
    write(manifest, run)
    # The run is admitted in the game before its program starts, under the publication's lock.
    state = game / "_hockeymon"
    receipt_path = state / ("hstream-job-" + run_id + ".yaml")
    (state / PUBLICATION_LOCK).write_bytes(b"")
    write(receipt_path, dict(schema=1, state="complete" if fault == "receipt_not_admitted" else "admitted", id=run_id,
                             game_dir=str(game), game_id=game.name, work=str(work)))
    print("Encoding job; log: " + str(work / "pipeline.log"), flush=True)
    interrupted = []
    # `log_ends_late`: the program's lines pass through the finalizer, and what it printed from its last
    # pair's record on is kept back until the working directory is gone.
    late, kept_back, end = fault == "log_ends_late", [], None
    with open(work / "pipeline.log", "w") as log:
        process = subprocess.Popen(
            command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE if late else log, stderr=subprocess.STDOUT,
            env=dict(os.environ, HSTREAM_JOB_MANIFEST=str(manifest), HSTREAM_ARCHIVE_RUN_ID=run_id,
                     HSTREAM_RUNTIME_CACHE_DIR=str(work / "runtime")),
            preexec_fn=under_its_finalizer(fault != "program_outlives_finalizer"))

        def hand_on(number, _frame):
            interrupted.append(number)
            if fault != "keeps_the_signal":
                try:
                    os.killpg(process.pid, number)
                except OSError:
                    pass

        signal.signal(signal.SIGINT, hand_on)
        signal.signal(signal.SIGTERM, hand_on)
        if late:
            end = os.fdopen(os.dup(log.fileno()), "w")
            for line in process.stdout:
                line = line.decode(errors="replace")
                if line.startswith("HSTREAM_AMD_FRAME "):
                    log.write("".join(kept_back))
                    log.flush()
                    kept_back = []
                kept_back.append(line)
        code = process.wait()
    try:
        return published(fault, game, work, manifest, receipt_path, code, interrupted)
    finally:
        if late:
            end.write("".join(kept_back))
            end.close()


def published(fault, game, work, manifest, receipt_path, code, interrupted):
    """The finalizer behind its program's end: the run's record, and the publication of an encoded run."""
    code = code if code >= 0 else 128 - code
    run = read(manifest)
    outcome = 128 + interrupted[0] if interrupted and fault != "takes_the_programs_status" else code
    run["runner_exit"] = 0 if fault == "records_no_status" else outcome
    run["runner_succeeded"] = outcome == 0
    if outcome != 0 and fault != "records_no_failure":
        run["state"] = "failed"
    write(manifest, run)
    if outcome != 0:
        return outcome
    if run["state"] != "encoded":
        print("hstream-finalize: Encoding did not complete; working data retained at " + str(work), file=sys.stderr)
        return 1
    numbers = [int(match.group(1)) for path in game.iterdir()
               for match in [re.search(r"-(\d+)\.(?:mp4|db|jsonl)$", path.name)] if match]
    number = max(numbers, default=0) + 1 + (1 if fault == "number_off" else 0)
    label = normalized(run.get("output_label", ""))
    suffix = ("--" + label if label and fault != "label_missing" else "") + "-%d" % number
    artifacts = []
    for output in run["outputs"]:
        kind = output["kind"]
        if kind == "telemetry":
            destination = game / ("%s_telemetry%s.db" % (game.name, suffix))
        elif kind == "scoreboard":
            destination = game / ("%s_scoreboard%s.jsonl" % (game.name, suffix))
        else:
            destination = game / ("%s-%s-with-audio%s.mp4" % (game.name, ARCHIVES[kind][1], suffix))
        shutil.copy2(output["path"], destination)
        artifacts.append(dict(kind=kind, destination=str(destination)))
        print("Published " + str(destination), flush=True)
        if kind not in ("telemetry", "scoreboard") and fault != "no_sidecar":
            sidecar = Path(str(destination) + ".hstream-archive.json")
            write(sidecar, dict(schema=1, game_id=game.name, start_time_ms=0,
                                kind="other" if fault == "sidecar_kind" else ARCHIVES[kind][2]))
            artifacts.append(dict(kind="sidecar", video_kind=kind, destination=str(sidecar)))
    if fault == "publishes_nothing":
        for artifact in artifacts:
            Path(artifact["destination"]).unlink()
        artifacts = []
    write(receipt_path, dict(run, state="published" if fault == "receipt_state" else "complete", artifacts=artifacts,
                             telemetry_required=run["telemetry_required"] and fault != "receipt_not_required"))
    if fault != "work_left":
        shutil.rmtree(work)
    return 0


def saved_start(config):
    """The game's saved start, `playback.start_seconds`, read as text; nought where it saves none."""
    lines = config.read_text().split("\n")
    for index, line in enumerate(lines):
        if line == "playback:":
            for inner in lines[index + 1:]:
                if not inner.startswith("  "):
                    break
                if inner.startswith("  start_seconds:"):
                    return Decimal(inner.split(":", 1)[1].strip())
    return Decimal(0)


def saved_corners(config):
    """The scoreboard's corners the game saves, `rink.scoreboard.perspective_polygon` on one line; nothing
    where it saves none so."""
    found = re.search(r"^\s*perspective_polygon:\s*(\[.*\])\s*$", config.read_text(), re.M)
    return json.loads(found.group(1)) if found else None


def save_corners(config, corners):
    """Saves the scoreboard's corners into the game, on the key's one line."""
    text, written = re.subn(r"^(\s*perspective_polygon:).*$", lambda found: found.group(1) + " " + json.dumps(corners),
                            config.read_text(), flags=re.M)
    assert written == 1, "the game's settings hold the corners' key once"
    config.write_text(text)


def calibration_state(config):
    """What the game's settings save of its calibration (`hstream_ui.stitching_calibration`), each value as
    the text of its one line."""
    lines = config.read_text().split("\n")
    begins = next((index for index, line in enumerate(lines) if line.rstrip() == "  stitching_calibration:"), None)
    state = {}
    if begins is not None:
        for line in lines[begins + 1:]:
            if line.strip() and len(line) - len(line.lstrip()) <= 2:
                break
            found = re.match(r"^    ([A-Za-z_]+):\s*(\S.*)$", line)
            if found:
                state[found.group(1)] = found.group(2).strip()
    return state


def save_calibration_state(config, values):
    """Writes values of the saved calibration's state, each on its key's one line under
    `hstream_ui.stitching_calibration`; a key the state has not yet is written as its first."""
    lines = config.read_text().split("\n")
    begins = next(index for index, line in enumerate(lines) if line.rstrip() == "  stitching_calibration:")
    ends = begins + 1
    while ends < len(lines) and not (lines[ends].strip() and len(lines[ends]) - len(lines[ends].lstrip()) <= 2):
        ends += 1
    for key, value in values.items():
        at = next((index for index in range(begins + 1, ends) if re.match(r"^    %s:" % re.escape(key), lines[index])),
                  None)
        if at is None:
            lines.insert(begins + 1, "    %s: %s" % (key, value))
            ends += 1
        else:
            lines[at] = "    %s: %s" % (key, value)
    config.write_text("\n".join(lines))


class Page:
    """The selector's page: an address with a token, a draft, and the operator's Save."""

    def __init__(self, draft):
        self.token, self.saved, self.answered = os.urandom(32).hex(), None, threading.Event()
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
                    self.reply(200, json.dumps(dict(message="Select the four corners.", points=draft)).encode())
                else:
                    self.reply(404 if path else 403)

            def do_POST(self):
                path = self.asked()
                body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
                if not path or self.headers.get("Origin") != page.origin:
                    self.reply(403)
                elif path == "/save":
                    page.saved = json.loads(body)["points"]
                    self.reply(200)
                    page.answered.set()
                else:
                    self.reply(404)

        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.origin = "http://127.0.0.1:%d" % self.server.server_address[1]
        threading.Thread(target=self.server.serve_forever, kwargs=dict(poll_interval=0.01), daemon=True).start()

    def announce(self):
        sys.stderr.write("Scoreboard corners are not configured. Open this private, expiring URL:\n  %s/?token=%s\n" % (
            self.origin, self.token))
        sys.stderr.flush()

    def close(self):
        self.server.shutdown()
        self.server.server_close()


def program(words):
    told = json.loads(os.environ["JOB_STAND_IN"])
    fault, application = told.get("fault"), told["application"]
    game, start, limit, sinks, options, label = None, None, None, None, {}, ""
    job, stage, rotation = False, False, Decimal(0)
    while words:
        word = words.pop(0)
        if word == "-g":
            game = words.pop(0)
        elif word.startswith("--start-time="):
            # Seconds, or the desktop's hours, minutes and seconds.
            parts = word.split("=", 1)[1].split(":")
            start = sum(Decimal(part) * 60 ** index for index, part in enumerate(reversed(parts)))
        elif word.startswith("-t="):
            limit = Fraction(word.split("=", 1)[1])
        elif word.startswith("--enable-sinks="):
            sinks = word.split("=", 1)[1]
        elif word.startswith("--stitch-rotate-degrees="):
            rotation = Decimal(word.split("=", 1)[1])
        elif word.startswith("--output-label="):
            label = word.split("=", 1)[1]
        elif word == "--encode-job":
            job = True
        elif word == "--stitching-calibration-only":
            stage = True
        elif word.startswith("--options="):
            # One setting, or the desktop's group of several.
            for item in word[len("--options="):].split(","):
                key, value = item.split("=", 1)
                options[key] = value
        elif word != "--enable-sources=URI-MULTIPLE":
            print("no line the stand-in plays: " + word, file=sys.stderr)
            return 78
    by_sink = {sink: kind for kind, (sink, *_) in ARCHIVES.items()}
    kinds = [by_sink.get(sink) for sink in (sinks or "").split(",")]
    if game is None or sinks is None or None in kinds:
        print("no line the stand-in plays", file=sys.stderr)
        return 78
    root = Path(os.environ["HM_GAME_DIR"]) / game
    state = root / "_hockeymon"
    claim = state / "game-operation.yaml"
    manifest = os.environ.get("HSTREAM_JOB_MANIFEST")
    # A line that names no rotation has the one the game's settings name, as the desktop's Save Preset writes
    # one: a desktop's job resolves its rotation from the saved settings.
    named_in_settings = re.search(r"^  post_stitch_rotate_degrees: *(\S+)", (state / "config.yaml").read_text(), re.M) \
        if (state / "config.yaml").is_file() else None
    if rotation == 0 and named_in_settings and named_in_settings.group(1) not in ("~", "null"):
        rotation = Decimal(named_in_settings.group(1))
    # The settings the desktop's main window names on every line it writes, by which a recipe is the desktop's.
    desktops = "stitching.canvas_renderer" in options and "video_out.tone.exposure" in options

    def refused(words_of_it, status):
        """A launch that is turned down before its game is opened: one line, a status, and nothing touched,
        but for what a fault does."""
        print(words_of_it, file=sys.stderr)
        if fault == "refusal_two_lines":
            print("and a second line", file=sys.stderr)
        if fault == "refusal_claims":
            claim.write_text("owner: x\n")
        if fault == "refusal_writes":
            (state / "stitching_generation_id").write_text("another generation\n")
        if fault == "refusal_plays":
            print("HSTREAM_AMD_FRAME sequence=0 time-ns=0", flush=True)
        return 0 if fault == "refusal_succeeds" else 3 if fault == "refusal_status" else status

    if job and not application and fault != "launcher_plays_the_job":
        # The launcher's parser has no word for the job's flag.
        if manifest:
            write(manifest, dict(read(manifest), state="failed"))
        return refused("hstream-cli: INVALID_ARGUMENT: " + (
            "Unknown option --something" if fault == "refusal_other_words" else "Unknown option --encode-job"), 1)
    if stage and not application and fault != "launcher_plays_the_panorama":
        # The launcher's parser takes no archive on the panorama's line.
        if manifest:
            write(manifest, dict(read(manifest), state="failed"))
        return refused("hstream-cli: INVALID_ARGUMENT: Stitched calibration playback supports the RENDER " + (
            "sink" if fault == "panorama_other_words" else "and FAKE sinks"), 1)
    # The stitched-only job: the panorama's line into the stitched archive alone, with the job's flag.
    stitched_job = job and stage and kinds == ["stitched"]
    if job and application and fault != "application_plays_everything":
        # The start-up's reading of a job's line, in its order.
        what = None
        if stitched_job and fault == "refuses_the_stitched_job":
            what = "starting a launch"
        elif not manifest:
            what = REFUSED["direct"]
        elif "HSTREAM_BATCH_PREVIEW_DIR" in os.environ:
            what = REFUSED["watch"]
        elif os.environ.get("HSTREAM_RINK_MASK_PAINT_FLOW") == "1" and "manually_reviewed: true" not in (
                state / "config.yaml").read_text():
            what = REFUSED["prompts"].format(game)
        elif fault == "refuses_the_mask_job" and calibration_state(state / "config.yaml").get(
                "rink_mask_status") == "pending":
            what = "an encode job of a game that would be calibrated first: %s (no saved rink mask)" % game
        elif fault == "refuses_the_desktops_recipe" and desktops:
            # As before a job's line was opened the window's table: a job that makes its mask, or turns the
            # saved output, is refused for the first setting of the window's that its line names.
            what = ("calibrating: the launch's options or overlay name stitching.canvas_renderer, and a launch "
                    "that calibrates %s names only the settings its table opens (kOpenCalibrationSettings)" % game)
        elif not stage and fault != "plays_a_board_behind":
            # The scoreboard's question of a job whose board would have no corners behind its mask's passes or
            # a turn, which retires them: with nobody to ask the job's own refusal, with an operator the
            # refusal of the page in a managed run, which ends with what the launch lacks: a job has no
            # preview. A turn makes the turned output's mask and nothing else, and each sentence says so.
            text = (state / "config.yaml").read_text()
            named = re.search(r"^  stitched_output_generation: (.*)$", text, re.M)
            turned = named is not None and named.group(1) != (
                "unturned" if rotation == 0 else "turned by %s" % rotation)
            passes = calibration_state(state / "config.yaml").get("rink_mask_status") == "pending"
            unchosen = re.search(r"^\s*perspective_polygon:\s*~\s*$", text, re.M) is not None
            drawn = options.get("pipeline.hmplaycropper.show-scoreboard") != "0"
            if drawn and (turned or (passes and unchosen)):
                made = "a turn of the saved output" if turned else "a calibration"
                once = "once the turned output's rink mask is made" if turned else "once the game is calibrated"
                detached = os.environ.get("HSTREAM_PROGRAM_BATCH") == "1"
                if detached or os.environ.get("HM_NO_SCOREBOARD") == "1":
                    what = ("an encode job whose scoreboard has no corners behind %s, with nobody to ask "
                            "(--encode-job with %s=1): the launch draws or reads a scoreboard, and Program of %s "
                            "would come to its first picture without corners %s; no launch has played a job "
                            "there" % (made, "HSTREAM_PROGRAM_BATCH" if detached else "HM_NO_SCOREBOARD", game,
                                       once))
                else:
                    what = ("selecting the scoreboard's corners behind %s in a managed run: the launch draws or "
                            "reads a scoreboard, and Program of %s would ask for its corners at its first picture "
                            "%s; the launch has no preview, and no launch of the one application has played "
                            "that page under a manifest without one" % (made, game, once))
        if what:
            return refused(REFUSED_AT_THE_START % ("starting a launch" if fault == "refusal_other_words" else what), 78)
    if not manifest or (stage and not stitched_job and fault != "launcher_plays_the_panorama"):
        print("no line the stand-in plays: a run with no manifest, or the panorama's", file=sys.stderr)
        return 78

    # The run: where it begins, and how many pairs it plays.
    rate = Fraction(*told["rate"])
    period = Fraction(10**9) / rate
    begin = Fraction(start if start is not None else saved_start(state / "config.yaml")) * 10**9
    first = max(0, math.ceil((begin - told["phase_ns"]) / period))
    left = told["pairs"] - first
    count = left if limit is None else min(left, math.ceil(limit * rate))
    if fault == "stops_short" and limit is None:
        count = max(1, count // 2)
    if count <= 0:
        print("hstream-cli: OUT_OF_RANGE: the start has no pair", file=sys.stderr)
        return 1
    times = [int(told["phase_ns"] + (first + index) * period) for index in range(count)]
    work = Path(manifest).parent
    capture = options.get("hstream_ui.job.capture_telemetry", "true") == "true"
    if fault == "records_anyway":
        capture = True
    if fault == "records_nothing":
        capture = False
    settings = read(os.environ["HSTREAM_USER_CONFIG_SNAPSHOT"])["values"].get("runtime", {}).get("amd", {})

    claim.write_text("owner: the stand-in\n")
    # What a playback writes: the two journals touched, and the generation's identity bound to this copy.
    for journal in (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1"):
        (state / journal).write_bytes(b"")
    identity = state / "stitching_generation_id"
    bound = "bound to %s\n" % state
    if not identity.read_text().endswith(bound):
        identity.write_text(identity.read_text().splitlines(keepends=True)[0] + bound)
    if application and not stage:
        # The configurator's generated play tracker file, named by its content.
        runtime = state / "hstream-runtime"
        runtime.mkdir(exist_ok=True)
        (runtime / ("play_tracker_config-%s.yaml" % hashlib.sha256(b"tracker").hexdigest()[:16])).write_text("{}\n")
    if fault == "artifact":
        (state / "seam_file.png").write_text("another seam\n")
    if fault == "stranger":
        (state / "left-behind.txt").write_text("x\n")

    # A launch at another rotation than the game's saved output turns it, by both programs: the saved rink mask,
    # the stitched still and the scoreboard's corners go, with the saved output's name. Program's line then
    # makes the turned output's mask, below, and its settings name the turned output; the panorama's line makes
    # none, and its settings name no output.
    saved_text = (state / "config.yaml").read_text()
    named = re.search(r"^  stitched_output_generation: (.*)$", saved_text, re.M)
    output = "unturned" if rotation == 0 else "turned by %s%s" % (
        rotation, ", in its own words" if fault == "names_another_output" else "")
    # A game that names no saved output is stale for a rotated launch by the record of the rotation the saved
    # output was last dropped for (`stitching.generated_field_mask_post_stitch_rotate_degrees`): where the game
    # holds none, or another rotation's, the launch turns, and writes the record.
    recorded = re.search(r"^  generated_field_mask_post_stitch_rotate_degrees: *(\S+)", saved_text, re.M)
    stale = rotation != 0 and (recorded is None or Decimal(recorded.group(1)) != rotation)
    turns = (named.group(1) != output if named is not None else stale) and fault != "does_not_turn"
    if turns:
        for gone in ("rink_mask_0.png", "s.png"):
            if (state / gone).exists() and not (fault == "turn_keeps_the_mask" and gone == "rink_mask_0.png"):
                (state / gone).unlink()
        if fault != "turn_keeps_the_name":
            # The saved output's name goes, and the settings hold the record of the turn. Where the line makes
            # the turned output's mask, Program's, the settings then name the turned output; the panorama's
            # line makes none and names none.
            if named is not None:
                saved_text = (saved_text.replace(named.group(0) + "\n", "") if stage else
                              saved_text.replace(named.group(0), "  stitched_output_generation: " + output))
            record = "  generated_field_mask_post_stitch_rotate_degrees: %s" % rotation
            if recorded is not None:
                saved_text = saved_text.replace(recorded.group(0), record)
            elif re.search(r"^stitching:$", saved_text, re.M):
                saved_text = re.sub(r"^stitching:$", "stitching:\n" + record, saved_text, count=1, flags=re.M)
            else:
                saved_text += "stitching:\n" + record + "\n"
        if fault != "turn_keeps_the_corners":
            saved_text = re.sub(r"^(\s*perspective_polygon:).*$", r"\1 ~", saved_text, flags=re.M)
        (state / "config.yaml").write_text(saved_text)
        if stage and fault == "panorama_turn_says_a_stage":
            print("HSTREAM_CALIBRATION stage=rink-mask status=started message=On the panorama's line", flush=True)

    # A game short of its rink mask alone, on Program's line: the saved calibration is pending from the mask's
    # stage and the mask's file is gone. Both programs make the mask before the graph that plays, in passes of
    # their own that discard: the mask's stage, started and complete, the mask's file, the frame it was made
    # from, and the calibration complete under the owner it had. The application then says that its playback
    # has restarted; the launcher that it starts, and that it has.
    saved = calibration_state(state / "config.yaml")
    mask = state / "rink_mask_0.png"
    owed = saved.get("rink_mask_status") == "pending" or turns
    if not stage and owed and not mask.exists() and fault != "makes_no_mask":
        record = "HSTREAM_CALIBRATION stage=%s status=%s message=%s"
        if fault == "solves_too":
            print(record % ("features", "started", "Finding features"), flush=True)
            print(record % ("features", "complete", "Features are ready"), flush=True)
        print(record % ("rink-mask", "started", "Preparing mask at recording time 1.000 seconds (-00:00:01)"), flush=True)
        print(record % ("rink-mask", "started", "Looking for the ice surface in the stitched panorama"), flush=True)
        if fault != "mask_not_written":
            mask.write_text("the rink mask of %s%s\n" % (game, ", its own" if fault == "own_mask" else ""))
        # A launch that makes the mask writes its second file and the stitched still again.
        (state / "rink_mask_1.png").write_text("the rink mask of %s, its second file\n" % game)
        (state / "s.png").write_text("the stitched still of %s\n" % game)
        if fault == "mask_replaces_the_seam":
            (state / "seam_file.png").write_text("another seam\n")
        kept = state / "rink-mask-input" / hashlib.sha256(b"the mask's frame").hexdigest()
        kept.mkdir(parents=True, exist_ok=True)
        (kept / "manifest.yaml").write_text("the frame the mask was made from\n")
        (kept / "input.tiff").write_text("a frame\n")
        if fault == "replaces_the_maps":
            (state / "mapping_0000_x.tif").write_text("another map\n")
        marks = dict(status="complete", rink_mask_status="complete", artifacts_invalidated="false")
        if fault == "leaves_the_mask_pending":
            marks = {}
        if fault == "another_owner":
            marks["invalidation_id"] = "another-owner"
        if saved.get("rink_mask_status") == "pending":
            save_calibration_state(state / "config.yaml", marks)
        print(record % ("rink-mask", "complete", "Ice surface calibration is ready"), flush=True)
        if fault == "mask_twice":
            print(record % ("rink-mask", "complete", "Ice surface calibration is ready"), flush=True)
        if fault == "mask_started_again":
            print(record % ("rink-mask", "started", "Once more"), flush=True)
        print(record % ("calibration", "complete", "Stitching and ice mask preparation are complete"), flush=True)
        if not application:
            print(record % ("playback-restart", "started", "Starting playback"), flush=True)
        print(record % ("playback-restart", "complete", "Playback restarted after ice mask preparation"), flush=True)

    # The detector: one entry of the cache the user configuration names, compiled by the run that misses it.
    # The panorama's line has no detector.
    if not stage:
        cache = Path(settings.get("model_cache", {}).get("directory", str(work / "model-cache")))
        cache.mkdir(parents=True, exist_ok=True)
        key = hashlib.sha256(b"its own detector" if fault == "own_detector" else b"the detector").hexdigest()
        entry = cache / key
        print("MIGraphX cache %s: %s" % ("hit" if entry.exists() else "miss", key), flush=True)
        entry.write_text("compiled\n")

    # The archives: each opened at its bitrate, and registered when it is opened or when it is written.
    key_kbps = settings.get("output", {}).get("bitrate_kbps")
    if fault == "ignores_the_bitrate_key":
        key_kbps = None
    opened = {}
    for kind in kinds:
        _, name, _, sink, (width, height), own = ARCHIVES[kind]
        bitrate = own[application]
        if kind in ("program", "program-4k") and key_kbps:
            bitrate = int(key_kbps)
        if kind == "stitched" and "pipeline.sink5.bitrate" in options:
            bitrate = (int(options["pipeline.sink5.bitrate"]) + 999) // 1000
        print("HSTREAM_AMD_ARCHIVE sink=%d width=%d height=%d bitrate-kbps=%d" % (sink, width, height, bitrate),
              flush=True)
        path = work / ("%s-with-audio.hstream-managed-%s.mkv" % (name, uuid.uuid4().hex[:8]))
        opened[kind] = (path, bitrate)

    # The game's rink map on the archives, where the line turns it on. A map that cannot be loaded is said
    # once, and the archives are written without it.
    mapped = options.get("output.rink-map.enable") == "true" and fault not in ("draws_no_map", "map_unavailable")
    if fault == "map_unavailable" and options.get("output.rink-map.enable") == "true":
        print("HSTREAM_OUTPUT_RINK_MAP status=unavailable message=The launch's settings name no game directory "
              "for its rink map", file=sys.stderr, flush=True)

    def panel(kind):
        """The map's panel on an archive: where it stands, and what its last line says of the frames."""
        if not mapped:
            return None
        place = "elsewhere" if fault == "map_elsewhere" else options.get("output.rink-map.position")
        if kind != "stitched":
            return dict(place=place, says="the players it places")
        return dict(place=place, says="no tracks" if stage else "waits for tracks")

    # The game's scoreboard, on Program's line: drawn at the corners the game saves, where they are not all
    # nought, on an archive of Program's picture; and read there where the line names a layout.
    config = state / "config.yaml"
    corners = None if stage else saved_corners(config)
    hidden = options.get("pipeline.hmplaycropper.show-scoreboard") == "0"
    if hidden:
        corners = None
    if not stage and not hidden and corners is None and re.search(r"^\s*perspective_polygon:\s*~\s*$", config.read_text(), re.M):
        # Corners nobody has chosen: the first picture is answered by the run's environment.
        detached = os.environ.get("HSTREAM_PROGRAM_BATCH") == "1"
        unasked = os.environ.get("HM_NO_SCOREBOARD") == "1"
        asks = not detached and not unasked and fault != "plays_without_asking"
        if (detached and fault == "asks_when_detached") or (unasked and fault == "asks_when_unasked"):
            # A page that nobody was to be asked with: announced, and not waited for.
            Page([]).announce()
        # The cropper asks a detached run first: with both variables nobody is asked and nothing is saved.
        if (unasked and not detached and fault != "saves_nothing_unasked") or (
                detached and fault == "saves_when_detached"):
            save_corners(config, [[0, 0]] * 4)
            # The cropper reads back what the selection saved, and says so.
            if fault != "silent_reload":
                print("Scoreboard overlay disabled by config reload", flush=True)
        if asks:
            page = Page([[1, 1], [2, 1], [2, 2], [1, 2]] if fault == "page_draft_not_empty" else [])
            page.announce()
            # A page nobody answers: no row of the twin reaches this, because the cases' operator answers
            # every page it is shown. The stand-in then ends as the selector's expiry ends a run.
            if not page.answered.wait(told.get("page_wait", 20)):
                print("hstream-cli: DEADLINE_EXCEEDED: Scoreboard selector capability expired", file=sys.stderr)
                claim.unlink()
                return 1
            page.close()
            corners = page.saved
            if fault == "page_saves_other_corners":
                corners = [[point[0] + 1, point[1]] for point in corners]
            save_corners(config, corners)
            if fault != "silent_reload":
                print("Loaded scoreboard perspective polygon from config reload", flush=True)
            if fault == "asks_twice":
                Page([]).announce()
    board = bool(corners) and any(any(point) for point in corners)
    reads = board and "rink.scoreboard.readings.layout" in options

    def archive_text(kind, pictures, partial):
        _, bitrate = opened[kind]
        return dict(kind=kind, frames=pictures - (1 if fault == "archive_short" and not partial else 0) + (
                        1 if fault == "pass_in_the_archive" and not partial else 0),
                    first_ns=times[0] + (1 if fault == "other_pictures" else 0), last_ns=times[pictures - 1],
                    bitrate=bitrate, sound=True, partial=partial, rink_map=panel(kind),
                    board=board and kind != "stitched" and fault != "draws_no_board",
                    rotation=str(Decimal(0) if fault in ("does_not_turn", "archive_unturned") else rotation))

    def register(kind, path):
        run = read(manifest)
        run["outputs"].append(dict(path=str(path), kind=kind))
        write(manifest, run)

    if application:
        # The application's outputs write in place: the file stands, and is registered, from the first pair.
        for kind, (path, _) in opened.items():
            write(path, archive_text(kind, 1, True))
            register(kind, path)
    run = read(manifest)
    if label:
        run["output_label"] = label
    run["telemetry_required"] = capture
    write(manifest, run)

    stopped = []
    signal.signal(signal.SIGINT, lambda number, _frame: stopped.append(number))
    if not application or fault == "application_cancels":
        signal.signal(signal.SIGTERM, lambda number, _frame: stopped.append(number))
    played = 0
    for index, moment in enumerate(times):
        if stopped:
            break
        print("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (index, moment), flush=True)
        played = index + 1
        time.sleep(told["pace"])
    if signal.SIGTERM in stopped and fault != "launcher_completes":
        # The launcher cancels: nothing under an archive's name, the game unclaimed, the run failed.
        for kind, (path, _) in opened.items():
            if path.exists():
                path.unlink()
            if fault == "cancel_leaves_archive":
                write(path, archive_text(kind, max(played, 1), True))
                register(kind, path)
        write(manifest, dict(read(manifest), state="failed"))
        if fault != "cancel_keeps_claim":
            claim.unlink()
        return 143
    # The run's end: the archives written, the recording closed, the manifest completed, the claim let go.
    for kind, (path, _) in opened.items():
        write(path, archive_text(kind, played, False))
        if not application:
            register(kind, path)
    if capture and fault != "no_recording":
        database = work / (game + "_telemetry-1.db")
        write(database, dict(game=game, completed=0 if fault == "incomplete_recording" else 1,
                             outcome="end-of-stream", samples=played - (1 if fault == "fewer_samples" else 0)))
        register("telemetry", database)
    # A board that is read: three readings a second from the first pair, printed where the line asks for it.
    # The application keeps their timeline, a first line that names the game and then the readings, and
    # registers it; the launcher keeps none, and says so.
    if reads:
        layout = options["rink.scoreboard.readings.layout"].capitalize()
        records = []
        for third in range(played * 3):
            index = math.ceil(Fraction(third, 3) * rate)
            if index >= played:
                break
            records.append(json.dumps(dict(
                schema="hstream-scoreboard-reading-v1", layout=layout,
                time_ns=times[index] + (1 if fault == "other_readings" else 0), fields={}), separators=(",", ":")))
        if options.get("rink.scoreboard.readings.log") == "true":
            for record in records:
                print("HSTREAM_SCOREBOARD_READING " + record, flush=True)
        if (application and fault != "no_timeline") or fault == "launcher_keeps_timeline":
            kept = list(records)
            if fault == "timeline_other_lines":
                kept[-1] = kept[-1].replace("time_ns", "time")
            first = json.dumps(dict(schema="hstream-scoreboard-timeline-v1", game_id=game,
                                    start_time_ms=times[0] // 10**6), separators=(",", ":"))
            timeline = work / (game + "_scoreboard.jsonl")
            timeline.write_text("\n".join(([] if fault == "timeline_no_first_line" else [first]) + kept) + "\n")
            register("scoreboard", timeline)
        elif not application and fault != "launcher_silent_on_timeline":
            print("rink.scoreboard.readings.record is set, and the AMD launcher keeps no scoreboard timeline: the run "
                  "publishes none.", file=sys.stderr, flush=True)
    print("HSTREAM_AMD_COMPLETE frames=%d track-observations=%d" % (played, max(0, played - 1)), flush=True)
    # An interrupted run is the application's to count failed; the launcher completes it. The finalizer
    # counts either failed.
    interrupted = signal.SIGINT in stopped
    write(manifest, dict(read(manifest), state="failed" if interrupted and application else "encoded"))
    if fault == "leaves_a_process":
        subprocess.Popen(["sleep", "30"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)
    if fault != "claim_left":
        claim.unlink()
    return 3 if fault == "status" else 0


def main():
    words = sys.argv[1:]
    if words and words[0] == "--finalize":
        return finalize(words[1:])
    return program(words)


if __name__ == "__main__":
    sys.exit(main())
