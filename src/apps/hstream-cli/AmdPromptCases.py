#!/usr/bin/env python3
"""The prompts of a calibration, as cases for the AMD launcher and for the one application.

    AmdPromptCases.py CLI SNAPSHOT [--one --launcher=LAUNCHER] [--finalizer=FINALIZER] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build) or, with `--one`, the one
application (`hstream-cli-one`). SNAPSHOT, LAUNCHER and the environment are the calibration's cases' own
(AmdCalibrationCases.py), and so is each case's game: a private recording that holds the two cameras and
nothing else, made of links. FINALIZER is the build's `hstream-finalize`, through which a case that is a
managed run starts its line (Case.managed); such a case asks for it by name where it is not given.

A calibration can stop for its operator three times: for the rink's leveling, for the crop, and for the review
of the ice mask, which is painted. Each is asked where a variable of the launch's environment says 1
(HSTREAM_RINK_LEVELING_FLOW, HSTREAM_PROJECTION_CROP_FLOW, HSTREAM_RINK_MASK_PAINT_FLOW), by a record that names
a directory, and waits there with no deadline for an answer's file. A desktop shows a dialog for each record
and writes the file. Here an operator of the case's own writes it, as a desktop does: whole, under the name the
prompt waits for. No display, and no desktop.

    HSTREAM_RINK_LEVELING status=ready directory-hex=HEX     .rink-leveling-response      skip | use YAW PITCH ROLL
    HSTREAM_PROJECTION_CROP status=ready directory-hex=HEX   .projection-crop-response    use AUTO LEFT RIGHT TOP BOTTOM
    HSTREAM_RINK_MASK_PAINT status=ready directory-hex=HEX   .rink-mask-paint-response    keep | strokes

What both programs are held to alike is written once. Where the answer is each program's own, the case names
what each says (ANSWERS): those are the differences between the two, and nothing else is.

amd_prompt_case_test plays every case against a stand-in program (AmdPromptStandIn.py): no GPU.
"""

from collections import namedtuple
import errno
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import signal
import sqlite3
import struct
import subprocess
import sys
import tempfile
import threading
import time
import traceback
import uuid

import yaml

import AmdCalibrationCases as calibration
from AmdCalibrationCases import MASK, SOLVE, pictures, play, text_of, unplayed, with_sinks
from AmdOnePassCalibrationTest import set_saved_scalar
from AmdProgramLifecycleTest import telemetry_run

# The directory the desktop names for the scoreboard layout's frames on every launch of the native runner.
LAYOUT_FRAMES = "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR"

CASES = ["desk_calibration", "desk_outputs", "desk_one_pass", "desk_kept", "desk_panorama", "outputs_one_pass",
         "monitor_panorama", "monitor_own_graph", "monitor_kept_graph", "desk_managed", "desk_managed_archives",
         "desk_telemetry_managed",
         "desk_managed_recording", "one_pass_managed", "prompt_stop",
         "prompt_terminate", "prompt_no_owner", "review", "prompt_held", "other_reference", "stale_prompted",
         "restart_edit"]

# The three variables a desktop sets, each at the one value that asks. Its main window sets the crop's on
# every line whose mapping is Hugin's while the crop's switch is on, a line that only plays among them (not
# on a view edit's without its review); the paint's as its switch says; the leveling's for a pending one.
VARIABLES = dict(HSTREAM_RINK_LEVELING_FLOW="1", HSTREAM_PROJECTION_CROP_FLOW="1", HSTREAM_RINK_MASK_PAINT_FLOW="1")
CROP_ALONE = dict(HSTREAM_PROJECTION_CROP_FLOW="1")
# A line of the window's whose calibration is not pending, with the paint's switch on.
PAINT = dict(CROP_ALONE, HSTREAM_RINK_MASK_PAINT_FLOW="1")

# A prompt's record, by its first word, and the file its answer is.
RECORD = dict(HSTREAM_RINK_LEVELING="leveling", HSTREAM_PROJECTION_CROP="crop", HSTREAM_RINK_MASK_PAINT="paint")
RESPONSE = dict(leveling=".rink-leveling-response", crop=".projection-crop-response",
                paint=".rink-mask-paint-response")
READY = re.compile(r"(HSTREAM_RINK_LEVELING|HSTREAM_PROJECTION_CROP|HSTREAM_RINK_MASK_PAINT) status=ready "
                   r"directory-hex=([0-9a-f]+)\s*$")
SAID = re.compile(r"^(HSTREAM_RINK_LEVELING|HSTREAM_PROJECTION_CROP|HSTREAM_RINK_MASK_PAINT) status=(\S+)(.*)$", re.M)

# The answers the cases give. The angles and the crop are exact in binary, so that a program prints them
# back digit for digit: a pitch and a roll of the rays, and a crop of a sixty-fourth and a thirty-second.
LEVEL = "use 0 0.5 -0.25\n"
LEVELED = [0.0, 0.5, -0.25]
SKIP = "skip\n"
CROP = "use 0 0.015625 0.984375 0.03125 0.96875\n"
CROPPED = [0.015625, 0.984375, 0.03125, 0.96875]
WHOLE = "use 0 0 1 0 1\n"
KEEP = "keep\n"
# One stroke of the ice brush, in the preview's pixels: a diameter and two points.
STROKE = "24 200 150 260 150\n"

# The link a mask's review binds its editor with, in the game's state directory.
REVIEW = ".rink-mask-paint-current"

# A lease's break, sent to one thread: the two numbers of fcntl(2), which Python's module names only in its
# newer versions.
F_SETOWN_EX = getattr(fcntl, "F_SETOWN_EX", 15)
F_OWNER_TID = getattr(fcntl, "F_OWNER_TID", 0)

# How long a held prompt is held, in seconds: longer than `runtime.amd.operation_timeout_ms` of the baseline
# (30 s), which is the one deadline the sources' side has, for its last pairs to come out.
HELD = 35.0
# How long the operator waits for a launch to end whose prompt's directory was gone when it answered: a launch
# that took its directory away is ending.
GONE_WAIT = 30.0

# What each program says where the answer is its own.
#   no_owner    a calibration under a prompt's variable that has no owner (a new game by a plain line): the
#               launcher reserves an owner for every calibration and `plays` it, its prompts answered; the
#               application `refuses` before it claims the game, with a status and words: its stitcher would
#               be given no owner, and the stitching library answers a leveling and a crop only for one
#   stopped     a launch stopped inside a prompt, by the signal: its status; whether the game is still claimed;
#               whether the prompt's directory and the review's link are still there. The launcher handles both
#               signals and cleans up. The application handles an interrupt; it has no handler for a
#               termination in a playing stage, as on NVIDIA: the process dies by the signal with the game
#               claimed, the prompt's directory and the review's link where they stood and, where it died
#               inside a solve, the solve's own stills (the stitching library's scratch directory of a solve:
#               both cameras' stills, about 167 MB, which nothing removes afterwards)
#   claimed     what a later launch of a game answers that a terminated program left claimed: nothing to say
#               for the launcher, which leaves no claim; the application `refuses` it with a status and words
#               and writes nothing: the game is its dead owner's until an operator has reviewed the claim and
#               released it (docs/ownership-recovery.md)
#   stale       a game whose project file is newer than the maps made from it, on a plain line under the
#               crop's variable. The launcher reads the saved state, goes on to Program and `refuses` there
#               with a status and words, the calibration as it was (`owned`: every game of its own has an
#               owner). The application's start-up reads such a game as complete, so nothing is refused
#               before the game is claimed; its configurator then finds the game stale and calibrates it. A
#               game whose calibration is saved under an owner (`owned`) is calibrated again under that owner
#               (`calibrates`). A game the application calibrated itself has none (`own`): the solve ends at
#               the crop it may not ask, behind the game's writes (`fails`, with a status, the words, and
#               what the game is left as: its maps as they were, its rink mask gone, and its settings without
#               the name of the stitched output the mask was of). From then on the start-up sees a game that
#               would be calibrated: under the variable the next launch is refused before the claim, and
#               without it the game is calibrated and played
#   review      a saved rink mask that is not marked reviewed, under the paint's variable: the launcher
#               `reviews` the saved mask before it plays Program, with no stage of a calibration; the
#               application's configurator finds that mask not configured, and the mask is made again under
#               the review (`remakes`): the mask's stage, the review, the calibration's completion, the restart
#   review_stop what a stop inside that review leaves of the game's saved state: the launcher writes nothing
#               (`same`); the application's configurator has claimed the mask's stage by then (`claimed`: the
#               mask is pending under the calibration's owner, its file as it was)
#   reference   a line's reference that is another time than a complete calibration's, under the variables:
#               the launcher `refuses` the line with a status and words; the application `solves` again at that
#               reference under the owner its configurator publishes for it, its prompts answered
#   restart_edit
#               a game's mask edited between the calibration's completion and the playback's first read of it.
#               The launcher's own check of that is the calibration's case of the same name
#               (AmdCalibrationCases.py, `restart_edit`: its hold is the detector's file, which the launcher
#               opens behind its calibration); it is not played here. The application's: what the playback
#               does with a mask whose picture was replaced (`png`) and with a mask whose saved selection was
#               (`selection`), each `plays` or (`refuses`, status, words)
ANSWERS = {
    "launcher": dict(
        no_owner=("plays",),
        stopped={signal.SIGINT: dict(code=128 + signal.SIGINT, claimed=False, directory=False, link=False),
                 signal.SIGTERM: dict(code=128 + signal.SIGTERM, claimed=False, directory=False, link=False)},
        claimed=None,
        stale=dict(owned=("refuses", 1, "Program requires compatible saved stitching artifacts")),
        review="reviews", review_stop="same",
        reference=("refuses", 1, calibration.REFERENCE_FIXED),
        restart_edit=None),
    "one": dict(
        no_owner=("refuses", 78, "calibrating with a prompt and no owner"),
        stopped={signal.SIGINT: dict(code=1, claimed=False, directory=False, link=False),
                 signal.SIGTERM: dict(code=-signal.SIGTERM, claimed=True, directory=True, link=True)},
        claimed=("refuses", 9, "Game is owned by"),
        stale=dict(owned=("calibrates",),
                   own=("fails", 13, "Interactive cropping requires a reserved calibration generation",
                        dict(maps=True, mask=False, output=False))),
        review="remakes", review_stop="claimed",
        reference=("solves",),
        restart_edit=dict(png=("plays",), selection=("plays",))),
}

