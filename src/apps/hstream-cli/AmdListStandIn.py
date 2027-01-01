#!/usr/bin/env python3
"""A program that behaves as a Program launch does when it is stopped, terminated, clipped and told what to
write, without a device; and a finalizer beside it.

    AmdListStandIn.py -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=SINKS [--start-time=S] [-t=L]
        [--clip-end-time=E] [--options=KEY=VALUE[,KEY=VALUE]...]... [--settings-overlay FILE]
    AmdListStandIn.py --finalize --game-dir GAME --work-root ROOT --run-id ID -- PROGRAM ...

It is what amd_list_case_test plays the stop, clip and output cases against (AmdListCases.py): the cases'
expectations are held to a program that meets them in either role, and to the same program doing one thing
wrong.

LIST_STAND_IN is a JSON document:
    rate         [numerator, denominator]: the pairs a second
    phase_ns     the time of the recording's pair 0
    pairs        how many pairs the recording holds
    application  true: it answers as the one application does; false: as the AMD launcher does
    pace         seconds between two pairs
    drain        seconds a run takes to finish its archives behind its last pair
    interval     seconds between two playback records of the application, which it says as a desktop's child
    plays_first  in the application's role, the pairs it reports before it reads its input: the application
                 reads its commands once its graph plays (2 where this is not given; the launcher reads
                 them before its first pair)
    canvas       [width, height]: the stitched canvas, where it is not the one the game's saved calibration
                 names
    input        a file: it keeps there what it found in its environment of a launch that is read in step,
                 and every line of its input
    fault        the one thing it does wrong, or nothing (the names are the branches below)

A launch that finds STAND_IN_READ_IN_STEP=1 in its environment is read in step (AmdPauseCommandCases.py, play):
its input says how many of its lines its case has read (`#read N`), and the run stands behind each line it
says until that line is read, so a command finds the run where the line that asked for it left it. With the
fault `out_of_step` it takes no such word: it plays on, and its run is over before it takes a line of its
input.

A pair K has the time phase_ns + K periods. A run plays the pairs from the first one at or after its start,
which its line names or a setting does (`playback.start_seconds`, by an option or by a settings overlay): a
bounded run ceil(length x rate) of them, a clip the pairs before its end, a run with neither to the
recording's last pair. A clip says how it ended: at its boundary, at the source's end, or interrupted.

Its sinks are the sink that discards, or archives: Program's, the 4K copy, the mobile copy and the stitched
archive, each written where an option names its file. Each is announced, with its kind, its codec and its
size: Program's as the launch names it (`runtime.amd.output`), the 4K copy inside 3840x2160, the mobile copy
inside its bound (`video_out.program_mobile`), the stitched archive the game's saved canvas fitted into what
an encoder takes. An archive is a text here: how many pictures it holds and how long it is, whether it
carries sound, its codec, size and depth, each picture's level, which follows the exposure its launch names,
and each picture's time. The launcher writes an archive under its name when it is whole; the application
writes into the file it made when its sinks were made, and keeps a lock's file beside it. A stitched sink
that names no scaling filter is refused by the launcher before it writes anything; the application plays it.
The launcher says the panorama's size in a record of its own.

A command is taken between two pairs, once its line has ended: `q`; a pause of the process and its resume;
a seek, which no run that writes an archive carries out; a reset of the playback rates; the selection of a
preview's channel, which a launch without a preview answers in its program's words; and the selection of a
preview's layers, which such a launch refuses in one line, the same in both programs. The launcher reads
its input before its first pair, so a stop that is in the input at the launch cancels the run, and a jump
to the recording's end ends it with no pair; the application reads its input once it has played. A paused
run whose input ends is cancelled by the launcher; to the application the input's end is nothing.

An interrupt ends either program in order, and the application then says its own word, `App run successful`,
before its last record, as after any run that ended in order; the launcher has no such word. A termination
is taken by the launcher: it says that it is cancelled, removes its claim and ends with status 143, with
nothing under an archive's name; the application has no handler for it and dies by the signal, with its
files as far as they were written, their locks and its claim. A game that is claimed refuses a launch.

Under a manifest (HSTREAM_JOB_MANIFEST) the run registers its archive and completes the manifest: the
launcher as encoded whether or not it was interrupted, the application as failed where it was. The finalizer
runs a program under a manifest in a process group of its own, keeps what it prints in the run's working
directory (`pipeline.log`), hands an interrupt on to that group and then marks the run failed whatever its
program did, and publishes the archive of a run that was completed: under the game's name, with a sidecar
and a receipt; a run that was not completed keeps its working directory.
"""
from decimal import Decimal
from fractions import Fraction
import ctypes
import json
import math
import os
from pathlib import Path
import re
import select
import shutil
import signal
import subprocess
import sys
import time