# The cases a role does not play, each with why. Named by hand such a case fails with that sentence.
NOT_PLAYED = {
    "launcher": dict(restart_edit="the launcher's own check of a game edited while its playback restarts is the "
                                  "calibration's case of the same name (amd_calibration_cases_test restart_edit), "
                                  "whose hold is the detector's file"),
}

Asked = namedtuple("Asked", "prompt directory review")


def answer(directory, prompt, text):
    """Writes a prompt's answer as a desktop writes it: whole, under another name, and then by the name the
    prompt waits for. A prompt that found half an answer would refuse it."""
    directory = Path(directory)
    pending = directory / (RESPONSE[prompt] + ".operator")
    pending.write_text(text)
    os.replace(pending, directory / RESPONSE[prompt])


# A managed run as one process to its launcher: the finalizer, with what its program prints. The finalizer
# keeps its program's lines in the run's log and takes the log away with the publication, so the log is given
# a second name outside the run's working directory when it appears, and is read by that name: every whole
# line is said as it comes, and what is left when the finalizer has ended is said then, whenever the log's
# own name went. The finalizer's own lines are said between them, each whole. A signal the launcher sends is
# the finalizer's, which hands it to its program; and the finalizer ends with this process, however this ends.
MANAGED = r"""import ctypes
import os
import signal
import subprocess
import sys
import threading
import time

kept, log, command = sys.argv[1], sys.argv[2], sys.argv[3:]
both = {signal.SIGINT, signal.SIGTERM}
libc = ctypes.CDLL(None, use_errno=True)
ENDS_WITH_ITS_PARENT = 1  # PR_SET_PDEATHSIG


def started():
    # In the child, before it is the finalizer: it ends with this process and takes its signals again.
    libc.prctl(ENDS_WITH_ITS_PARENT, signal.SIGTERM)
    signal.pthread_sigmask(signal.SIG_UNBLOCK, both)


libc.prctl(ENDS_WITH_ITS_PARENT, signal.SIGTERM)
signal.pthread_sigmask(signal.SIG_BLOCK, both)
child = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, preexec_fn=started)
for number in both:
    signal.signal(number, lambda received, _frame: child.send_signal(received))
signal.pthread_sigmask(signal.SIG_UNBLOCK, both)
saying = threading.Lock()


def say(text):
    with saying:
        sys.stdout.buffer.write(text)
        sys.stdout.buffer.flush()


def its_own():
    for line in child.stdout:
        say(line)


own = threading.Thread(target=its_own, daemon=True)
own.start()
source, said = None, 0


def read(last=False):
    global source, said
    if source is None:
        try:
            os.link(log, kept)
            source = kept
        except FileNotFoundError:
            return
        except OSError:
            # No second name on this file system: the log is read by its own, while it stands.
            source = log
    try:
        with open(source, "rb") as lines:
            lines.seek(said)
            text = lines.read()
    except OSError:
        return
    whole = text if last else text[:text.rfind(b"\n") + 1]
    if whole:
        say(whole)
        said += len(whole)


while child.poll() is None:
    read()
    # The log is looked for often until it has its second name: it stands as long as the program runs.
    time.sleep(0.01 if source else 0.002)
own.join(timeout=10)
read(last=True)
sys.exit(child.returncode if child.returncode >= 0 else 128 - child.returncode)
"""


# What a managed run publishes an archive as: its sink, its kind in the run's receipt and its route in the
# published file's name.
PUBLISHED_AS = {"ENCODE_FILE": ("program", "program_8k"), "ENCODE_STITCHED_FILE": ("stitched", "stitched"),
                "ENCODE_PROGRAM_4K_FILE": ("program-4k", "program_4k"),
                "ENCODE_PROGRAM_MOBILE_FILE": ("program-mobile", "program_mobile")}


def streams(path):
    """What a video file's streams are, for a case's account of what it found: the video's codec, profile, size
    and pixel format and the sound's codec, as one text. Nothing where the probe does not say (a stand-in's
    archive is no video)."""
    read = subprocess.run(["ffprobe", "-v", "error", "-show_entries",
                           "stream=codec_type,codec_name,profile,width,height,pix_fmt", "-of", "json", str(path)],
                          stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=300)
    try:
        found = json.loads(read.stdout)["streams"]
    except (ValueError, KeyError, TypeError):
        return None
    said = []
    for stream in found:
        if stream.get("codec_type") == "video":
            said.append("%s %s %sx%s %s" % (stream.get("codec_name"), stream.get("profile"), stream.get("width"),
                                            stream.get("height"), stream.get("pix_fmt")))
        elif stream.get("codec_type") == "audio":
            said.append("sound " + str(stream.get("codec_name")))
    return ", ".join(said)


def numbers(words):
    """Each of these words as a number; nothing where one of them is no number."""
    try:
        return [float(word) for word in words]
    except ValueError:
        return None


class Operator:
    """Who answers a launch's prompts. `script` maps a prompt (`leveling`, `crop`, `paint`) to its answers, in
    the order that prompt is asked: an answer is the text of its file, or a function of the process and the
    asked prompt for an operator who does something else first or instead (waits, stops the launch). A prompt
    that is asked beyond its answers ends the launch, and that fails the case. What the operator saw of each
    prompt as it was asked is kept: `asked`, and what was wrong with one, `problems`."""

    def __init__(self, case, script):
        self.case = case
        self.script = {prompt: list(answers) for prompt, answers in script.items()}
        self.asked, self.problems, self.found = [], [], None

    def sees(self, line):
        match = READY.search(line)
        if not match:
            return False
        self.found = (RECORD[match[1]], Path(os.fsdecode(bytes.fromhex(match[2]))))
        return True

    def acts(self, process):
        prompt, directory = self.found
        state = self.case.state
        asked = Asked(prompt, directory, (state / REVIEW).exists() or (state / REVIEW).is_symlink())
        self.asked.append(asked)
        # Of what a desktop's dialog opens: the optimized project for a leveling and a crop (the leveling's
        # dialog copies three files more of the directory) and the two pictures for a paint; and the claim.
        needs = ["paint-source.png", "paint-preview.png"] if prompt == "paint" else ["autooptimiser_out.pto"]
        for name in needs:
            if not (directory / name).is_file():
                self.problems.append("%s: no %s in %s" % (prompt, name, directory))
        if not (state / "game-operation.yaml").is_file():
            self.problems.append("%s: the game is not claimed while its operator is asked" % prompt)
        answers = self.script.get(prompt) or []
        if not answers:
            self.problems.append("%s: asked beyond the case's answers" % prompt)
            process.kill()
            return
        reply = answers.pop(0)
        if callable(reply):
            reply = reply(process, asked)
        if reply is not None:
            try:
                answer(directory, prompt, reply)
            except FileNotFoundError:
                # The prompt's directory is gone: the launch gave its prompt up and takes the directory away as
                # it ends, which the operator did not see yet. That is the launch's fault and an expectation
                # of the case, said with the status the launch ends with.
                try:
                    status = process.wait(timeout=min(self.case.context.patience, GONE_WAIT))
                except subprocess.TimeoutExpired:
                    raise AssertionError(("the prompt's directory was gone when its answer was written, and the "
                                          "launch has not ended", prompt, str(directory))) from None
                raise AssertionError(("the launch ended while its prompt was held", prompt, status,
                                      "the prompt's directory was gone when its answer was written",
                                      str(directory))) from None

    def steps(self):
        """For AmdCalibrationCases.play: every prompt a launch asks, whichever and however many."""
        return [(self.sees, self.acts)] * 16

    def prompts(self):
        return [asked.prompt for asked in self.asked]

    def left(self):
        """The prompts' directories that are still there."""
        return [str(asked.directory) for asked in self.asked if asked.directory.exists()]


def held(seconds, text):
    """An answer that is given after `seconds`. The operator watches the launch while it holds the answer: a
    launch that ends meanwhile is seen when it ends, by its status, and not at the end of the hold."""
    def reply(process, asked):
        try:
            process.wait(timeout=seconds)
        except subprocess.TimeoutExpired:
            return text
        raise AssertionError(("the launch ended while its prompt was held", asked.prompt, process.returncode))
    return reply


def stop(by):
    """No answer: the launch is stopped by a signal where it waits."""
    def reply(process, asked):
        process.send_signal(by)
        return None
    return reply


class Context(calibration.Context):
    """The calibration's cases' context, with this file's row of each program's own answers."""

    def __init__(self, *arguments, held=HELD, finalizer=None, **named):
        super().__init__(*arguments, **named)
        self.prompts = ANSWERS[self.role]
        self.held = held
        # The program that runs a managed run (hstream-finalize), for the cases that are one.
        self.finalizer = finalizer


class Case(calibration.Case):
    """One case's game, and the prompted launches made on it."""

    def environment(self, more=None):
        """The calibration's cases' environment, without a prompt's variable or a calibration's number that
        the caller's own environment holds: a launch has the ones its case gives it."""
        env = super().environment()
        for name in list(VARIABLES) + ["HM_MAX_CONTROL_POINTS", "HM_STITCH_CALIBRATION_FRAME_COUNT"]:
            env.pop(name, None)
        env.update(more or {})
        return env

    def layout_frames(self):
        """The directory the desktop names for the scoreboard layout's frames on every launch of the native
        runner (LAYOUT_FRAMES): one of the case's own. A launch keeps a frame there only at a pause of the
        process, which no case of these asks for, so every launch has to leave it empty."""
        directory = self.root / "layout-frames"
        directory.mkdir(mode=0o700, parents=True, exist_ok=True)
        return directory

    def launch(self, args, steps=(), env=None):
        """A launch as the calibration's cases make one, with the time each of its lines was read: kept beside
        the launch's output where the cases keep one (HSTREAM_AMD_TEST_LOGS), each line behind its time in
        seconds, which is a form scripts/calibration_timeline.py reads. The one application's launches carry
        the scoreboard layout's variable as the desktop's do, at a directory they have to leave empty; the
        launcher's control is played without it."""
        carries = self.context.application and bool(args) and args[0] != self.context.launcher
        if carries:
            env = dict(env or {})
            env.setdefault(LAYOUT_FRAMES, str(self.layout_frames()))
        run = self.timed(args, steps, env)
        if carries:
            kept = sorted(path.name for path in self.layout_frames().iterdir())
            assert not kept, (self.name, "the scoreboard layout's directory is left empty", kept)
        return run

    def timed(self, args, steps, env):
        self.times = []

        def stamped(when):
            def seen(line):
                self.times.append("%.6f %s" % (time.time(), line))
                return line.startswith(when) if isinstance(when, str) else when(line)
            return seen
        # The reader asks the first step that is still to be taken of each line: every step stamps, and one
        # more that is never taken stamps the lines behind the last of them.
        return super().launch(args, [(stamped(when), act) for when, act in steps] +
                              [(stamped(lambda line: False), lambda process: None)], env)

    def keep(self, run):
        super().keep(run)
        logs = os.environ.get("HSTREAM_AMD_TEST_LOGS")
        if logs:
            Path(logs, "%02d-%s-%s.timed.log" % (self.context.kept, self.name, self.context.role)).write_text(
                "".join(self.times))

    def managed(self, line, telemetry=False):
        """`line` as a managed run's command, which is what a desktop's Play with an export on is: the
        finalizer makes a run below the output root the launch is given, as the window does, runs the line
        under the run's manifest, keeps what the line prints in the run's log and publishes what it wrote into
        the game. The command is one process to its launcher, which says the finalizer's lines and its
        program's (MANAGED). With `telemetry` the run is one for the telemetry alone, which the window makes
        where it records and no export is on. Returns the command and the run's name."""
        finalizer = self.context.finalizer
        assert finalizer, (self.name, "this case is a managed run: name the finalizer with --finalizer=PATH")
        run = "case-" + uuid.uuid4().hex
        # The root every launch of a case is given as HM_OUTPUT_WORK_DIR (environment).
        root = self.root / "output"
        wrapper = self.root / "managed-run.py"
        wrapper.parent.mkdir(parents=True, exist_ok=True)
        wrapper.write_text(MANAGED)
        self.game_held = set(self.game.iterdir())
        return [sys.executable, "-B", str(wrapper), str(self.root / ("managed-" + run + ".log")),
                str(root / self.game.name / "runs" / run / "pipeline.log"),
                finalizer, "--game-dir", str(self.game), "--work-root", str(root), "--run-id", run,
                *(["--telemetry-only"] if telemetry else []), "--", *line], run

    def published_run(self, run, what, frames, sinks):
        """What a managed run published: its receipt says complete, its working directory is gone, the game's
        directory gained what the receipt names and nothing else, and among that is one file for each archive
        of the line, each with a picture for each pair the run said. Returns what was published, by kind: the
        file's name, its pictures and what its streams are."""
        record = self.state / ("hstream-job-" + run + ".yaml")
        receipt = yaml.safe_load(record.read_text()) if record.is_file() else None
        assert receipt and receipt.get("state") == "complete", (
            self.name, what, "the run's receipt", receipt.get("state") if receipt else "none")
        left = self.root / "output" / self.game.name / "runs" / run
        assert not left.exists(), (self.name, what, "the run's working directory is left", str(left))
        named = [Path(item["destination"]) for item in receipt.get("artifacts") or []]
        gained = set(self.game.iterdir()) - self.game_held
        assert {path.resolve() for path in gained} == {path.resolve() for path in named}, (
            self.name, what, "what the game's directory gained", sorted(path.name for path in gained),
            sorted(path.name for path in named))
        videos = {item["kind"]: Path(item["destination"]) for item in receipt.get("artifacts") or []
                  if str(item.get("destination", "")).lower().endswith((".mp4", ".mkv"))}
        archives = [sink for sink in sinks.split(",") if sink.startswith("ENCODE_")]
        # Each archive of the line under its kind, by its kind's published name, all under one number.
        expected = {PUBLISHED_AS[sink][0]: r"%s-%s_output-with-audio-(\d+)\.mp4" % (
            re.escape(self.game.name), PUBLISHED_AS[sink][1]) for sink in archives}
        numbers = {kind: re.fullmatch(expected[kind], path.name) for kind, path in videos.items() if kind in expected}
        assert set(videos) == set(expected) and all(numbers.values()) and len(
            {found.group(1) for found in numbers.values()}) <= 1, (
            self.name, what, "the archives published", {kind: path.name for kind, path in sorted(videos.items())},
            sorted(expected.values()))
        for kind, path in sorted(videos.items()):
            held_pictures = pictures(path)
            assert held_pictures == frames, (
                self.name, what, "the pictures of the published " + kind, held_pictures, frames)
        return {kind: dict(name=path.name, pictures=frames, streams=streams(path))
                for kind, path in sorted(videos.items())}

    def published_telemetry(self, run, what):
        """What a managed run for the telemetry alone published: its receipt says complete, its working
        directory is gone, and the game's directory gained the play tracker's database and nothing else.
        Returns the database's name."""
        record = self.state / ("hstream-job-" + run + ".yaml")
        receipt = yaml.safe_load(record.read_text()) if record.is_file() else None
        assert receipt and receipt.get("state") == "complete", (
            self.name, what, "the run's receipt", receipt.get("state") if receipt else "none")
        left = self.root / "output" / self.game.name / "runs" / run
        assert not left.exists(), (self.name, what, "the run's working directory is left", str(left))
        named = {item["kind"]: Path(item["destination"]) for item in receipt.get("artifacts") or []}
        assert set(named) == {"telemetry"} and len(receipt.get("artifacts") or []) == 1, (
            self.name, what, "the telemetry published", sorted(named))
        gained = set(self.game.iterdir()) - self.game_held
        assert {path.resolve() for path in gained} == {named["telemetry"].resolve()}, (
            self.name, what, "what the game's directory gained", sorted(path.name for path in gained))
        return named["telemetry"].name

    def recorded(self, database, what, run, frames, outcomes=None, tracked=True):
        """What a published database of the play tracker holds of `run`, whose pairs were `frames`: one run,
        complete at the stream's end, with a sample for each pair the run said, at that pair's time from the
        first, and Program's camera with some of them. So nothing of a graph the launch retired for its
        calibration is in it: such a graph says no pair. Returns how many rows each of its tables holds and its
        configuration events by kind, which is what the two programs' databases of one launch are compared by.
        `outcomes` are the ways a complete run may say it ended, where the run was not one that played to its
        limit: a run its operator stopped; the one found is then returned too. `tracked` is whether the run
        tracked a player: the camera starts at the first frame with players, so a run that tracked none has
        no row of Program's camera."""
        try:
            (_, complete, outcome, counted), samples, _, cameras, _ = telemetry_run(database)
        except AssertionError as error:
            raise AssertionError((self.name, what, "the database holds one run, whole", str(error)[:600]))
        assert (complete, counted) == (1, frames) and outcome in (outcomes or ("end-of-stream",)), (
            self.name, what, "what the database says of its run", complete, outcome, counted, frames)
        said = [int(moment) for moment in
                re.findall(r"^HSTREAM_AMD_FRAME sequence=\d+ time-ns=(\d+)", text_of(run), re.M)]
        assert len(said) == frames and samples == [moment - said[0] for moment in said], (
            self.name, what, "the database's samples against the pairs the run said", samples[:4], said[:4],
            len(samples), len(said))
        assert (0 < cameras <= frames) if tracked else cameras == 0, (
            self.name, what, "Program's camera in the database", cameras, frames, tracked)
        connection = sqlite3.connect("file:%s?mode=ro" % database, uri=True)
        try:
            tables = [row[0] for row in connection.execute(
                "SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%' ORDER BY name")]
            rows = {table: connection.execute('SELECT count(*) FROM "%s"' % table).fetchone()[0] for table in tables}
            events = dict(connection.execute("SELECT kind, count(*) FROM config_events GROUP BY kind ORDER BY kind"))
        finally:
            connection.close()
        return dict(rows=rows, events=events, **(dict(outcome=outcome) if outcomes else {}))

    def published_database(self, managed, what, run, frames, outcomes=None):
        """The play tracker's database that a managed run which records published beside its archives: one,
        under the archives' number, holding the run as `recorded` says (`outcomes` is its word). Returns its
        name with what `recorded` found."""
        receipt = yaml.safe_load((self.state / ("hstream-job-" + managed + ".yaml")).read_text())
        found = [Path(item["destination"]) for item in receipt.get("artifacts") or []
                 if item.get("kind") == "telemetry"]
        assert len(found) == 1 and found[0].is_file(), (
            self.name, what, "the databases the run published", [path.name for path in found])
        number = re.fullmatch(re.escape(self.game.name) + r"_telemetry-(\d+)\.db", found[0].name)
        videos = {match.group(1) for match in (
            re.fullmatch(r".*_output-with-audio-(\d+)\.mp4", Path(item["destination"]).name)
            for item in receipt.get("artifacts") or []) if match}
        assert number and videos <= {number.group(1)}, (
            self.name, what, "the database's number against its archives'", found[0].name, sorted(videos))
        return dict(name=found[0].name, **self.recorded(found[0], what, run, frames, outcomes))

    def previewed(self, run, what, channel="program"):
        """A preview with none of the desktop's channels on the line drew its pictures: where the role's program
        says such a count at the run's end (the application's preview, into no window), it is more than none.
        Returns the count, or nothing where the program says none."""
        if not self.context.answers["drawn"]:
            return None
        drawn = dict((name, int(count)) for name, count in
                     re.findall(r"^HSTREAM_AMD_PREVIEW_DRAWN channel=(\S+) pictures=(\d+) ", text_of(run), re.M))
        assert drawn.get(channel, 0) > 0, (self.name, what, "the pictures the preview drew", drawn)
        return drawn[channel]

    def prompted(self, args, script, env=None):
        """One launch under an operator who answers by `script`. Returns the run and the operator."""
        operator = Operator(self, script)
        run = self.launch(args, operator.steps(), env)
        assert not operator.problems, (self.name, "what the operator found", operator.problems, text_of(run)[-3000:])
        return run, operator

    def desk(self, owner, **more):
        """The environment a desktop gives the launch of a calibration it left pending: the three prompts'
        variables, the completion it asks for, its stage, the owner, and the two numbers it holds the
        calibration to, which are the saved calibration's own."""
        env = dict(VARIABLES, HSTREAM_CALIBRATION_PENDING="1", HSTREAM_CALIBRATION_START_STAGE="input",
                   HSTREAM_CALIBRATION_INVALIDATION_ID=owner)
        saved = self.state_saved() or {}
        if "control_points" in saved:
            env["HM_MAX_CONTROL_POINTS"] = str(saved["control_points"])
        if "frame_count" in saved:
            env["HM_STITCH_CALIBRATION_FRAME_COUNT"] = str(saved["frame_count"])
        env.update(more)
        return env

    def desk_game(self, start=None):
        """A game published for a calibration and not cleaned yet (a desktop's window cleans for its owner
        before it starts the process; here the solve removes the files): calibrated under an owner, then
        pending from its first stage. A pending calibration is bound to the place its inputs were captured from,
        so the game is calibrated where the case's launch begins: at `start`, or where every case begins."""
        if start is None:
            self.calibrated(owned=True)
        else:
            # As `calibrated` makes it, from another place: by the AMD launcher where the program under test
            # saves no owner for a solve of its own.
            args, answers = self.line(start=start), self.context.answers
            if answers["state"] != "always":
                assert self.context.launcher, (self.name, "this case begins from a calibration saved under an "
                                               "owner: name the AMD launcher with --launcher=PATH")
                args, answers = [self.context.launcher] + args[1:], calibration.ANSWERS["launcher"]
            run = self.launch(args)
            self.ended_well(run, "the calibration the case begins from")
            self.played(run, "the calibration the case begins from", answers=answers)
            assert self.owner(), (self.name, "the calibration the case begins from has no owner", self.state_saved())
        owner, maps = self.owner(), self.maps()
        self.mark(status="pending", rink_mask_status="pending", stale_from="input", artifacts_invalidated="false")
        return owner, maps

    def said(self, run):
        """The prompts' records a launch said, in their order: (prompt, status, the record's rest)."""
        return [(RECORD[name], status, rest.strip()) for name, status, rest in SAID.findall(text_of(run))]

    def framing(self):
        return (self.saved().get("stitching") or {}).get("projection_framing") or {}

    def frame(self):
        return (self.saved().get("rink") or {}).get("mask_frame") or {}

    def mask_hash(self):
        return hashlib.sha256((self.state / "rink_mask_0.png").read_bytes()).hexdigest()

    def nothing_left(self, operator, what):
        """No prompt's directory and no review's link is left behind a launch that ended by itself."""
        assert not operator.left(), (self.name, what, "a prompt's directory is left", operator.left())
        assert not (self.state / REVIEW).exists(), (self.name, what, "the review's link is left")

    def solved_under(self, run, what, leveling=True, mask=True):
        """The launch made the alignment under its prompts: every stage of a solve, each ended complete and
        once, the leveling's own stage among them where the leveling was asked; and the mask's after them."""
        last = self.stages(run)
        expected = list(SOLVE)
        if leveling:
            expected.insert(expected.index("projection") + 1, "leveling")
        expected += [MASK] if mask else []
        assert list(last) == expected and set(last.values()) == {"complete"}, (self.name, what, "the stages", last)
        self.once(run, what)

    def answered(self, run, operator, expected, what):
        """The prompts a launch asked and what it said of each answer, in their order. `expected` is a list of
        (prompt, answer): the records are each prompt's `ready` and then what the program says of the answer."""
        records = self.said(run)
        wanted = []
        for prompt, reply in expected:
            wanted.append((prompt, "ready"))
            if prompt == "leveling" and reply == SKIP:
                wanted.append((prompt, "skipped"))
            else:
                wanted.append((prompt, "selected"))
        assert [(prompt, status) for prompt, status, _ in records] == wanted, (
            self.name, what, "the prompts' records", records, wanted)
        assert operator.prompts() == [prompt for prompt, _ in expected], (
            self.name, what, "the prompts asked", operator.prompts())
        for (prompt, reply), (_, status, rest) in zip(expected, records[1::2]):
            # A record's numbers are read as numbers: a program writes each with a double's precision and
            # the notation its standard output has at that moment (`0.5`, `0.50000000000000000`), and a
            # reader takes either, as the desktop does.
            if prompt == "leveling" and reply != SKIP:
                said = re.fullmatch(r"yaw=(\S+) pitch=(\S+) roll=(\S+)", rest)
                assert said and numbers(said.groups()) == numbers(reply.split()[1:]), (
                    self.name, what, "the angles", rest)
            if prompt == "crop":
                words, wanted = rest.split(), reply.split()[1:]
                assert (len(words) == 5 and words[0] == "auto=" + wanted[0]
                        and numbers(words[1:]) == numbers(wanted[1:])), (self.name, what, "the crop", rest)

    def leveled(self, what, angles=LEVELED, crop=CROPPED):
        """What the answers left in the game: the framing the operator chose."""
        framing = self.framing()
        if angles is not None:
            assert [float(value) for value in framing.get("rotation_degrees") or []] == angles, (
                self.name, what, "the leveling's angles in the game", framing)
        if crop is not None:
            assert [float(value) for value in framing.get("crop") or []] == crop and not framing.get("auto_crop"), (
                self.name, what, "the crop in the game", framing)

    def reviewed(self, what, strokes=False):
        frame = self.frame()
        assert frame.get("manually_reviewed") is True, (self.name, what, "the mask is not marked reviewed", frame)
        assert bool(frame.get("painted_strokes")) == strokes, (self.name, what, "the mask's strokes", frame)