CANCELLED = "hstream-cli: CANCELLED: "
REFUSED_COMMAND = "runtime command failed: unsupported or malformed AMD Program command"
# A sink's kind, its number, the option that names its file, and its codec.
SINKS = {
    "ENCODE_FILE": ("program", 2, "video_out.output_video_path", "hevc"),
    "ENCODE_PROGRAM_4K_FILE": ("program-4k", 6, "pipeline.sink6.output-file", "hevc"),
    "ENCODE_PROGRAM_MOBILE_FILE": ("program-mobile", 7, "pipeline.sink7.output-file", "h264"),
    "ENCODE_STITCHED_FILE": ("stitched", 5, "pipeline.sink5.output-file", "hevc"),
}
# The widest picture an encoder takes.
ENCODERS_WIDEST = 8192


IN_STEP = "STAND_IN_READ_IN_STEP"
# Whether the launch is read in step, and the lines it has said.
STEP = dict(on=False, said=0)


def stand(text):
    """In a launch that is read in step, the run stands behind what it has just said until its case has read
    it, and has sent what it made the case send."""
    STEP["said"] += text.count("\n") + 1
    if STEP["on"]:
        FEED.stand(STEP["said"])


def say(text):
    sys.stdout.write(text + "\n")
    sys.stdout.flush()
    stand(text)


def complain(text):
    sys.stderr.write(text + "\n")
    sys.stderr.flush()
    stand(text)


def said_at_a_signal(text, descriptor=1):
    """A line said from a signal's handler: the whole line in one write, past the stream's buffer. The handler
    can come while the run is inside that buffer's own write, and a second write through the buffer from there
    is an error of the interpreter's own (a reentrant call): it ended a stand-in that was to say a line and die
    by its signal in an error instead, and its fault's row then failed for another reason than its own."""
    os.write(descriptor, (text + "\n").encode())


def grouped(text):
    """The settings one `--options` word names: KEY=VALUE, and more of them behind commas. A value may hold
    a comma: what stands behind one and is no KEY=VALUE belongs to the value before it."""
    settings, last = {}, None
    for part in text.split(","):
        if "=" in part and re.match(r"^[A-Za-z_][A-Za-z0-9_.\-]*=", part):
            last, value = part.split("=", 1)
            settings[last] = value
        elif last is not None:
            settings[last] += "," + part
    return settings


def flattened(document, path=""):
    """A document's leaves by their dotted paths, each as an option's text would give it."""
    leaves = {}
    for key, value in document.items():
        name = path + "." + key if path else key
        if isinstance(value, dict):
            leaves.update(flattened(value, name))
        else:
            leaves[name] = str(value)
    return leaves


def fitted(size, bound):
    """A picture fitted into a bound: in its own shape, even, and never enlarged."""
    scale = min(1, Fraction(bound[0], size[0]), Fraction(bound[1], size[1]))
    return int(size[0] * scale) & ~1, int(size[1] * scale) & ~1


def leave_a_process():
    """A process that outlives the one that started it, in its session, for a few seconds."""
    if os.fork() == 0:
        for descriptor in (0, 1, 2):
            os.close(descriptor)
        signal.signal(signal.SIGTERM, signal.SIG_DFL)
        signal.signal(signal.SIGINT, signal.SIG_IGN)
        time.sleep(4)
        os._exit(0)


class Input:
    """The run's input, read where the run asks for it: its whole lines, and its end, once. A line that says
    how many of the run's lines its case has read (`#read N`, in a launch that is read in step) is no line of
    the run's: its number is kept."""

    def __init__(self):
        self.buffer, self.lines, self.ended, self.told, self.read, self.kept = b"", [], False, False, 0, None

    def fill(self):
        """What has come is read: its whole lines are kept, and the input's end."""
        chunk = os.read(0, 65536)
        if not chunk:
            self.ended = True
            return
        *whole, self.buffer = (self.buffer + chunk).split(b"\n")
        for line in whole:
            line = line.decode()
            if self.kept:
                with open(self.kept, "a") as kept:
                    kept.write(line + "\n")
            if line.startswith("#read "):
                self.read = int(line.split()[1])
            else:
                self.lines.append(line)

    def take(self, wait):
        """A line that has ended; nothing where none has within `wait` seconds; None, once, at the input's
        end."""
        deadline = time.monotonic() + wait
        while True:
            if self.lines:
                return self.lines.pop(0)
            remaining = max(0.0, deadline - time.monotonic())
            if self.ended:
                if not self.told:
                    self.told = True
                    return None
                time.sleep(remaining)
                return ""
            ready, _, _ = select.select([0], [], [], remaining)
            if not ready:
                return ""
            self.fill()

    def stand(self, said):
        """Waits until the run's case has read `said` of its lines, or the input has ended; the lines that come
        meanwhile are kept for the run."""
        while self.read < said and not self.ended:
            select.select([0], [], [])
            self.fill()