def desk_calibration(case):
    """The desktop's Play of a game it has still to calibrate, with its three switches on, into the sink that
    discards: the leveling, the crop and the mask's review are each asked once and answered, the calibration
    is made in passes of its own, and the game is played. What the operator chose is what the game holds."""
    owner, maps = case.desk_game()
    what = "the desktop's calibration under its prompts"
    replies = [("leveling", LEVEL), ("crop", CROP), ("paint", KEEP)]
    run, operator = case.prompted(case.line("--clean-expected-invalidation-id=" + owner),
                                  dict(leveling=[LEVEL], crop=[CROP], paint=[KEEP]), case.desk(owner))
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved_under(run, what)
    case.answered(run, operator, replies, what)
    case.nothing_left(operator, what)
    case.leveled(what)
    case.reviewed(what)
    # The mask's review is the last prompt, and it is the one that binds its editor to the game.
    assert [asked.review for asked in operator.asked] == [False, False, True], (
        case.name, "the review's link", operator.asked)
    assert case.owner() == owner, (case.name, "the desktop's owner was replaced", owner, case.owner())
    assert case.maps() != maps, (case.name, "the maps were not made again")
    again = unasked(case, case.line(), dict(VARIABLES), "the calibrated game played under the three variables")
    return dict(frames=frames, prompts=operator.prompts(), again=again)


def unasked(case, args, env, what):
    """A line that plays, under a prompt's variables: no calibration runs, so nothing is asked, whatever the
    variables say. No prompt's record, no record of a calibration, the game's calibration as it was, and the
    game played. Returns the pairs."""
    maps, owner, mask = case.maps(), case.owner(), case.mask_hash()
    operator = Operator(case, {})
    run = case.launch(args, operator.steps(), env)
    text = text_of(run)
    assert not operator.asked and not case.said(run), (case.name, what, "a prompt was asked", case.said(run))
    case.ended(run, 0, what)
    assert not re.search(r"^HSTREAM_CALIBRATION stage=", text, re.M), (case.name, what, "a record", text[-3000:])
    summary = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=(\d+)$", text, re.M)
    assert summary and int(summary[1]) > 0, (case.name, what, "the game was not played", text[-3000:])
    assert (case.maps(), case.owner(), case.mask_hash()) == (maps, owner, mask), (
        case.name, what, "the calibration was touched")
    return int(summary[1])


def desk_outputs(case):
    """The same Play with Program's archive and a preview on its line, the mask of a selected time: the passes
    of the calibration discard whatever the line's sinks are, so its prompts are asked as into the sink that
    discards, and the launch's own graph is then a calibrated game's playback, which writes the archive and
    draws its preview into no window. The leveling is skipped, and the crop is then not asked: the solve is of
    the frames and the framing the calibration before it had, and that calibration's geometry stands in the
    game as reviewed."""
    owner, maps = case.desk_game()
    what = "the desktop's calibration under its prompts, with an archive and a preview on its line"
    devices = case.root / "asound.conf"
    devices.parent.mkdir(parents=True, exist_ok=True)
    devices.write_text("</usr/share/alsa/alsa.conf>\n"
                       "pcm.hstream_null { type linear slave { pcm null format S16_LE } }\n")
    line = with_sinks(case.line("--clean-expected-invalidation-id=" + owner,
                                "--options=pipeline.hmaudio.alsa-dest-device=hstream_null"), "RENDER,ENCODE_FILE")
    run, operator = case.prompted(line, dict(leveling=[SKIP], crop=[WHOLE], paint=[KEEP]),
                                  case.desk(owner, HSTREAM_AMD_PREVIEW_OFFSCREEN="1", ALSA_CONFIG_PATH=str(devices)))
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved_under(run, what)
    case.answered(run, operator, [("leveling", SKIP), ("paint", KEEP)], what)
    case.nothing_left(operator, what)
    case.reviewed(what)
    written = case.archives()
    assert len(written) == 1, (case.name, "the archives written", [str(path) for path in written])
    held_pictures = pictures(written[0])
    assert held_pictures == frames, (case.name, "the archive's pictures", held_pictures, frames)
    assert case.owner() == owner and case.maps() != maps, (case.name, "the owner or the maps", owner, case.owner())
    return dict(frames=frames, archive=written[0].name)


def desk_managed(case):
    """The desktop's Play with an export on is a managed run: the window makes a run and its manifest whenever
    an archive is enabled (and for the telemetry alone where it records and no export is on:
    desk_telemetry_managed). The same calibration under its prompts with Program's archive and a preview on its
    line, under a manifest: the finalizer runs the launch, the operator answers each prompt as it is asked,
    and the run publishes. Its receipt says complete, its working directory is gone, and the game holds one
    file for the archive, with a picture for each pair the run said."""
    return desk_managed_under(case, "the desktop's calibration under its prompts in a managed run",
                              "RENDER,ENCODE_FILE")


def desk_managed_archives(case):
    """The same into Program's archive alone, which is the desktop's Play with an export on and no preview. The
    passes that calibrate have one sink that discards, whatever the line's sinks are, and the archive's own sink
    stands in the launch's last graph alone."""
    return desk_managed_under(case, "the desktop's calibration under its prompts in a managed run into an archive",
                              "ENCODE_FILE")


def desk_managed_recording(case):
    """The desktop's default export of a game it has still to calibrate: the recording's box on beside
    Program's archive, which the baseline's settings make its first state, and its dialogs on. That managed run
    with the telemetry on: the calibration is made under its prompts in passes of their own, which track
    nothing, and the launch's own graph writes the archive and records. The run publishes the archive and the
    play tracker's database under one number: one run in it, complete, with a sample for each pair the run
    said, the first at the first pair."""
    return desk_managed_under(case, "the desktop's calibration under its prompts in a managed run that records",
                              "RENDER,ENCODE_FILE", records=True)


def desk_managed_under(case, what, sinks, records=False):
    """A game the desktop has still to calibrate, calibrated under its prompts as a managed run with `sinks` on
    the line, and what the run published. With `records` the line has the telemetry on, as the desktop's export
    has it wherever its recording's box is on, and the run publishes the play tracker's database too."""
    owner, maps = case.desk_game()
    devices = case.root / "asound.conf"
    devices.parent.mkdir(parents=True, exist_ok=True)
    devices.write_text("</usr/share/alsa/alsa.conf>\n"
                       "pcm.hstream_null { type linear slave { pcm null format S16_LE } }\n")
    recording = ["--options=telemetry.enabled=1", "--options=hstream_ui.job.capture_telemetry=true"] if records else []
    command, managed = case.managed(with_sinks(
        case.line("--clean-expected-invalidation-id=" + owner,
                  "--options=pipeline.hmaudio.alsa-dest-device=hstream_null", *recording), sinks))
    run, operator = case.prompted(command, dict(leveling=[SKIP], crop=[WHOLE], paint=[KEEP]),
                                  case.desk(owner, HSTREAM_AMD_PREVIEW_OFFSCREEN="1", ALSA_CONFIG_PATH=str(devices)))
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved_under(run, what)
    case.answered(run, operator, [("leveling", SKIP), ("paint", KEEP)], what)
    case.nothing_left(operator, what)
    case.reviewed(what)
    published = case.published_run(managed, what, frames, sinks)
    database = case.published_database(managed, what, run, frames) if records else None
    assert case.owner() == owner and case.maps() != maps, (case.name, "the owner or the maps", owner, case.owner())
    drew = case.previewed(run, what) if "RENDER" in sinks.split(",") else None
    found = dict(frames=frames, published=published, drawn=drew)
    return dict(found, database=database) if records else found


def desk_telemetry_managed(case):
    """The desktop's default Play of a game it has still to calibrate, with its database on and its dialogs on:
    the window makes a managed run for the telemetry alone where it records and no export is on. The
    calibration is made under its prompts in the passes of that run, into the sink that discards, and the run
    publishes the play tracker's database and nothing else: one run in it, complete, with a sample for each
    pair the run said."""
    owner, maps = case.desk_game()
    what = "the desktop's calibration under its prompts in a managed run for the telemetry alone"
    command, managed = case.managed(
        case.line("--clean-expected-invalidation-id=" + owner, "--options=telemetry.enabled=1",
                  "--options=hstream_ui.job.capture_telemetry=true"), telemetry=True)
    run, operator = case.prompted(command, dict(leveling=[SKIP], crop=[WHOLE], paint=[KEEP]), case.desk(owner))
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved_under(run, what)
    case.answered(run, operator, [("leveling", SKIP), ("paint", KEEP)], what)
    case.nothing_left(operator, what)
    case.reviewed(what)
    published = case.published_telemetry(managed, what)
    database = case.recorded(case.game / published, what, run, frames)
    assert case.owner() == owner and case.maps() != maps, (case.name, "the owner or the maps", owner, case.owner())
    return dict(frames=frames, published=published, database=database)


def one_pass(case, start, what):
    """A desktop's calibration with a rink mask of the first frame: one pass in the graph the launch asks for,
    with every prompt asked in that graph, the mask's among them, which is painted here with one stroke."""
    owner, maps = case.desk_game(start)
    replies = [("leveling", LEVEL), ("crop", CROP), ("paint", STROKE)]
    run, operator = case.prompted(
        case.line("--clean-expected-invalidation-id=" + owner, "--options=stitching.rink_mask_frame_time=auto",
                  start=start),
        dict(leveling=[LEVEL], crop=[CROP], paint=[STROKE]), case.desk(owner))
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved_under(run, what)
    case.answered(run, operator, replies, what)
    case.nothing_left(operator, what)
    case.leveled(what)
    case.reviewed(what, strokes=True)
    assert case.frame().get("selection") == "auto", (case.name, "the mask's frame", case.frame())
    assert case.owner() == owner and case.maps() != maps, (case.name, "the owner or the maps", owner, case.owner())
    return dict(frames=frames, prompts=operator.prompts())


def desk_one_pass(case):
    """That calibration in the launch's own graph, which is made again where the launch begins after the
    recording's start."""
    return one_pass(case, None, "a calibration under its prompts in the launch's own graph")


def desk_kept(case):
    """That calibration where the launch begins at the recording's start: the launcher makes it in passes and
    plays; the application keeps the graph that calibrated, which stood at each prompt, and plays on it."""
    return one_pass(case, "0", "a calibration under its prompts in the graph that goes on playing")


def refused_while_claimed(case, args, env, what):
    """A later launch of a game that a program which died left claimed: refused with the program's own status
    and words, with no prompt asked and nothing made, and the game listed before and after and the same, the
    claim and what the dead program left of its prompt among it. The game is then still its dead owner's."""
    _, status, words = case.context.prompts["claimed"]
    what = what + ", and the launch after it"
    before = case.listing()
    operator = Operator(case, {})
    run = case.launch(args, operator.steps(), env)
    text = text_of(run)
    assert run.code == status, (case.name, what, "the status", run.code, text[-4000:])
    assert words in text, (case.name, what, "the refusal's words", text[-3000:])
    assert not operator.asked, (case.name, what, "a prompt was asked", operator.prompts())
    assert not run.left, (case.name, what, "a process is left", run.left)
    assert not re.search(r"^HSTREAM_CALIBRATION stage=", text, re.M), (case.name, what, "a record", text[-3000:])
    assert "HSTREAM_AMD_FRAME " not in text and "HSTREAM_AMD_COMPLETE " not in text, (case.name, what, "a pair")
    after = case.listing()
    changed = sorted(name for name in set(before) | set(after) if before.get(name) != after.get(name))
    assert not changed, (case.name, what, "the launch changed the game", changed)
    assert (case.state / "game-operation.yaml").exists(), (case.name, what, "the claim was taken away")


def desk_panorama(case):
    """The desktop's Play of the stitched panorama alone, with its rink mask, of a game it has still to
    calibrate: the three prompts are asked on the panorama's line as on Program's, the calibration is made,
    and the panorama is played. No stage of Program runs."""
    owner, maps = case.desk_game()
    what = "the panorama's calibration under its prompts"
    replies = [("leveling", LEVEL), ("crop", CROP), ("paint", KEEP)]
    run, operator = case.prompted(
        case.line("--stitching-calibration-only", "--stitching-calibration-with-ice-mask",
                  "--clean-expected-invalidation-id=" + owner),
        dict(leveling=[LEVEL], crop=[CROP], paint=[KEEP]), case.desk(owner))
    case.ended_well(run, what)
    frames = case.played(run, what, tracks=False)
    case.solved_under(run, what)
    case.answered(run, operator, replies, what)
    case.nothing_left(operator, what)
    case.leveled(what)
    case.reviewed(what)
    assert case.owner() == owner and case.maps() != maps, (case.name, "the owner or the maps", owner, case.owner())
    return dict(frames=frames, prompts=operator.prompts())


def one_pass_under(case, what, managed):
    """A desktop's calibration with a rink mask of the first frame, with Program's archive and a preview on its
    line, where the launch begins after the recording's start: in the launch's own graph, under its outputs
    and its prompts; `managed`, as a managed run. Returns what was found."""
    owner, maps = case.desk_game()
    devices = case.root / "asound.conf"
    devices.parent.mkdir(parents=True, exist_ok=True)
    devices.write_text("</usr/share/alsa/alsa.conf>\n"
                       "pcm.hstream_null { type linear slave { pcm null format S16_LE } }\n")
    sinks = "RENDER,ENCODE_FILE"
    line = with_sinks(case.line("--clean-expected-invalidation-id=" + owner,
                                "--options=stitching.rink_mask_frame_time=auto",
                                "--options=pipeline.hmaudio.alsa-dest-device=hstream_null"), sinks)
    run_name = None
    if managed:
        line, run_name = case.managed(line)
    replies = [("leveling", LEVEL), ("crop", CROP), ("paint", STROKE)]
    run, operator = case.prompted(
        line, dict(leveling=[LEVEL], crop=[CROP], paint=[STROKE]),
        case.desk(owner, HSTREAM_AMD_PREVIEW_OFFSCREEN="1", ALSA_CONFIG_PATH=str(devices)))
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved_under(run, what)
    case.answered(run, operator, replies, what)
    case.nothing_left(operator, what)
    case.leveled(what)
    case.reviewed(what, strokes=True)
    assert case.owner() == owner and case.maps() != maps, (case.name, "the owner or the maps", owner, case.owner())
    drew = case.previewed(run, what)
    if managed:
        return dict(frames=frames, published=case.published_run(run_name, what, frames, sinks),
                    prompts=operator.prompts(), drawn=drew)
    written = case.archives()
    assert len(written) == 1, (case.name, what, "the archives written", [str(path) for path in written])
    held_pictures = pictures(written[0])
    assert held_pictures == frames, (case.name, what, "the archive's pictures", held_pictures, frames)
    return dict(frames=frames, archive=written[0].name, prompts=operator.prompts())


def outputs_one_pass(case):
    """A desktop's calibration with a rink mask of the first frame, with Program's archive and a preview on its
    line, where the launch begins after the recording's start: the calibration is made in the launch's own
    graph, under its outputs, and every prompt is asked in that graph. That graph is retired for the
    calibration and made again for the playback: the first one's outputs are closed, and the second's are the
    launch's. One archive is written, and it holds the playback's pairs. The preview draws into no window here
    and its sound goes to a device that plays nothing. (Where the graph that calibrates would be kept for the
    playback, from the recording's beginning, an output on the line is refused before the game is claimed:
    no case of the prompts'.)"""
    return one_pass_under(case, "a calibration under its prompts in the launch's own graph, under outputs", False)


def one_pass_managed(case):
    """That launch as a managed run, which is what the desktop's Play of it with an export on is: the finalizer
    runs it under a manifest, the operator answers each prompt in the graph that is then retired, and the run
    publishes what the graph made again wrote."""
    return one_pass_under(case, "a calibration under its prompts in the launch's own graph, in a managed run", True)