FEED = Input()


class Cancelled(Exception):
    """The launcher's way out of a run it does not finish: its words and its status."""

    def __init__(self, words, code):
        super().__init__(words)
        self.words, self.code = words, code


def under_its_finalizer(ends_with_it):
    """What the finalizer gives the program it starts (Publication.cpp), as Popen's `preexec_fn`: a process
    group of its own, and the kernel's termination when the finalizer ends. A test that is killed has its
    launch's group ended (AmdProgramLifecycleTest.py, launched_apart), which is the finalizer's and not the
    program's: with this a finalizer that is killed leaves no program playing. The stand-in has one thread,
    which waits for the program."""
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
    """The finalizer: a manifest, the program under it in a process group of its own with what it prints kept
    in the working directory, an interrupt handed on to that group, and the publication of a run that was
    completed. The program ends when its finalizer does."""
    told = json.loads(os.environ["LIST_STAND_IN"])
    fault = told.get("fault") or ""
    separator = words.index("--")
    command = words[separator + 1:]
    game = Path(words[words.index("--game-dir") + 1])
    run_id = words[words.index("--run-id") + 1]
    work = Path(words[words.index("--work-root") + 1]) / game.name / "runs" / run_id
    work.mkdir(parents=True)
    manifest = work / "run.yaml"
    manifest.write_text(json.dumps(dict(state="running", game_dir=str(game), outputs=[])) + "\n")
    # The run is admitted in the game before its program starts, under the publication's lock.
    receipt = game / "_hockeymon" / ("hstream-job-" + run_id + ".yaml")
    (game / "_hockeymon" / ".hm-output-publication.lock").write_bytes(b"")
    receipt.write_text(json.dumps(dict(state="admitted")) + "\n")
    print("Encoding job; log: " + str(work / "pipeline.log"), flush=True)
    interrupted = [0]
    with open(work / "pipeline.log", "w") as log:
        child = subprocess.Popen(command, env=dict(os.environ, HSTREAM_JOB_MANIFEST=str(manifest)), stdout=log,
                                 stderr=subprocess.STDOUT,
                                 preexec_fn=under_its_finalizer(fault != "program_outlives_finalizer"))

        def forward(number, _frame):
            interrupted[0] = number
            if fault not in ("interrupt_not_marked", "interrupt_not_handed"):
                try:
                    os.killpg(child.pid, number)
                except OSError:
                    pass
        signal.signal(signal.SIGINT, forward)
        signal.signal(signal.SIGTERM, forward)
        code = child.wait()
    outcome = 128 + interrupted[0] if interrupted[0] and fault != "interrupt_not_marked" else (
        code if code >= 0 else 128 - code)
    run = json.loads(manifest.read_text())
    run["runner_exit"], run["runner_succeeded"] = outcome, outcome == 0
    if outcome != 0 and fault != "interrupt_state_kept":
        run["state"] = "failed"
    manifest.write_text(json.dumps(run) + "\n")
    if outcome != 0:
        if fault == "work_removed":
            shutil.rmtree(work)
        return outcome
    completed = run["state"] == "encoded"
    if not completed:
        if fault != "finalizer_silent":
            complain("hstream-finalize: Encoding did not complete; working data retained at " + str(work))
        if fault == "work_removed":
            shutil.rmtree(work)
        if fault != "fails_but_publishes":
            return 1
    numbers = [int(match.group(1)) for path in game.iterdir()
               for match in [re.search(r"-(\d+)\.(?:mp4|db|jsonl)$", path.name)] if match]
    number = max(numbers, default=0) + 1
    artifacts = []
    for output in run["outputs"]:
        destination = game / ("%s-program_4k_output-with-audio-%d.mp4" % (game.name, number))
        shutil.copy2(output["path"], destination)
        artifacts.append(dict(kind=output["kind"], destination=str(destination)))
        if fault != "no_sidecar":
            sidecar = Path(str(destination) + ".hstream-archive.json")
            sidecar.write_text(json.dumps(dict(schema=1, game_id=game.name, kind="program_4k")) + "\n")
            artifacts.append(dict(kind="sidecar", video_kind=output["kind"], destination=str(sidecar)))
    if not completed:
        return 1
    if fault == "publishes_more":
        (game / (game.name + "-stray-1.mp4")).write_text("{}\n")
    receipt.write_text(json.dumps(dict(state="failed" if fault == "receipt_state" else "complete",
                                       artifacts=artifacts)) + "\n")
    if fault != "work_left":
        shutil.rmtree(work)
    return 0