def monitor_panorama(case):
    """The desktop's Play of the stitched panorama under its window, with its rink mask of a selected time, of
    a game it has still to calibrate: the calibration is made in passes of its own, which show nothing, every
    prompt asked there, and the panorama is then played into the monitor, which draws into no window here. No
    stage of Program runs and no archive is written. (The line's own graph under the monitor is
    monitor_own_graph.)"""
    owner, maps = case.desk_game()
    what = "the panorama's calibration under its prompts, under the stitched monitor"
    replies = [("leveling", LEVEL), ("crop", CROP), ("paint", KEEP)]
    line = with_sinks(case.line("--stitching-calibration-only", "--stitching-calibration-with-ice-mask",
                                "--clean-expected-invalidation-id=" + owner), "RENDER")
    run, operator = case.prompted(line, dict(leveling=[LEVEL], crop=[CROP], paint=[KEEP]),
                                  case.desk(owner, HSTREAM_AMD_PREVIEW_OFFSCREEN="1"))
    case.ended_well(run, what)
    frames = case.played(run, what, tracks=False)
    case.solved_under(run, what)
    case.answered(run, operator, replies, what)
    case.nothing_left(operator, what)
    case.leveled(what)
    case.reviewed(what)
    assert case.owner() == owner and case.maps() != maps, (case.name, "the owner or the maps", owner, case.owner())
    assert not case.archives(), (case.name, what, "an archive was written", case.archives())
    return dict(frames=frames, prompts=operator.prompts())


def monitor_own_graph(case):
    """The desktop's Play of the stitched panorama under its window, with a rink mask of the first frame, of a
    game it has still to calibrate, on a launch that begins after the recording's start: the application
    calibrates in the graph the line asks for, under the desktop's channels, with every prompt asked there,
    retires that graph with its output closed and makes it again for the playback; the launcher calibrates in
    passes of its own. The stitched channel says its first picture once, behind the last prompt. No archive is
    written."""
    return under_the_monitor(case, None, "the panorama's calibration under its prompts in the line's own graph, "
                             "under the stitched monitor")


def monitor_kept_graph(case):
    """That Play from the recording's start: the application keeps the graph it calibrates in and goes on
    playing in it, with the stitched monitor on it. Every prompt is asked in that graph, the ice mask's review
    among them, while the monitor's channel stands selected and has no picture yet; its first picture comes
    once, behind the last prompt, at the size of the canvas the answers gave. The launcher calibrates in passes
    of its own and plays. The application says that it kept its graph, and how many pairs a launch says against
    its line's limit is each program's own, as on every kept graph."""
    return under_the_monitor(case, "0", "the panorama's calibration under its prompts in the graph that goes on "
                             "playing, under the stitched monitor")


def under_the_monitor(case, start, what):
    """The panorama's line with its rink mask of the first frame under the stitched monitor, of a game a desktop
    has still to calibrate, from `start` (nothing: where every case begins; "0": the recording's start, where
    the application keeps its graph)."""
    owner, maps = case.desk_game(start)
    replies = [("leveling", LEVEL), ("crop", CROP), ("paint", STROKE)]
    line = with_sinks(case.line("--stitching-calibration-only", "--stitching-calibration-with-ice-mask",
                                "--clean-expected-invalidation-id=" + owner,
                                "--options=stitching.rink_mask_frame_time=auto", calibration.SOUND,
                                *calibration.MONITORS, start=start), "RENDER")
    run, operator = case.prompted(line, dict(leveling=[LEVEL], crop=[CROP], paint=[STROKE]),
                                  calibration.unseen(case, case.desk(owner)))
    case.ended_well(run, what)
    frames = case.played(run, what, tracks=False)
    if start == "0":
        # The application says in its restart's own record that it kept the graph that calibrated; the
        # launcher, which calibrates in passes, says no such record. And the pairs against the line's limit
        # are each program's own.
        said = re.findall(r"^HSTREAM_TIMING scope=calibration step=restart ms=\S+ detail=(\S+)$", text_of(run), re.M)
        wanted = ["kept"] if case.context.answers["kept_count"] == "more" else []
        assert said == wanted, (case.name, what, "the restart's own record of its graph", said, wanted)
        calibration.against_the_limit(case, what, line, run, frames)
    case.solved_under(run, what)
    case.answered(run, operator, replies, what)
    case.nothing_left(operator, what)
    case.leveled(what)
    case.reviewed(what, strokes=True)
    assert case.frame().get("selection") == "auto", (case.name, "the mask's frame", case.frame())
    drew = calibration.shown(case, run, what, "stitched")
    text = text_of(run)
    asked = [found.start() for found in
             re.finditer(r"^HSTREAM_(?:RINK_LEVELING|PROJECTION_CROP|RINK_MASK_PAINT) status=ready ", text, re.M)]
    first = text.index("HSTREAM_PREVIEW channel=stitched status=ready ")
    assert asked and first > asked[-1], (case.name, what, "the monitor's first picture stands behind the prompts",
                                         first, asked)
    assert case.owner() == owner and case.maps() != maps, (case.name, "the owner or the maps", owner, case.owner())
    assert not case.archives(), (case.name, what, "an archive was written", case.archives())
    return dict(frames=frames, prompts=operator.prompts(), drawn=drew)


def stopped_in(case, by, script, args, env, prompt, what, published, later=None):
    """One launch that is stopped by `by` inside `prompt`, the prompts before it answered by `script`: its
    status is each program's own, and so is what a termination leaves; no failed record, no pair, no process.
    `published` says whether the alignment's files are there afterwards. Where the program left the game
    claimed and `later` is a line, that line is launched once before the claim is taken away. Returns what was
    left."""
    answers = case.context.prompts["stopped"][by]
    replies = {name: list(texts) for name, texts in script.items()}
    replies.setdefault(prompt, []).append(stop(by))
    operator = Operator(case, replies)
    run = case.launch(args, operator.steps(), env)
    text = text_of(run)
    assert not operator.problems, (case.name, what, "what the operator found", operator.problems, text[-3000:])
    assert operator.prompts() and operator.prompts()[-1] == prompt, (
        case.name, what, "the launch was not stopped in its " + prompt, operator.prompts(), text[-3000:])
    assert run.code == answers["code"], (case.name, what, "the status", run.code, text[-4000:])
    assert not run.left, (case.name, what, "a process is left", run.left)
    assert "MIOpen Error" not in text, (case.name, what, "MIOpen could not keep its kernels")
    assert not re.search(r"^HSTREAM_CALIBRATION stage=\S+ status=failed", text, re.M), (
        case.name, what, "a failed record", text[-4000:])
    assert "HSTREAM_AMD_FRAME " not in text and "HSTREAM_AMD_COMPLETE " not in text, (
        case.name, what, "a record of a run")
    claim = case.state / "game-operation.yaml"
    assert claim.exists() == answers["claimed"], (case.name, what, "the game's claim", claim.exists())
    directory = operator.asked[-1].directory
    assert directory.exists() == answers["directory"], (case.name, what, "the prompt's directory", str(directory))
    link = case.state / REVIEW
    bound = operator.asked[-1].review
    assert (link.exists() or link.is_symlink()) == (answers["link"] and bound), (case.name, what, "the review's link")
    # Nothing of a calibration is half written: the alignment's files are all there or none is, and no rink
    # mask stands beside an alignment that was not made.
    there = [(case.state / name).exists() for name in calibration.MAPS]
    assert there == [published] * len(there), (case.name, what, "the alignment's files", there)
    assert published or not (case.state / "rink_mask_0.png").exists(), (case.name, what, "a mask without its alignment")
    left = dict(code=run.code, claimed=claim.exists(), directory=directory.exists(), later=None)
    if answers["claimed"] and later:
        refused_while_claimed(case, later, env, what)
        left["later"] = case.context.prompts["claimed"][0]
    # What a process that died by its signal left is taken away here before the next launch: the claim, the
    # prompt's directory and the review's link. An operator's release takes less and writes more: the claim
    # alone, behind a record of its own (docs/ownership-recovery.md). The solve's stills are left by both.
    if answers["claimed"]:
        claim.unlink()
    if answers["directory"]:
        for path in sorted(directory.rglob("*"), reverse=True):
            path.unlink() if path.is_file() or path.is_symlink() else path.rmdir()
        directory.rmdir()
    if link.exists() or link.is_symlink():
        link.unlink()
    return left


def stopped_in_each(case, by, args, env, first):
    """A stop by `by` inside each prompt of one game's calibration, in three launches, and a launch after them
    that finishes what they left. `first` is the first launch's line where it is another (a forced one). The
    leveling is answered with angles: they turn the rays, so the crop behind it is asked whatever geometry
    the game has reviewed before. Where the first stop leaves the game claimed, the line is launched once
    while the claim stands."""
    found = {}
    found["leveling"] = stopped_in(case, by, {}, first or args, env, "leveling",
                                   "a stop in the leveling", published=False, later=args)
    found["crop"] = stopped_in(case, by, dict(leveling=[LEVEL]), args, env, "crop", "a stop in the crop",
                               published=False)
    found["paint"] = stopped_in(case, by, dict(leveling=[LEVEL], crop=[CROP]), args, env, "paint",
                                "a stop in the mask's review", published=True)
    # The alignment is made by now, and the mask is what is left: the launch after the stops is asked the
    # mask's review alone, makes the mask and plays.
    what = "the launch after the stops"
    run, operator = case.prompted(args, dict(leveling=[LEVEL], crop=[CROP], paint=[KEEP]), env)
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.masked(run, what)
    case.answered(run, operator, [("paint", KEEP)], what)
    case.nothing_left(operator, what)
    case.leveled(what)
    case.reviewed(what)
    return dict(frames=frames, later=found["leveling"]["later"],
                **{prompt: left["code"] for prompt, left in found.items()})


def prompt_stop(case):
    """The desktop's Stop inside each prompt, an interrupt. The game is a new one, solved at a reference that
    is not the recording's beginning: the launcher reserves an owner for it as for every calibration, and the
    application's configurator stages one for such a first capture. The launches after the first find the
    calibration pending under that owner, and then complete and short of its mask."""
    line = case.line("--options=stitching.stitch_frame_time=00:00:05")
    return stopped_in_each(case, signal.SIGINT, line, dict(VARIABLES), None)


def prompt_terminate(case):
    """A termination inside each prompt. The first launch is a forced one of a game calibrated under an owner,
    which is calibrated again under a new one; the launches after it find that calibration pending. What a
    terminated program leaves is its own answer, and so is what a later launch says of a game that was left
    claimed."""
    case.calibrated(owned=True)
    owner = case.owner()
    found = stopped_in_each(case, signal.SIGTERM, case.line(), dict(VARIABLES), case.line("--force-reconfigure"))
    assert case.owner() and case.owner() != owner, (case.name, "the forced calibration's owner", owner, case.owner())
    return found


def prompt_no_owner(case):
    """A new game by a plain line, under the three variables: its calibration has no owner unless the program
    gives it one. The launcher reserves one and plays it, its prompts answered. The application's stitcher
    would be given none, and its solve would end at the leveling with the game written: it refuses the launch
    before it claims the game, which is listed before and after and the same."""
    before = case.listing()
    script = dict(leveling=[SKIP], crop=[WHOLE], paint=[KEEP])
    operator = Operator(case, script)
    run = case.launch(case.line(), operator.steps(), dict(VARIABLES))
    answer_ = case.context.prompts["no_owner"]
    what = "a new game under the prompts' variables"
    if answer_[0] == "refuses":
        unplayed(case, run, answer_[1], answer_[2], before, what)
        assert not operator.asked, (case.name, what, "a prompt was asked", operator.prompts())
        return dict(frames=0, answer=answer_[0])
    assert not operator.problems, (case.name, what, "what the operator found", operator.problems)
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved_under(run, what)
    case.answered(run, operator, [("leveling", SKIP), ("crop", WHOLE), ("paint", KEEP)], what)
    case.nothing_left(operator, what)
    case.reviewed(what)
    assert case.owner(), (case.name, what, "the calibration has no owner", case.state_saved())
    return dict(frames=frames, answer=answer_[0])