def program(words):
    told = json.loads(os.environ["LIST_STAND_IN"])
    fault, application = told.get("fault") or "", told["application"]
    STEP["on"] = os.environ.get(IN_STEP) == "1" and fault != "out_of_step"
    if told.get("input"):
        FEED.kept = told["input"]
        with open(FEED.kept, "a") as kept:
            kept.write("%s=%s\n" % (IN_STEP, os.environ.get(IN_STEP, "")))
    game, start, limit, clip_end, sinks, options = None, None, None, None, "", {}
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
            options.update(grouped(word[len("--options="):]))
        elif word == "--settings-overlay":
            overlay = flattened(json.loads(Path(words.pop(0)).read_text()))
            if fault != "overlay_ignored":
                for key, value in overlay.items():
                    options.setdefault(key, value)
        elif word != "--enable-sources=URI-MULTIPLE":
            complain("no Program launch: " + word)
            return 78
    if start is None and "playback.start_seconds" in options:
        start = Decimal(options["playback.start_seconds"])
    archives = [] if sinks == "FAKE" else sinks.split(",")
    if game is None or start is None or not sinks or not set(archives) <= set(SINKS):
        complain("no Program launch")
        return 78
    if not application and os.environ.get("HSTREAM_AMD_PROGRAM_RUNNER") != "streaming":
        complain("the launcher was not asked for the shared graph")
        return 78
    if application and os.environ.get("HSTREAM_AMD_PROGRAM_RUNNER"):
        # The application has one Program graph: it plays under the launcher's runner variable and says so.
        complain("AMD session: HSTREAM_AMD_PROGRAM_RUNNER=%s is ignored: this program has one Program graph."
                 % os.environ["HSTREAM_AMD_PROGRAM_RUNNER"])
    if fault == "leaves_a_process":
        leave_a_process()
    if fault == "miopen_error":
        complain("MIOpen Error: /cache/x.ukdb: unable to open database file")

    rate = Fraction(*told["rate"])
    period = Fraction(10**9) / rate
    first = max(0, math.ceil((Fraction(start) * 10**9 - Fraction(told["phase_ns"])) / period))
    if fault == "first_late":
        first += 1
    recorded = max(0, told["pairs"] - first)
    bounds = ([math.ceil(limit * rate)] if limit is not None else []) + (
        [math.ceil((Fraction(clip_end) - Fraction(start)) * rate)] if clip_end is not None else [])
    count = min([recorded] + bounds)
    # A run that its bound ends says so of its clip; one that the recording ends first, the source's end.
    at_boundary = bool(bounds) and min(bounds) <= recorded
    if fault == "one_more" and at_boundary:
        count += 1
    if fault == "ends_early" and not at_boundary:
        count = max(0, count - 1)
    if fault == "short_run":
        count = min(count, 10)
    if fault == "plays_nothing":
        count = 0
    total_ns = round(count * period)
    if not bounds:
        # A run with no bound says the recording's length from its start.
        total_ns = round(Fraction(told["phase_ns"]) + told["pairs"] * period - Fraction(start) * 10**9)

    state = Path(os.environ["HM_GAME_DIR"]) / game / "_hockeymon"
    claim = state / "game-operation.yaml"
    managed = os.environ.get("HSTREAM_JOB_MANIFEST")

    def claimed_by_this():
        claim.write_text(
            json.dumps(dict(kind="pipeline", id="stand-in-%d" % os.getpid(), process_id=os.getpid())) + "\n")

    # A stitched sink that names no scaling filter: the launcher refuses the launch before it writes
    # anything; the application takes the sink with the default filter.
    unfiltered = "ENCODE_STITCHED_FILE" in archives and "pipeline.sink5.interpolation-method" not in options
    if unfiltered and ((not application and fault != "unfiltered_plays") or fault == "unfiltered_refused"):
        if fault == "unfiltered_pair_then_refuses":
            say("HSTREAM_AMD_FRAME sequence=0 time-ns=%d" % round(Fraction(told["phase_ns"]) + first * period))
        if fault == "unfiltered_claims":
            claimed_by_this()
        if fault == "unfiltered_writes":
            Path(options["pipeline.sink5.output-file"]).write_text("{}\n")
        complain("hstream-cli: INVALID_ARGUMENT: " + (
            "The stitched archive's sink is not complete" if fault == "unfiltered_words" else
            "The stitched archive needs a scaling filter: pipeline.sink5.interpolation-method"))
        return 1
    # A game that is claimed refuses a launch, in the claim's own words, with each program's status.
    if claim.exists() and fault != "ignores_claim":
        owner = json.loads(claim.read_text())
        refusal = ("FAILED_PRECONDITION: Game is owned by pipeline %s; %s" % (owner["id"], (
            "it is busy" if fault == "claim_words" else "wait for confirmed completion or cancellation cleanup")))
        if fault == "refused_after_playing":
            say("HSTREAM_AMD_FRAME sequence=0 time-ns=%d" % round(Fraction(told["phase_ns"]) + first * period))
        complain(refusal if application else "hstream-cli: " + refusal)
        if fault == "refusal_leaves_a_process":
            leave_a_process()
        if fault == "refusal_takes_claim":
            claim.unlink()
        return 9 if application else 1
    claimed_by_this()

    # The archives: each one's file, codec and size.
    canvas = tuple(told.get("canvas") or [
        int(line.split("=", 1)[1]) for line in (state / "stitching_canvas_provenance").read_text().split()
        if line.startswith(("canvas-width=", "canvas-height="))])
    shape = (int(options.get("runtime.amd.output.width", 3840)), int(options.get("runtime.amd.output.height", 2160)))
    if fault == "size_unnamed":
        shape = (3840, 2160)
    mobile = (int(options.get("video_out.program_mobile.max_width", 3840)),
              int(options.get("video_out.program_mobile.max_height", 2160)))
    encoded = fitted(canvas, (ENCODERS_WIDEST, ENCODERS_WIDEST))
    encoded = {"enlarged": (canvas[0] + 2, encoded[1]), "too_tall": (encoded[0], canvas[1] + 2),
               "odd_size": (encoded[0] - 1, encoded[1]), "copy_shape": (3840, 2160)}.get(fault, encoded)
    sizes = {"program": shape, "program-4k": fitted(shape, (3840, 2160)), "program-mobile": fitted(shape, mobile),
             "stitched": encoded}
    files = {}
    for sink in archives:
        kind, _, option, _ = SINKS[sink]
        if option in options:
            files[kind] = Path(options[option])
        else:
            # A managed run's archive is the configurator's reserved file, in the run's working directory.
            home = Path(managed).parent.parent if fault == "managed_elsewhere" else Path(managed).parent
            files[kind] = home / (kind.replace("-", "_") + "_output-with-audio.hstream-run.mkv")
    if fault == "program_beside" and set(files) == {"stitched"}:
        files["program"] = files["stitched"].with_name(files["stitched"].name.replace("stitched", "program"))
    if application:
        # The application writes into the files it made when its sinks were made, and keeps a lock's file
        # beside each; the launcher's files are not under their names before they are whole.
        for path in files.values():
            path.write_bytes(b"")
    if application != (fault in ("no_lock", "launcher_lock")):
        for path in files.values():
            Path(str(path) + ".hstream-lock").write_bytes(b"")
    if fault == "work_file" and os.environ.get("HM_OUTPUT_WORK_DIR"):
        root = Path(os.environ["HM_OUTPUT_WORK_DIR"]) / game
        root.mkdir(parents=True, exist_ok=True)
        (root / "left-in-the-working-output.txt").write_text("left\n")

    def sized(kind):
        number = next(number for known, number, _, _ in SINKS.values() if known == kind)
        width, height = sizes[kind]
        if fault == "size_said_wrong" and kind == "program-mobile":
            width -= 2
        say("HSTREAM_AMD_ARCHIVE sink=%d width=%d height=%d bitrate-kbps=29506" % (number, width, height))

    # Each archive the line names is announced, once, with its size: the application says the stitched
    # archive's size at the first panorama.
    for place, sink in enumerate(archives):
        kind, number, _, codec = SINKS[sink]
        if fault == "not_announced" and place == len(archives) - 1:
            continue
        for _ in range(2 if fault == "announced_twice" and kind == "program" else 1):
            say("HSTREAM_OUTPUT type=archive sink=%d kind=%s existed=0 size=-1 mtime-ms=-1 codec=%s path=%s" % (
                number, kind, codec, files[kind]))
        if not (application and kind == "stitched") and not (fault == "size_unsaid" and place == 0):
            sized(kind)
    if "stitched" in files and application == (fault == "panorama_said") and fault != "panorama_missing":
        said_canvas = (canvas[0] - 2, canvas[1]) if fault == "panorama_size_wrong" else canvas
        said_encoded = (encoded[0] - 2, encoded[1]) if fault == "panorama_encoded_wrong" else encoded
        say("HSTREAM_AMD_PANORAMA width=%d height=%d encoded-width=%d encoded-height=%d" % (
            *said_canvas, *said_encoded))

    exposure = float(options.get("video_out.tone.exposure", "0"))
    gain = 2 ** (exposure / 2)
    if fault == "tone_twice":
        gain *= gain
    if fault == "tone_missing":
        gain = 1.0
    run = dict(pairs=0, levels=[], times=[], generation=0, paused=False, stopping=False, interrupted=False,
               terminated=False, progress=1, record=time.monotonic(), at_end=False, count=count)
    feed = FEED

    def interrupt(*_):
        run["stopping"] = run["interrupted"] = True
    signal.signal(signal.SIGINT, interrupt)

    def die_by_the_signal():
        signal.signal(signal.SIGTERM, signal.SIG_DFL)
        os.kill(os.getpid(), signal.SIGTERM)

    def last_record():
        said_pairs = run["pairs"] + (1 if fault == "complete_wrong" else 0)
        say("HSTREAM_AMD_COMPLETE frames=%d track-observations=%d" % (said_pairs, 7 * run["pairs"]))

    def terminate(*_):
        if application:
            # The application has no handler: these are the faults of one that does something at the signal.
            if fault == "term_releases":
                claim.unlink()
            if fault == "term_removes_file":
                for path in files.values():
                    path.unlink()
            if fault == "term_words":
                said_at_a_signal(CANCELLED + "Program runtime cancelled", 2)
            if fault == "term_complete_then_dies":
                said_at_a_signal("HSTREAM_AMD_COMPLETE frames=%d track-observations=%d" % (
                    run["pairs"], 7 * run["pairs"]))
            if fault != "term_handled":
                die_by_the_signal()
        elif fault == "term_dies":
            die_by_the_signal()
        elif fault == "term_completes":
            # A launcher that takes a termination for a stop in order.
            run["stopping"] = True
            return
        run["terminated"] = True
    if not application or fault in ("term_releases", "term_removes_file", "term_words", "term_handled",
                                    "term_complete_then_dies"):
        signal.signal(signal.SIGTERM, terminate)

    def check():
        """A termination is taken where the run looks: it cancels the run, and a later interrupt does not
        make it a stop in order."""
        if run["terminated"] and not (fault == "interrupt_downgrades" and run["interrupted"]):
            raise Cancelled("Program runtime cancelled", 128 + signal.SIGTERM)

    def command(line):
        words = line.split()
        if not words:
            return
        name = words[0]
        archive_run = bool(files)
        if name == "q" and len(words) == 1:
            if not application and run["pairs"] == 0 and not run["at_end"] and fault != "queued_plays":
                # The launcher reads its input before its first pair: a stop that is in it cancels the run.
                if fault == "queued_pair_then_cancel":
                    pair()
                raise Cancelled("Program stopped before its first completed frame",
                                1 if fault == "queued_status" else 128 + signal.SIGINT)
            if application and run["pairs"] <= told.get("plays_first", 2) and fault == "queued_cancels":
                raise Cancelled("Program stopped before its first completed frame", 128 + signal.SIGINT)
            run["stopping"] = True
        elif name in ("@process-pause", "@process-resume") and len(words) == 2 and words[1].isdigit():
            generation, pause = int(words[1]), name == "@process-pause"
            if run["at_end"]:
                # A run at the recording's end looks at where its seek put it first, and ends.
                if fault == "pause_at_end_taken":
                    say("HSTREAM_PROCESS_PAUSE status=prepared generation=%d" % generation)
                return
            if not ((pause and generation > run["generation"]) or (not pause and generation == run["generation"])):
                say("runtime command ignored: stale process pause/resume generation=%d" % generation)
                return
            if pause and fault == "no_acknowledgment":
                return
            run["generation"], run["paused"] = generation, pause
            say("HSTREAM_PROCESS_PAUSE status=%s generation=%d" % ("prepared" if pause else "resumed", generation))
            if pause and fault == "pair_after_pause":
                pair()
            if not pause and fault == "pause_drops":
                run["dropped"] = True
            if not pause and fault == "pause_shortens":
                run["shortened"] = True
        elif name == "@seek" and len(words) == 3:
            generation = int(words[2])
            if archive_run and fault not in ("seek_moves", "queued_seek_ok"):
                say("HSTREAM_SEEK status=%s generation=%d reason=%s" % (
                    ("rejected", generation, "nonlocal-output-active") if application else
                    ("failed", generation, "local-render-required")))
            else:
                say("HSTREAM_SEEK status=ok generation=%d position_ns=%s" % (generation, words[1]))
        elif name == "@seek-relative" and len(words) == 3:
            generation = int(words[2])
            if application or run["pairs"] or archive_run or fault == "end_jump_refused":
                say("HSTREAM_SEEK status=%s generation=%d reason=%s" % (
                    ("rejected", generation, "pipeline-not-playing") if application else
                    ("failed", generation, "position-out-of-range")))
            else:
                # The launcher carries a jump out before its first pair: past the recording, it lands at
                # the recording's end, where no pair is.
                say("HSTREAM_SEEK status=ok generation=%d position_ns=%d" % (generation, total_ns))
                run["at_end"] = True
                run["count"] = 1 if fault == "end_jump_plays" else 0
        elif name == "@reset-progress-rate" and len(words) == 2:
            generation = int(words[1])
            if fault != "reset_not_carried":
                run["progress"] = generation
            say("HSTREAM_PROGRESS status=reset generation=%d stage=0 instance=aggregate instances=1" % generation)
        elif name == "@set-preview-active" and len(words) == 3:
            if fault == "channel_activated":
                say("HSTREAM_PREVIEW channel=%s status=activated generation=%s message=" % (words[1], words[2]))
            elif application:
                complain("runtime preview activation failed: " + (
                    "no preview" if fault == "channel_words" else "GPU-native UI previews are not configured"))
            else:
                say("HSTREAM_PREVIEW channel=%s status=unavailable generation=%s message=%s" % (
                    words[1], words[2], "Preview channel is not available in this run"
                    if fault == "channel_words" else "Desktop preview windows were not configured"))
        elif name == "@set-preview-overlays" and len(words) == 5:
            # A launch with no preview has no layers to select: both programs say so in one line.
            if fault == "overlays_applied":
                say("HSTREAM_PREVIEW_OVERLAYS status=applied generation=%s players=%s play=%s rink=%s" % tuple(
                    words[1:]))
            else:
                say("HSTREAM_PREVIEW_OVERLAYS status=failed generation=%s players=%s play=%s rink=%s reason=%s" % (
                    *words[1:], "unsupported-overlay" if fault == "overlays_reason" else "preview-unavailable"))
        else:
            say(REFUSED_COMMAND)

    def serve(wait):
        """Takes the commands that have come, waiting `wait` seconds for the first; a paused run waits for
        its resume, its stop, or its input's end."""
        while True:
            check()
            line = feed.take(wait)
            check()
            if line is None:
                # The input's end. The launcher cancels a paused run; to the application it is nothing.
                cancels = run["paused"] and (application == (fault == "eof_ends")) and fault != "eof_ignored"
                if cancels:
                    raise Cancelled("Runtime input closed while Program was paused", 0 if fault == "eof_status" else 1)
                if run["paused"] and fault == "eof_resumes":
                    run["paused"] = False
                line = ""
            if line:
                command(line)
            if run["stopping"]:
                return
            if run["paused"]:
                wait = 0.02
                continue
            if not line:
                return
            wait = 0

    def pair():
        now, sequence = time.monotonic(), run["pairs"]
        if sequence == 0 and "stitched" in files and application:
            sized("stitched")
        if fault == "gap" and sequence == 5:
            sequence = 6
        place = first + run["pairs"] + (1 if fault == "pair_time_off" and run["pairs"] == 3 else 0)
        moment = round(Fraction(told["phase_ns"]) + place * period)
        say("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (sequence, moment))
        run["levels"].append(100.0 * gain)
        run["times"].append(moment)
        run["pairs"] += 1
        processed = round(run["pairs"] * period)
        fields = ("processed_ns=%d total_ns=%d remaining_ns=%d eta_ns=%d speed_x=1.000000 fps=60.000000 "
                  "fps_avg=60.000000 fraction=%.6f stage=0 instance=aggregate instances=%d generation=%d" % (
                      processed, total_ns, max(0, total_ns - processed), max(0, total_ns - processed),
                      processed / max(1, total_ns), 2 if fault == "record_instance" else 1, run["progress"]))
        if fault == "record_field":
            fields = fields.replace(" eta_ns=%d" % max(0, total_ns - processed), "")
        child = os.environ.get("HSTREAM_UI_PARENT_PID") == str(os.getppid())
        if application == (fault == "records_printed") and not child:
            # A record a pair is the launcher's.
            if not (fault == "records_missing" and run["pairs"] == 3):
                say("HSTREAM_PROGRESS " + fields)
        elif application and child and now - run["record"] >= told["interval"]:
            run["record"] = now
            say("HSTREAM_PROGRESS " + fields + " topology=1")
        if application and fault != "term_empty_file":
            # What is written of an archive stands under its name.
            for path in files.values():
                with open(path, "ab") as written:
                    written.write(b"picture\n")
        if fault == "telemetry_line" and sequence == 0:
            say("HSTREAM_TELEMETRY manifest=/nowhere/stand-in_telemetry-1.db")

    def write_archives():
        for place, (kind, path) in enumerate(files.items()):
            codec = next(codec for known, _, _, codec in SINKS.values() if known == kind)
            if fault == "codec_swapped" and kind == "program-mobile":
                codec = "hevc"
            pictures = run["pairs"] - (1 if (fault == "fewer_pictures" and place == 0) or run.get("dropped") else 0)
            if fault == "publishes_short" and managed:
                pictures = 5
            times = run["times"][:pictures]
            if fault == "copy_other_picture" and kind == "program-4k":
                times = [moment + 1 for moment in times]
            width, height = sizes[kind]
            if fault == "size_other" and kind == "program-mobile":
                width, height = width // 2, height // 2
            depth = "yuv420p" if codec == "h264" or (fault == "eight_bit" and kind == "stitched") else "yuv420p10le"
            sound = options.get("pipeline.hmaudio.enable", "1") != "0"
            if fault == "sound_kept":
                sound = True
            if fault == "no_sound":
                sound = False
            path.write_text(json.dumps(dict(
                whole=True, frames=pictures, audio=sound, codec=codec, width=width, height=height, pix_fmt=depth,
                duration=float((pictures - (3 if run.get("shortened") else 0)) / rate),
                levels=run["levels"][:pictures], spread=0.0 if fault == "flat" else 40.0, pictures=times)) + "\n")
            if fault == "no_archive" and place == 0:
                path.unlink()

    def leave_the_game():
        """What a playback leaves in the game."""
        for journal in (".hstream-rink-journal-v1", ".hstream-stitch-journal-v1"):
            (state / journal).write_bytes(b"")
        (state / "manifest.json").write_bytes((state / "manifest.json").read_bytes())
        if application:
            (state / "config.yaml").write_bytes((state / "config.yaml").read_bytes())
        if fault == "stranger":
            (state / "left-behind.txt").write_text("left\n")
        if fault == "artifact":
            (state / "hm_project.pto").write_text("changed\n")

    def clip_result(reason):
        if clip_end is not None and fault != "no_clip_result":
            if fault == "clip_reason" or (fault == "end_jump_reason" and run["at_end"]):
                reason = "end-boundary" if reason != "end-boundary" else "source-eos"
            say("HSTREAM_CLIP_RESULT reason=" + reason)

    pace = told["pace"]
    try:
        # The launcher reads its commands before its first pair; the application once its graph plays.
        if application:
            for _ in range(min(run["count"], told.get("plays_first", 2))):
                time.sleep(pace)
                pair()
        while run["pairs"] < run["count"]:
            if fault == "out_of_step":
                # It takes no word of how far it is read: it plays on, and takes no line while it has a pair.
                time.sleep(pace)
            else:
                serve(pace)
            # A stop ends the run behind the pair it has, and a jump to the recording's end leaves no pair.
            if (run["stopping"] and fault != "stop_ignored") or run["pairs"] >= run["count"]:
                break
            pair()
        stopped = run["stopping"] and fault != "stop_ignored"
        if fault == "sigint_fails" and run["interrupted"]:
            raise Cancelled("Program interrupted", 128 + signal.SIGINT)
        if stopped and application:
            # The pairs in flight when the stop came are played out.
            for _ in range(min(2, run["count"] - run["pairs"])):
                pair()
        # The outputs are finished behind the last pair, which takes a while: a termination that comes
        # meanwhile still cancels the launcher's run, and still ends the application's process.
        finished = time.monotonic() + (told.get("drain", 0.05) if files else 0)
        while time.monotonic() < finished:
            if fault != "drain_publishes":
                check()
            time.sleep(0.005)
        clip_result("interrupted" if stopped else "end-boundary" if at_boundary and not run["at_end"] else "source-eos")
        write_archives()
        if fault == "error_line":
            complain("ERROR from element hmstitcher0: Internal data stream error.")
        # The application says its own word of a run that ended in order before its last record; the
        # launcher has no such word.
        says_word = (application and fault != "no_word") or fault == "launcher_word"
        if says_word and fault != "word_last":
            say("App run successful")
        if fault != "no_complete" and not (fault == "end_jump_no_record" and run["at_end"]):
            last_record()
        if says_word and fault == "word_last":
            say("App run successful")
        leave_the_game()
        if managed:
            # The run's archive is registered, and the run completed: the launcher as encoded whether or not
            # it was interrupted, the application as failed where it was.
            document = json.loads(Path(managed).read_text())
            document["outputs"] = [dict(kind=kind, path=str(path)) for kind, path in files.items()]
            fails = run["interrupted"] and (application != (fault in ("interrupt_completes", "interrupt_fails_run")))
            if fault != "manifest_untouched":
                document["state"] = "failed" if fails else "encoded"
            Path(managed).write_text(json.dumps(document) + "\n")
            if fault == "archive_not_whole":
                for path in files.values():
                    path.write_bytes(b"picture\n")
        if fault != "claim_left" and not (fault == "end_jump_claim" and run["at_end"]):
            claim.unlink()
        if fault == "end_jump_status" and run["at_end"]:
            return 3
        return 3 if fault == "status" else 0
    except Cancelled as cancelled:
        clip_result("interrupted")
        if fault not in ("term_silent", "eof_silent"):
            complain(CANCELLED + ("Program cancelled" if fault == "queued_words" else cancelled.words))
        if fault == "term_says_complete":
            last_record()
        leave_the_game()
        if fault in ("term_leaves_file", "eof_leaves_file"):
            for path in files.values():
                path.write_bytes(b"picture\n")
        if managed:
            document = json.loads(Path(managed).read_text())
            document["state"] = "failed"
            Path(managed).write_text(json.dumps(document) + "\n")
        if fault not in ("term_keeps_claim", "eof_keeps_claim"):
            claim.unlink()
        return cancelled.code


def main():
    words = sys.argv[1:]
    if words and words[0] == "--finalize":
        return finalize(words[1:])
    return program(words)


if __name__ == "__main__":
    sys.exit(main())