def review(case):
    """A saved rink mask that is not marked reviewed, under the paint's variable: a stop inside its review by
    an interrupt and by a termination, and then the review answered. The launcher reviews the saved mask
    before it plays Program; the application makes the mask again under the review. Either way the mask the
    game holds is not replaced by a review that was stopped, and is marked reviewed by one that was answered."""
    case.calibrated(owned=True)
    owner, maps = case.owner(), case.maps()
    assert not case.frame().get("manually_reviewed"), (case.name, "the premise's mask is marked", case.frame())
    remakes = case.context.prompts["review"] == "remakes"
    seconds = {}
    for by in (signal.SIGINT, signal.SIGTERM):
        what = "a review stopped by signal %d" % by
        answers = case.context.prompts["stopped"][by]
        mask, text = case.mask_hash(), case.config.read_text()
        operator = Operator(case, dict(paint=[stop(by)]))
        run = case.launch(case.line(), operator.steps(), dict(PAINT))
        log = text_of(run)
        assert not operator.problems, (case.name, what, "what the operator found", operator.problems, log[-3000:])
        assert operator.prompts() == ["paint"], (case.name, what, "the prompts asked", operator.prompts(), log[-3000:])
        assert run.code == answers["code"], (case.name, what, "the status", run.code, log[-4000:])
        assert not run.left, (case.name, what, "a process is left", run.left)
        assert "HSTREAM_AMD_FRAME " not in log and "HSTREAM_AMD_COMPLETE " not in log, (case.name, what, "a pair")
        assert not re.search(r"^HSTREAM_CALIBRATION stage=\S+ status=failed", log, re.M), (case.name, what, "failed")
        # The launcher's review is of the saved mask and no stage of a calibration; the application's is the
        # mask's stage.
        stages = re.findall(r"^HSTREAM_CALIBRATION stage=(\S+) status=(\S+)", log, re.M)
        assert bool(stages) == remakes, (case.name, what, "the stages of a review", stages)
        claim, directory, link = case.state / "game-operation.yaml", operator.asked[0].directory, case.state / REVIEW
        assert claim.exists() == answers["claimed"], (case.name, what, "the game's claim", claim.exists())
        assert directory.exists() == answers["directory"], (case.name, what, "the review's directory")
        assert (link.exists() or link.is_symlink()) == answers["link"], (case.name, what, "the review's link")
        assert case.mask_hash() == mask and case.maps() == maps, (case.name, what, "the mask or the maps changed")
        if case.context.prompts["review_stop"] == "same":
            assert case.config.read_text() == text, (case.name, what, "the game's settings were written")
        else:
            # The application's configurator claimed the mask's stage before the review: the mask is pending
            # under the calibration's own owner, and nothing else of the saved state moved.
            now = case.state_saved()
            assert now["invalidation_id"] == owner and now["rink_mask_status"] == "pending", (case.name, what, now)
            assert not case.frame().get("manually_reviewed"), (case.name, what, "the mask was marked", case.frame())
        if answers["claimed"]:
            claim.unlink()
        if answers["directory"]:
            for path in sorted(directory.rglob("*"), reverse=True):
                path.unlink() if path.is_file() or path.is_symlink() else path.rmdir()
            directory.rmdir()
        if link.exists() or link.is_symlink():
            link.unlink()
    what = "a review that is answered"
    began = time.monotonic()
    run, operator = case.prompted(case.line(), dict(paint=[KEEP]), dict(PAINT))
    seconds["answered"] = round(time.monotonic() - began, 1)
    case.ended_well(run, what)
    log = text_of(run)
    case.answered(run, operator, [("paint", KEEP)], what)
    case.nothing_left(operator, what)
    case.reviewed(what)
    assert case.maps() == maps and case.owner() == owner, (case.name, what, "the maps or the owner changed")
    if remakes:
        frames = case.played(run, what)
        case.masked(run, what)
    else:
        # The launcher: no stage of a calibration and no restart; Program is played behind the review.
        assert not re.search(r"^HSTREAM_CALIBRATION stage=", log, re.M), (case.name, what, "a record", log[-3000:])
        summary = re.search(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=(\d+)$", log, re.M)
        assert summary and int(summary[1]) > 0, (case.name, what, "the game was not played", log[-3000:])
        frames = int(summary[1])
    return dict(frames=frames, answer=case.context.prompts["review"], seconds=seconds["answered"])


def prompt_held(case):
    """A prompt that is held for longer than the one deadline the sources' side has, the wait for its last
    pairs (`runtime.amd.operation_timeout_ms`), and then answered: first the leveling, in the alignment's pass,
    and then the mask's review, in the mask's pass, where the cameras stand at the recording's last second with
    their pairs inside the stitcher. The launch says no record meanwhile, fails nothing, and goes on to its end."""
    owner, maps = case.desk_game()
    what = "a calibration whose prompts are held"
    wait = case.context.held
    began = time.monotonic()
    run, operator = case.prompted(
        case.line("--clean-expected-invalidation-id=" + owner),
        dict(leveling=[held(wait, LEVEL)], crop=[CROP], paint=[held(wait, KEEP)]), case.desk(owner))
    took = time.monotonic() - began
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved_under(run, what)
    case.answered(run, operator, [("leveling", LEVEL), ("crop", CROP), ("paint", KEEP)], what)
    case.nothing_left(operator, what)
    case.leveled(what)
    case.reviewed(what)
    assert took >= 2 * wait, (case.name, what, "the launch did not wait for its operator", took, wait)
    assert "Timed out waiting for final stereo pair" not in text_of(run), (case.name, what, "the source's wait ran out")
    assert case.owner() == owner and case.maps() != maps, (case.name, "the owner or the maps", owner, case.owner())
    return dict(frames=frames, held=wait, seconds=round(took, 1))


def other_reference(case):
    """A line's reference that is another time than a complete calibration's, under the three variables. The
    launcher refuses the line and leaves the game as it was. The application's configurator publishes the
    calibration as pending under a new owner and solves again at that reference: its prompts are asked under
    that owner and answered."""
    case.calibrated(owned=True)
    owner, maps, before = case.owner(), case.maps(), case.listing()
    answer_ = case.context.prompts["reference"]
    what = "another reference by the line, under the prompts' variables"
    operator = Operator(case, dict(leveling=[SKIP], crop=[WHOLE], paint=[KEEP]))
    run = case.launch(case.line("--stitch-frame-time=00:00:05"), operator.steps(), dict(VARIABLES))
    if answer_[0] == "refuses":
        unplayed(case, run, answer_[1], answer_[2], before, what)
        assert not operator.asked, (case.name, what, "a prompt was asked", operator.prompts())
        return dict(frames=0, answer=answer_[0])
    assert not operator.problems, (case.name, what, "what the operator found", operator.problems)
    case.ended_well(run, what)
    frames = case.played(run, what)
    case.solved_under(run, what)
    case.answered(run, operator, [("leveling", SKIP), ("crop", WHOLE), ("paint", KEEP)], what)
    case.nothing_left(operator, what)
    case.reviewed(what)
    state = case.state_saved()
    assert state and state["invalidation_id"] and state["invalidation_id"] != owner, (
        case.name, what, "the owner", state)
    assert case.maps() != maps, (case.name, what, "the maps were not made again")
    return dict(frames=frames, answer=answer_[0])


def stale_prompted(case):
    """A game whose project file is newer than the maps made from it, on a plain line under the crop's
    variable, which a desktop sets on its lines while the crop's switch is on. The launcher reads the saved state,
    goes on to Program and refuses there, the calibration as it was. The application's start-up reads such a
    game as complete, so nothing is refused before the game is claimed, and its configurator then finds the
    game stale and calibrates it: under the saved calibration's owner where the game has one; and under none
    for a game the application calibrated itself, whose solve then ends at the crop it may not ask, behind the
    game's writes. That last is what a launch nobody could refuse before leaves of a game: the case says what
    is left, and holds the program to it."""
    answers = case.context.prompts["stale"]
    found = {}
    for kind in ("owned", "own"):
        if kind not in answers:
            continue
        game = case if kind == "owned" else Case(case.context, case.name + "_own")
        what = "a stale game under the crop's variable, " + ("saved under an owner" if kind == "owned" else
                                                               "the program's own")
        game.calibrated(owned=kind == "owned")
        named, maps = game.owner(), game.maps()
        assert bool(named) == (kind == "owned" or case.context.answers["state"] == "always"), (
            game.name, what, "the premise's owner", named)
        with open(game.state / "hm_project.pto", "ab") as project:
            project.write(b"\n")
        operator = Operator(game, dict(crop=[WHOLE]))
        run = game.launch(game.line(), operator.steps(), dict(CROP_ALONE))
        text = text_of(run)
        assert not operator.problems, (game.name, what, "what the operator found", operator.problems, text[-3000:])
        answer_ = answers[kind]
        if answer_[0] == "refuses":
            game.ended(run, answer_[1], what)
            assert answer_[2] in text, (game.name, what, "the refusal's words", text[-3000:])
            assert "HSTREAM_AMD_FRAME " not in text and "HSTREAM_AMD_COMPLETE " not in text, (game.name, what, "a pair")
            assert not operator.asked, (game.name, what, "a prompt was asked", operator.prompts())
            assert game.maps() == maps and game.owner() == named, (game.name, what, "the calibration was replaced")
            found[kind] = dict(answer=answer_[0], frames=0)
        elif answer_[0] == "calibrates":
            game.ended_well(run, what)
            frames = game.played(run, what)
            game.solved_under(run, what, leveling=False)
            # The crop is asked only for a geometry the game has not reviewed; the leveling has no variable.
            assert set(operator.prompts()) <= {"crop"}, (game.name, what, "the prompts asked", operator.prompts())
            game.nothing_left(operator, what)
            assert game.owner() == named, (game.name, what, "the calibration's owner was replaced", named, game.owner())
            assert game.maps() != maps, (game.name, what, "the maps were not made again")
            found[kind] = dict(answer=answer_[0], frames=frames, prompts=operator.prompts())
        else:
            _, status, words, left = answer_
            assert run.code == status, (game.name, what, "the status", run.code, text[-4000:])
            assert words in text, (game.name, what, "the words of the solve's end", text[-3000:])
            assert not operator.asked, (game.name, what, "a prompt was asked under no owner", operator.prompts())
            assert "HSTREAM_AMD_FRAME " not in text and "HSTREAM_AMD_COMPLETE " not in text, (game.name, what, "a pair")
            assert not (game.state / "game-operation.yaml").exists(), (game.name, what, "claimed")
            assert not run.left, (game.name, what, "a process is left", run.left)
            assert not game.owner(), (game.name, what, "an owner was given", game.owner())
            there = dict(maps=all((game.state / name).exists() for name in calibration.MAPS),
                         mask=(game.state / "rink_mask_0.png").exists(),
                         output=bool((game.saved().get("rink") or {}).get("stitched_output_generation")))
            assert there == left, (game.name, what, "what the game is left as", there, left)
            assert game.maps() == maps, (game.name, what, "the maps were written")
            # The game is now one the start-up sees calibrate. Under the variable the next launch is refused
            # before the claim, the game as it was left; without the variable the game is calibrated and
            # played.
            _, status, words = case.context.prompts["no_owner"]
            before = game.listing()
            again = game.launch(game.line(), Operator(game, {}).steps(), dict(CROP_ALONE))
            unplayed(game, again, status, words, before, what + ", launched again under the variable")
            plain = game.launch(game.line())
            game.ended_well(plain, what + ", launched without the variable")
            frames = game.played(plain, what + ", launched without the variable")
            game.solved(plain, what + ", launched without the variable")
            found[kind] = dict(answer=answer_[0], frames=frames, left=there)
    return dict(frames=sum(entry["frames"] for entry in found.values()),
                **{kind: entry["answer"] for kind, entry in found.items()},
                prompts={kind: entry.get("prompts") for kind, entry in found.items()})


class Hold:
    """A hold of a case's own on a game's settings file: a write lease, which makes the kernel stop the next
    open of the file by anybody else and tell the holder. The holder then makes its edit and gives the lease
    back, and the stopped open goes on. So the edit is made exactly at a program's first read of the game's
    settings behind the moment the hold was taken, wherever in the program that read is; and a game's mask is
    read behind its settings by every reader. The settings are edited in place, through the holder's own
    descriptor: a file put in their place under another name would leave the stopped open with the old one.

    The kernel's word is a signal. It is sent to the one thread that holds, which is the only thread that
    blocks it and reads it: the case's other threads and the launch it starts have their signals as they were.
    A lease is the local file systems' (a network one gives none): the cases' games are on local disk."""

    def __init__(self, path, edit, patience=120):
        self.path, self.edit, self.patience = Path(path), edit, patience
        self.taken = self.broken = self.abandoned = False
        self.error, self.file, self.thread, self.inode = None, None, None, None
        self.settled = threading.Event()

    def take(self, *_):
        """Takes the lease, on a thread of its own that then waits for its break. Returns when the lease is
        held or could not be taken."""
        self.thread = threading.Thread(target=self.hold, daemon=True)
        self.thread.start()
        self.settled.wait(timeout=30)

    def hold(self):
        signal.pthread_sigmask(signal.SIG_BLOCK, {signal.SIGIO})
        try:
            self.file = open(self.path, "r+b")
            self.inode = os.fstat(self.file.fileno()).st_ino
            # The break's signal to this thread alone: an owner that is set before the lease is the lease's.
            fcntl.fcntl(self.file, F_SETOWN_EX, struct.pack("ii", F_OWNER_TID, threading.get_native_id()))
            deadline = time.monotonic() + 5
            while True:
                try:
                    fcntl.fcntl(self.file, fcntl.F_SETLEASE, fcntl.F_WRLCK)
                    break
                except OSError as error:
                    # Somebody still has the file open: a moment later nobody has.
                    if error.errno != errno.EAGAIN or time.monotonic() > deadline:
                        raise
                    time.sleep(0.01)
            self.taken = True
        except OSError as error:
            self.error = "the hold could not be taken on %s: %s" % (self.path.name, error)
            return
        finally:
            self.settled.set()
        try:
            if signal.sigtimedwait({signal.SIGIO}, self.patience) and not self.abandoned:
                self.edit(self.file)
                self.file.flush()
                self.broken = True
        except Exception as error:  # Whatever the edit raised is the case's to say.
            self.error = "the edit under the hold failed: %s" % error
        finally:
            try:
                fcntl.fcntl(self.file, fcntl.F_SETLEASE, fcntl.F_UNLCK)
            except OSError:
                pass

    def release(self):
        """After the launch: the lease given back where no open broke it; and whether the file the hold was on
        is still the game's file."""
        if self.thread:
            if self.thread.is_alive():
                self.abandoned = True
                signal.pthread_kill(self.thread.ident, signal.SIGIO)
            self.thread.join(timeout=10)
        same = self.file is not None and self.path.exists() and os.stat(self.path).st_ino == self.inode
        if self.file:
            self.file.close()
        return same


def restart_edit(case):
    """A game's mask edited while its playback restarts: between the calibration's completion and the
    playback's first read of the game. The launch is a completion a desktop asks for of a calibration that is
    complete, with the paint's variable and the mask marked reviewed, as the launcher's own check of a restart
    has it. First the mask's picture is replaced by another picture of its size, then the mask's saved
    selection by another that agrees with the game's own setting for it; each under a hold of the case's own
    on the game's settings, and put back. What the playback does with each is the program's own answer."""
    answers = case.context.prompts["restart_edit"]
    assert answers, (case.name, "not played by this program: " + NOT_PLAYED[case.context.role]["restart_edit"])
    case.calibrated(owned=True)
    owner = case.owner()
    mask = case.state / "rink_mask_0.png"
    case.config.write_text(set_saved_scalar(case.config.read_text(), ("rink", "mask_frame", "manually_reviewed"),
                                            "true"))
    settings, picture = case.config.read_bytes(), mask.read_bytes()
    other = case.root / "another-mask.png"
    made = subprocess.run(["ffmpeg", "-v", "error", "-i", str(mask), "-vf", "negate", "-pix_fmt", "gray",
                           "-frames:v", "1", str(other)], stdin=subprocess.DEVNULL, capture_output=True, text=True)
    assert made.returncode == 0 and other.read_bytes() != picture, (case.name, "another mask", made.stderr[-500:])

    def replace_picture(_):
        # Put in the mask's place under its name: nobody has the mask open while the settings are held.
        pending = mask.with_name("edited-mask.png")
        pending.write_bytes(other.read_bytes())
        pending.replace(mask)

    def replace_selection(held_file):
        text = settings.decode()
        text = set_saved_scalar(text, ("stitching", "rink_mask_frame_time"), "auto")
        text = set_saved_scalar(text, ("rink", "mask_frame", "selection"), "auto")
        held_file.seek(0)
        held_file.write(text.encode())
        held_file.truncate()

    found, tracks = {}, {}
    env = dict(PAINT, HSTREAM_CALIBRATION_PENDING="1", HSTREAM_CALIBRATION_INVALIDATION_ID=owner)
    for edit, change in (("png", replace_picture), ("selection", replace_selection)):
        what = "the mask's %s edited while the playback restarts" % edit
        hold = Hold(case.config, change)
        run = case.launch(case.line("--clean-expected-invalidation-id=" + owner),
                          [("HSTREAM_CALIBRATION stage=calibration status=complete", hold.take)], env)
        same = hold.release()
        text = text_of(run)
        assert not hold.error, (case.name, what, hold.error, text[-3000:])
        assert hold.taken, (case.name, what, "the launch said no completion to hold behind", text[-3000:])
        assert hold.broken, (case.name, what, "the playback read no settings behind its calibration's "
                             "completion", text[-3000:])
        assert same, (case.name, what, "the settings were replaced under the hold: the edit was not the game's")
        answer_ = answers[edit]
        if answer_[0] == "plays":
            case.ended_well(run, what)
            found[edit] = case.played(run, what)
            # What the playback tracked, for the record: it plays with the mask it finds.
            tracks[edit] = int(re.search(r"^HSTREAM_AMD_COMPLETE frames=\d+ track-observations=(\d+)$", text,
                                         re.M)[1])
        else:
            case.ended(run, answer_[1], what)
            assert answer_[2] in text, (case.name, what, "the refusal's words", text[-3000:])
            assert "HSTREAM_AMD_FRAME " not in text, (case.name, what, "a pair")
            found[edit] = 0
        # Put back, for the edit after it.
        case.config.write_bytes(settings)
        mask.write_bytes(picture)
    return dict(png=found["png"], selection=found["selection"], tracks=tracks,
                answers={edit: answer_[0] for edit, answer_ in answers.items()})


def play_case(context, name):
    """One case, on a game of its own. Returns what it found."""
    assert name in CASES, ("no such case", name)
    case = Case(context, name)
    began = time.monotonic()
    try:
        found = globals()[name](case)
    finally:
        calibration.keep_game(case)
    found.update(case=name, role=context.role, seconds_in_all=round(time.monotonic() - began, 1))
    print(json.dumps(found), flush=True)
    return found


def main():
    arguments = sys.argv[1:]
    application = "--one" in arguments
    launcher = next((a.split("=", 1)[1] for a in arguments if a.startswith("--launcher=")), None)
    finalizer = next((a.split("=", 1)[1] for a in arguments if a.startswith("--finalizer=")), None)
    arguments = [a for a in arguments if a != "--one" and not a.startswith(("--launcher=", "--finalizer="))]
    cli, snapshot = (str(Path(argument).resolve()) for argument in arguments[:2])
    role = "one" if application else "launcher"
    names = arguments[2:] or [name for name in CASES if name not in NOT_PLAYED.get(role, {})]
    source = Path(os.environ["HM_GAME_DIR"]) / os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    failures = []
    with tempfile.TemporaryDirectory(prefix="amd-prompt-cases-") as scratch:
        context = Context(cli, application, source, os.environ["HSTREAM_AMD_TEST_START_SECONDS"], scratch, snapshot,
                          launcher=str(Path(launcher).resolve()) if launcher else None,
                          finalizer=str(Path(finalizer).resolve()) if finalizer else None)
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
