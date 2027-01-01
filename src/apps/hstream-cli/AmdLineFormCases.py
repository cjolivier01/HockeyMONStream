#!/usr/bin/env python3
"""The cases of a line's remaining forms, for the AMD launcher and for the one application.

    AmdLineFormCases.py CLI [--one] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build) or, with `--one`, the one
application (`hstream-cli-one`). The forms are those of a launch's line that the one application does not
take and no unit opens (amd_sides/LaunchForms.h): each is launched once, as a line a person could write, and
each program is held to its own answer. The launcher plays most of them, and its option parser turns the
others down. The one application refuses each before it claims a game, with status 78 and one line,

    The AMD application does not take WHAT: WRITE (hm::application::StartUp)

and leaves the game as it was, to every path's kind, size, time and bytes, a directory's time among them:
a path that was made and removed again, as a claim that was taken and given back is, moves its directory's
time. Four cases are no refusal:

    runner_variable   a launch under HSTREAM_AMD_PROGRAM_RUNNER, which chooses between the launcher's two
                      Program graphs: the launcher takes `streaming` and says so, takes `default` and says
                      nothing, and refuses any other word; the application has one graph, plays under each
                      and says one line
    forced_letter     `-f`, the forced calibration's letter, as a word of its own, on the panorama's line: both
                      programs make the alignment again and then play the panorama
    show_scaled       `--show --show-scaled=R` with R above nought on the panorama's line with the render
                      sink, as the desktop writes it: each program shows the panorama in a window of its own
                      rule's size, read here without a display, and half the ratio gives half the window
    root_of_links     a configuration root (HM_CONFIG_ROOT) that is a view of the program's own directory, links
                      to its files under directories of the root's own: both programs play under a view that
                      lacks one of the program's files where the line names the root's structural file, as a
                      desktop under the build tool's test runner does, and under a whole tree of links on a
                      line that names none

What each program answers for itself is one table (FORMS, and ANSWERS for the cases that are no refusal):
those are the differences between the two, and nothing else is. A form whose answer by the launcher is its
parser's, and is not held to one status here, says so (`either`).

A second group is what the application would end a launch for itself, once it has started or holds the game:
a benchmark without a time limit, a clip that ends at or before the launch's start or outlasts its time limit,
a pace given as 1 or 0, the video converter by an option, a configuration that is not completed, a memory
profile that is none, two tiles with another batch size, the sample application's tiled display, and a
configuration root that is no view of the program's own directory: one whose files are copies, and one
that lacks a file of the program's on a line that names no structural file. The launcher plays
most of these too; it ends a benchmark of its own without a duration and a clip that does not fit before it
claims the game, in the words both programs say of a clip. (A memory profile that is none, and a detector that
passes frames by beside a preview and the sink that discards, it ends once it holds the game: the claim it takes
and gives back moves the time of the game's state directory, which the listing sees.)

Two of the forms the start-up refuses in words that stood before this unit (a structural file of the
launch's own; a preview and the sink that discards beside a detector's interval): those are held to the
words that stand, wherever they are in the line. The other four things beside such a preview (a named
telemetry directory, a replay, a managed run, a framed camera) are AmdRestPreviewCases.py's.

It needs HM_GAME_DIR and HSTREAM_AMD_TEST_GAME_ID for a saved, unrotated, calibrated game,
HSTREAM_AMD_TEST_START_SECONDS, of a place with two seconds of recording behind it, Hugin's tools for the
forced calibration, and PyYAML. Every case plays a private copy of the game, its chapters by links. The
model cache is HSTREAM_AMD_TEST_MODEL_CACHE where that is set; with HSTREAM_AMD_TEST_LOGS, a directory, what
each launch printed is kept there, a file a launch. Without a case's name every case is played.

amd_line_form_case_test plays every case against a stand-in program (AmdLineFormStandIn.py): no GPU.
"""

from collections import namedtuple
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import threading

import yaml

REFUSED_LAUNCH = 78
START_UP = "hm::application::StartUp"
COMPLETE = re.compile(r"^HSTREAM_AMD_COMPLETE frames=(\d+) track-observations=\d+$", re.M)
STITCHED_WINDOW = re.compile(r"^HSTREAM_AMD_STITCHED_PREVIEW width=(\d+) height=(\d+)$", re.M)
CAPTURED = re.compile(r"runtime preview frame channel=main path=\S+ width=(\d+) height=(\d+)$", re.M)
# The application saves a captured picture at no more than this, in the picture's shape.
SAVED_AT_MOST = (1600, 900)
RUNNER = "HSTREAM_AMD_PROGRAM_RUNNER"
RUNNER_RECORD = "HSTREAM_AMD_RUNNER runner=streaming selected-by=" + RUNNER + "\n"
RUNNER_IGNORED = "AMD session: " + RUNNER + "=%s is ignored: this program has one Program graph.\n"
RUNNER_REFUSED = RUNNER + " is default or streaming"
CALIBRATED = "HSTREAM_CALIBRATION stage=calibration status=complete"
# The detector every launch names, by an option both programs take on every line: the one the other cases
# of the two programs name (AmdProgramLifecycleTest.py), so that one model cache serves them all.
DETECTOR = "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"

# What each program says of the three cases that are no refusal.
#   runner   what a launch under the runner's variable says: the launcher its record for `streaming`, nothing
#            for `default` and a refusal for another word; the application one line for each, and it plays
#   window   where a launch says the size of the panorama's own window: the launcher in a record of its own,
#            before it reads a pair; the application where its preview is captured (`main`)
ANSWERS = {
    "launcher": dict(runner={"streaming": RUNNER_RECORD, "default": "", "shared": None}, window="record"),
    "one": dict(runner={value: RUNNER_IGNORED % value for value in ("streaming", "default", "shared")},
                window="capture"),
}

Run = namedtuple("Run", "code text left")


def not_taken(what, write):
    return "The AMD application does not take %s: %s (%s)\n" % (what, write, START_UP)


def lifecycle():
    """The lifecycle harness, whose helpers the cases share (AmdProgramLifecycleTest.py, beside this file)."""
    if not hasattr(lifecycle, "module"):
        spec = importlib.util.spec_from_file_location(
            "lifecycle", Path(__file__).with_name("AmdProgramLifecycleTest.py"))
        lifecycle.module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(lifecycle.module)
    return lifecycle.module


def play(args, env, patience, tell=()):
    """One launch in a session of its own: its status, what it printed, and the processes of its session that
    are left when it has ended. `tell` is (a line's beginning, text) pairs, each taken once in their order:
    when a line begins so, the text is written to the launch's input. A launch ends with the test that made
    it (AmdProgramLifecycleTest.py, launched_apart)."""
    process = lifecycle().launched_apart(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                         stderr=subprocess.STDOUT, text=True, bufsize=1, env=env)
    timer = threading.Timer(patience, lambda: os.killpg(process.pid, 9))
    timer.start()
    lines, told = [], list(tell)
    try:
        for line in process.stdout:
            lines.append(line)
            if told and line.startswith(told[0][0]):
                try:
                    process.stdin.write(told.pop(0)[1])
                    process.stdin.flush()
                except OSError:
                    pass
        process.wait()
    finally:
        expired = not timer.is_alive()
        timer.cancel()
    text = "".join(lines)
    assert not expired, ("the launch did not end", args, text[-4000:])
    assert not told, ("the launch never said", told[0][0], text[-4000:])
    listed = subprocess.run(["ps", "-o", "pid=,stat=", "--sid", str(process.pid)], capture_output=True,
                            text=True).stdout.splitlines()
    left = [fields[0] for fields in (line.split() for line in listed) if len(fields) == 2 and "Z" not in fields[1]]
    return Run(process.returncode, text, left)


def clean_environment():
    """The caller's environment without what would make a run a desktop's, a managed job's or a
    calibration's, or name a runner of the launcher's."""
    env = os.environ.copy()
    for name in ("HSTREAM_UI_PREVIEW_OVERLAYS", "HSTREAM_JOB_MANIFEST", "HSTREAM_UI_PARENT_PID",
                 "HSTREAM_UI_PREVIEW_RINK_MAP", "HSTREAM_UI_PREVIEW_RINK_MAP_RUN", "HSTREAM_UI_PREVIEW_RINK_MAP_SIZE",
                 "HSTREAM_UI_PREVIEW_RINK_MAP_POSITION", "HSTREAM_CALIBRATION_PENDING",
                 "HSTREAM_CALIBRATION_INVALIDATION_ID", "HSTREAM_CALIBRATION_START_STAGE", RUNNER,
                 "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", "HSTREAM_AMD_PREVIEW_OFFSCREEN"):
        env.pop(name, None)
    return env


def structural_file(cli):
    """The one structural file a launch that names none reads: `ds_hockey_app_config.yaml` of the
    configuration's directory, found as the programs find that directory (common/BaselineConfig.cpp,
    resolve_root): the first of these that holds the baseline."""
    places = []
    if os.environ.get("HM_CONFIG_ROOT"):
        places.append(Path(os.environ["HM_CONFIG_ROOT"]))
    else:
        if os.environ.get("TEST_SRCDIR"):
            places.append(Path(os.environ["TEST_SRCDIR"]) / (os.environ.get("TEST_WORKSPACE") or "_main") / "configs")
        program = Path(os.path.realpath(cli))
        places.append(program.parent.parent / "configs")
        places += [directory / "configs" for directory in [program.parent, *program.parent.parents]]
        places.append(Path(str(program) + ".runfiles") / "_main" / "configs")
        here = Path.cwd()
        places += [directory / "configs" for directory in [here, *here.parents]]
        places.append(Path("/opt/hstream/configs"))
    for place in places:
        if (place / "baseline.yaml").is_file():
            return place / "ds_hockey_app_config.yaml"
    raise AssertionError(("no configuration directory", [str(place) for place in places[:6]]))


# What a launch that the launcher's main ends may move of a game. Once it has read the game's settings: the
# time of the two journals of the game's state, which a read of the settings under their locks touches. Once
# it holds the game as well: the time of the state's directory, in which the claim it takes and gives back
# is made and removed. No path more or less, and no file's size or bytes.
JOURNALS = ("_hockeymon/.hstream-rink-journal-v1", "_hockeymon/.hstream-stitch-journal-v1")
STATE = "_hockeymon"


def but_for_journals(told, claimed=False):
    """A listing without the time of the game's two journals and, for a launch that held the game, of its
    state's directory."""
    def timeless(name, entry):
        if name in JOURNALS and entry[0] == "file":
            return entry[:2] + entry[3:]
        if claimed and name == STATE and entry[0] == "directory":
            return entry[:1]
        return entry
    return {name: timeless(name, entry) for name, entry in told.items()}


def moved(before, after):
    """The paths whose entries differ between two listings."""
    return sorted(name for name in set(before) | set(after) if before.get(name) != after.get(name))


def listing(game):
    """Every path of a game, the game's own directory among them: its kind and its time, a file's size and,
    for what a launch writes, its bytes. A directory's time moves where an entry of it is made or removed, so
    a path that was made and removed again is seen by its directory."""
    told = {".": ("directory", game.lstat().st_mtime_ns)}
    for path in sorted(game.rglob("*")):
        status = path.lstat()
        name = str(path.relative_to(game))
        if path.is_symlink():
            told[name] = ("link", os.readlink(path), status.st_mtime_ns)
        elif path.is_dir():
            told[name] = ("directory", status.st_mtime_ns)
        else:
            small = status.st_size <= 8 << 20
            told[name] = ("file", status.st_size, status.st_mtime_ns,
                          hashlib.sha256(path.read_bytes()).hexdigest() if small else "")
    return told


class Context:
    """What the cases are played with: the program and its role, the saved game, the second a launch starts
    at, and where to write."""

    def __init__(self, cli, application, source, start, directory, patience=900, structural=None):
        self.cli, self.application = cli, application
        self.role = "one" if application else "launcher"
        self.answers = ANSWERS[self.role]
        self.source, self.start, self.directory = Path(source), start, Path(directory)
        self.patience = patience
        self.structural = Path(structural) if structural else structural_file(cli)
        self.kept = 0


class Case:
    """One case's private copy of the game, and the launches made on it."""

    def __init__(self, context, name):
        self.context, self.name = context, name
        self.root = context.directory / (name + "-" + context.role)
        self.game = self.root / context.source.name
        self.state = self.game / "_hockeymon"
        self.game.mkdir(parents=True)
        # The game's saved state with its times, and each recording by a link.
        shutil.copytree(context.source / "_hockeymon", self.state, symlinks=True, copy_function=shutil.copy2)
        for path in sorted(context.source.iterdir()):
            if path.name != "_hockeymon":
                (self.game / path.name).symlink_to(path.resolve(strict=True))
        self.settings = self.root / "user-configuration.yaml"
        self.configure({})

    def configure(self, values):
        """The settings of the account every launch of the case is given: none, or a form's own."""
        self.settings.write_text(yaml.safe_dump({"schema": 1, "source_path": "", "values": values}))

    def line(self, sinks="FAKE", *more, sources=True, limit="-t=0.25", stage=False):
        """A launch of the game: Program's, or with `stage` the panorama's."""
        context = self.context
        cache = os.environ.get("HSTREAM_AMD_TEST_MODEL_CACHE")
        return [context.cli, "-g", self.game.name, *(["--enable-sources=URI-MULTIPLE"] if sources else []),
                "--enable-sinks=" + sinks, "--start-time=" + context.start, *([limit] if limit else []),
                *(["--stitching-calibration-only"] if stage else []), DETECTOR,
                *(["--options=runtime.amd.model_cache.directory=" + cache] if cache else []), *more]

    def environment(self, more=None):
        env = clean_environment()
        # A line of these cases names no sound device, so a launch with a render sink opens ALSA's `default`.
        # For the launch that is the null device behind a wrapper that offers linear PCM alone, as the window's
        # cases define theirs: the file is the whole of ALSA's configuration for the launch.
        devices = self.root / "asound.conf"
        devices.write_text("pcm.null { type null }\npcm.!default { type linear slave { pcm null format S16_LE } }\n")
        env.update(HM_GAME_DIR=str(self.root), HM_OUTPUT_WORK_DIR=str(self.root / "output"),
                   HSTREAM_USER_CONFIG_SNAPSHOT=str(self.settings), XDG_STATE_HOME=str(self.root / "state"),
                   HSTREAM_RENDER_AUDIO_MUTED="1", ALSA_CONFIG_PATH=str(devices))
        env.update(more or {})
        return env

    def launch(self, args, env=None, tell=()):
        context = self.context
        run = play(args, self.environment(env), context.patience, tell)
        logs = os.environ.get("HSTREAM_AMD_TEST_LOGS")
        if logs:
            context.kept += 1
            Path(logs, "%s-%02d-%s.log" % (self.name, context.kept, context.role)).write_text(
                " ".join(args) + "\n" + run.text)
        assert not run.left, (self.name, "a launch left processes behind", run.left, run.text[-2000:])
        assert not (self.state / "game-operation.yaml").exists(), (self.name, "the game is still claimed")
        return run

    def played(self, run, what=""):
        """A launch that played to its end: its status, its last record with at least one picture, and a
        kernel cache MIOpen could keep. Returns its pictures."""
        name = self.name + what
        assert run.code == 0, (name, "the status of a launch that plays", run.code, run.text[-3000:])
        assert "MIOpen Error" not in run.text, (name, "MIOpen could not keep its kernels")
        complete = COMPLETE.findall(run.text)
        assert len(complete) == 1 and int(complete[0]) >= 1, (name, "the last record", complete, run.text[-3000:])
        return int(complete[0])

    def close(self):
        shutil.rmtree(self.root, ignore_errors=True)


# A form: its name; what makes its launch (a function of the case that returns the line, and with it an
# environment and the account's settings where the form is one of those); and what each program answers:
#   ("plays",)               it plays to its end
#   ("ends",)                it ends with status 0: a benchmark of the launcher's own, which says no last record
#   ("parser", WORDS)        the launcher's option parser turns the line down, status 1, with WORDS
#   ("main", WORDS)          the launcher's main ends the launch, status 1, with WORDS, once it has read the
#                            game's settings and before it claims the game: nothing of the game changes but a
#                            journal's time. Its main ends so a clip that does not fit
#   ("held", WORDS)          the same once it holds the game: the claim it takes and gives back moves the time
#                            of the state's directory too. Its main ends so a memory profile it does not know
#                            and, on the runner a line without the runner's variable gets, a detector that
#                            passes frames by
#   ("either",)              the launcher's parser reads the form in its own way: it plays or turns it down
#   ("answers",)             the launcher's parser answers the word itself: its option table with status 0,
#                            or that it knows no such option with status 1; it plays nothing
#   ("named", WHAT, WRITE)   the one application's sentence, status 78, the game untouched
#   ("like", WHAT, WRITE)    the same where WHAT ends in another library's words: the sentence begins with
#                            WHAT and ends with WRITE
#   ("stands", WORDS)        the same in words that stood before this unit, which hold WORDS
Form = namedtuple("Form", "name make launcher one")


def made(line, env=None, settings=None):
    return dict(line=line, env=env or {}, settings=settings or {})


OFFSCREEN = {"HSTREAM_AMD_PREVIEW_OFFSCREEN": "1"}
UNKNOWN = ("parser", "Unknown option")
INT8 = "leave it out: the AMD detector runs FP16 or FP32 and has no INT8 engine to calibrate"
OPTIONS = "write --options=KEY=VALUE"
DEVICE = "write --options=runtime.amd.gpu_id=N"
A_GAME = "write -g GAME --enable-sources=URI-MULTIPLE, which plays a game's two cameras"

# The NVIDIA application's options that the AMD launcher never had: the word, its value, and the sentence.
NVIDIAS = [
    ("--show-stitching", "0.5", "the stitcher's own window",
     "write --stitching-calibration-only with --enable-sinks=RENDER, which shows the panorama"),
    ("--show-playtracker", "0.5", "the play tracker's own window",
     "leave it out: a preview's Play layer draws the play tracker"),
    ("--headless-render-video", None, "a render sink that shows no picture",
     "write --enable-sinks=FAKE, which plays into no window"),
    ("--ui-preview-realtime", None, "the old name of a preview's pace", "write --render-realtime"),
    ("--int8-sample-output", "samples", "the sampler of INT8 calibration images", INT8),
    ("--int8-sample-count", "64", "the sampler of INT8 calibration images", INT8),
    ("--int8-sample-width", "640", "the sampler of INT8 calibration images", INT8),
    ("--int8-sample-height", "384", "the sampler of INT8 calibration images", INT8),
    ("--web-preview-run-id", "5f0b7b9e-3c1a-4d53-9e3b-0d8f3a1b2c4d", "a browser's preview session",
     "leave it out: a preview of this program is --enable-sinks=RENDER"),
    ("--source-render-window-ids", "1,2", "the cameras' own render windows",
     "write each camera as a channel of --ui-preview-windows, source0:WINDOW"),
    ("--tiledtext", None, "the tiled display's labels", "leave it out: this program's graph has no tiled display"),
    ("--dump-pipeline-dot", None, "a dot file of the pipeline", "leave it out"),
    ("--gpu-id", "0", "the NVIDIA application's option for the device", DEVICE),
    ("--input-uri", "file:///a.mp4", "one stream by its address", A_GAME),
]
# The letters one of the two option tables does not have.
LETTERS = [
    ("-p", "a=b", "the NVIDIA application's letter for a launch's options", OPTIONS),
    ("-e", "URI-MULTIPLE", "the NVIDIA application's letter for a launch's sources",
     "write --enable-sources=URI-MULTIPLE"),
    ("-k", "FAKE", "the NVIDIA application's letter for a launch's sinks", "write --enable-sinks=SINKS"),
    ("-x", "0", "the NVIDIA application's letter for the device", DEVICE),
    ("-d", None, "the NVIDIA application's letter for a dot file of the pipeline", "leave it out"),
    ("-i", "file:///a.mp4", "the NVIDIA application's letter for one stream by its address", A_GAME),
]
QUESTIONS = ["--help", "-h", "-?", "--help-all", "--help-gst", "--version", "-v", "--version-all",
             "--benchmark-backend", "--program-batch-capabilities"]
ENDS_OPTIONS = "leave it out: every word of a launch's line is an option or an option's value"
NUMBER = "write it in decimal digits with no nought before them"
SOURCES = ("named", "a line that does not name its sources", "write --enable-sources=URI-MULTIPLE")
DISCARDS = "leave FAKE out: it adds nothing to a launch that writes an archive"
PANORAMAS = ("leave it out: Program's preview has the size its settings give; the panorama's line is "
             "--stitching-calibration-only")
INTERVAL = ("a preview and the sink that discards beside a detector that passes frames by "
            "(pipeline.primary-gie.interval with RENDER and FAKE)")
RINK_MAP = ("the output's rink map by settings that do not resolve (Invalid output.rink-map size, position or "
            "pool-frames (2..32))")
TIME_LIMIT = "write --time-limit=SECONDS"
CLIP = "write a --clip-end-time behind the launch's start, and a --time-limit that covers the clip or none"
STRUCTURAL = "ds_hockey_app_config.yaml"
OWN_ROOT = "start the desktop or the launch with HM_CONFIG_ROOT=%s, this program's own directory"


def another_structural_file(case):
    """A copy of the structural file under the case's own directory: a file of the launch's own."""
    copy = case.root / "structural" / STRUCTURAL
    copy.parent.mkdir(exist_ok=True)
    shutil.copyfile(case.context.structural, copy)
    return copy


def own_configs(context):
    """The program's own configuration directory, as the application names it: the real directory of the
    structural file a launch that names none reads."""
    return Path(os.path.realpath(context.structural.parent))


def files_below(directory):
    """Every file below a directory, by its name below it, in the order of the names."""
    names = []
    for place, _, files in os.walk(directory, followlinks=True):
        names += [os.path.relpath(os.path.join(place, name), directory) for name in files]
    return sorted(names)


def another_root(case):
    """A copy of the configuration's directory: another root, every file of which is another file."""
    root = case.root / "configs"
    if not root.exists():
        shutil.copytree(own_configs(case.context), root)
    return root


def root_of_links(case, name, lacking=()):
    """A view of the program's own directory: a link to each of its files but those of `lacking`, under
    directories of the root's own. A test's runfiles are such a root."""
    own, root = own_configs(case.context), case.root / name
    if not root.exists():
        for file in files_below(own):
            if file not in lacking:
                (root / file).parent.mkdir(parents=True, exist_ok=True)
                (root / file).symlink_to(own / file)
    return root


def root_is_none(what):
    """The application's answer to a root that is no view of its own directory, by the first file of the
    program's own directory."""
    def answer(case):
        own = own_configs(case.context)
        return ("named", "a configuration root %s (HM_CONFIG_ROOT)" % (what % files_below(own)[0]), OWN_ROOT % own)
    return answer


def root_lacks_a_file(case):
    """The application's answer to a root that lacks the first of its files, on a line that names no
    structural file."""
    own = own_configs(case.context)
    return ("named", "a configuration root without this program's %s, on a line that names no structural file "
                     "(HM_CONFIG_ROOT)" % files_below(own)[0],
            "name the root's %s with --cfg-file, or %s" % (STRUCTURAL, OWN_ROOT % own))


def clip_end(start, seconds=1):
    return "--clip-end-time=%g" % (float(start) + seconds)


def forms():
    """Every refused form, once."""
    rows = [
        Form("benchmark_stitching", lambda case: made(case.line("FAKE", "--benchmark-stitching", limit="-t=1")),
             ("ends",), ("named", "the AMD launcher's own stitching benchmark (--benchmark-stitching)",
                         "write --benchmark-stitching-only, which measures this program's graph")),
        Form("launchers_letter", lambda case: made(case.line("FAKE", "-o", "stitching.blend_mode=laplacian")),
             ("plays",), ("named", "the AMD launcher's letter for a launch's options (-o)", OPTIONS)),
        Form("no_sources", lambda case: made(case.line("FAKE", sources=False)), ("plays",), SOURCES),
        Form("discards_beside_archives", lambda case: made(case.line("FAKE,ENCODE_FILE")), ("plays",),
             ("named", "the sink that discards beside archives (--enable-sinks=ENCODE_FILE,FAKE)", DISCARDS)),
        Form("discards_beside_a_preview_and_archives",
             lambda case: made(case.line("RENDER,FAKE,ENCODE_FILE"), env=OFFSCREEN), ("plays",),
             ("named", "the sink that discards beside a preview and archives (--enable-sinks=ENCODE_FILE,FAKE,RENDER)",
              DISCARDS)),
        Form("benchmark_by_a_clips_end",
             lambda case: made(case.line("FAKE", "--benchmark-detection", clip_end(case.context.start), limit=None)),
             ("ends",), ("named", "a benchmark's duration by a clip's end (--clip-end-time)",
                         "write --time-limit=SECONDS")),
        Form("structural_file", lambda case: made(case.line("FAKE", "-c", str(another_structural_file(case)))),
             ("plays",), ("stands", "a structural file of the launch's own (--cfg-file ")),
        Form("interval_beside_a_preview",
             lambda case: made(case.line("RENDER,FAKE", "--options=pipeline.primary-gie.interval=2"), env=OFFSCREEN),
             ("held", "AMD Program currently requires pipeline.primary-gie.interval=0"), ("stands", INTERVAL)),
        Form("croppers_map_for_its_crop",
             lambda case: made(case.line(), settings={"pipeline": {"hmplaycropper": {"properties": {"no-crop": 1}}}}),
             ("plays",),
             ("named", "the cropper's own property map for its crop (pipeline.hmplaycropper.properties.no-crop)",
              "write apply_camera.crop_output_image, or pipeline.hmplaycropper.no-crop")),
        Form("croppers_map_for_its_size",
             lambda case: made(case.line(), settings={
                 "pipeline": {"hmplaycropper": {"private-properties": {"output_width": 1920}}}}),
             ("plays",),
             ("named", "the cropper's own property map for its size "
                       "(pipeline.hmplaycropper.private-properties.output_width)",
              "write video_out.output_width and video_out.output_height")),
        Form("rink_map_of_another_line",
             lambda case: made(case.line(stage=True), settings={"output": {"rink-map": {"size": "huge"}}}),
             ("plays",), ("named", RINK_MAP, "correct output.rink-map: the application resolves it for this line too")),
        Form("stitchers_preview_sink",
             lambda case: made(case.line(), settings={"pipeline": {"hmstitcher": {"ui-preview": 1}}}), ("plays",),
             ("named", "the stitcher's own preview sink (pipeline.hmstitcher.ui-preview)",
              "take the key out of the settings: --stitching-calibration-only with --enable-sinks=RENDER shows the "
              "panorama")),
        # A configuration root that is no view of the program's own directory: a copy of it, named by its first
        # file; and links to all of its files but the first, on a line that names no structural file. (The
        # same links under a line that names the root's structural file are played: root_of_links.)
        Form("another_root", lambda case: made(case.line(), env={"HM_CONFIG_ROOT": str(another_root(case))}),
             ("plays",), root_is_none("whose %s is another file than this program's own")),
        Form("another_roots_link",
             lambda case: made(case.line(), env={"HM_CONFIG_ROOT": str(
                 root_of_links(case, "part-configs", lacking=files_below(own_configs(case.context))[:1]))}),
             ("plays",), root_lacks_a_file),
        # What the application ends a launch for itself. The launcher plays most of it, and ends a benchmark
        # without a duration and a clip that does not fit before it claims the game.
        Form("stitching_benchmark_without_a_limit",
             lambda case: made(case.line("FAKE", "--benchmark-stitching-only", limit=None)), UNKNOWN,
             ("named", "the stitching benchmark without a time limit (--benchmark-stitching-only)", TIME_LIMIT)),
        Form("detection_benchmark_without_a_limit",
             lambda case: made(case.line("FAKE", "--benchmark-detection", limit=None)),
             ("parser", "A benchmark requires FAKE output and a finite video duration"),
             ("named", "the detection benchmark without a time limit (--benchmark-detection)", TIME_LIMIT)),
        Form("clip_before_its_start", lambda case: made(case.line("FAKE", clip_end(case.context.start, -1))),
             ("main", "--clip-end-time must be later than --start-time"),
             ("named", "a clip both programs end a launch for (--clip-end-time must be later than --start-time)",
              CLIP)),
        Form("limit_shorter_than_the_clip",
             lambda case: made(case.line("FAKE", clip_end(case.context.start, 2), limit="-t=1")),
             ("main", "--time-limit ends before --clip-end-time"),
             ("named", "a clip both programs end a launch for (--time-limit ends before --clip-end-time)", CLIP)),
        Form("pace_as_a_number", lambda case: made(case.line("FAKE", "--options=playback.realtime=0")), ("plays",),
             ("like", "a pace the application does not read (playback.realtime: Invalid playback settings: ",
              "): write playback.realtime as true or false")),
        Form("converter_by_an_option",
             lambda case: made(case.line("FAKE", "--options=runtime.video_converter=nvvideoconvert")), ("plays",),
             ("named", "the video converter by an option of the line (--options=runtime.video_converter: Video "
                       "converter selection must be set in YAML config files)",
              "leave it out: this program has one converter, for both of the names a settings file can hold")),
        Form("configuration_not_completed",
             lambda case: made(case.line("FAKE", "--options=pipeline.application.complete-configuration=0")),
             ("plays",),
             ("named", "a launch whose configuration is not completed (pipeline.application.complete-configuration "
                       "is nought or not there)",
              "leave the key as the bundled structural file has it, 1: without it the application reads no game, "
              "neither its cameras nor its calibration")),
        Form("memory_profile_that_is_none",
             lambda case: made(case.line("FAKE", "--options=runtime.gpu_memory_profile=tiny")),
             ("held", "runtime.gpu_memory_profile must be auto, low, or standard (got 'tiny')"),
             ("named", "a memory profile that is none (runtime.gpu_memory_profile must be auto, low, or standard "
                       "(got 'tiny'))", "write auto, low or standard")),
        Form("two_tiles_with_another_batch",
             lambda case: made(case.line("FAKE", "--options=pipeline.primary-gie.tiled-inference.enable=1",
                                         "--options=pipeline.primary-gie.batch-size=4", stage=True)), ("plays",),
             ("named", "two tiles with a batch size that is not two (pipeline.primary-gie.batch-size=4: Two-tile "
                       "inference requires primary-gie.batch-size=2)",
              "write 2, or leave the batch size out: two tiles choose it")),
        Form("tiled_display_switched_on",
             lambda case: made(case.line("FAKE", "--options=pipeline.tiled-display.enable=1")), ("plays",),
             ("named", "the sample application's tiled display (pipeline.tiled-display.enable=1)",
              "leave it at 0, as the bundled structural file has it: this program plays one Program picture and has "
              "no tiler")),
        Form("scaled_to_nought", lambda case: made(case.line("RENDER", "--show-scaled=0", stage=True), env=OFFSCREEN),
             ("plays",), ("named", "a window scaled to nought (--show-scaled=0)",
                          "write --enable-sinks=FAKE, which plays into no window")),
        Form("scaled_on_programs_line", lambda case: made(case.line("RENDER", "--show-scaled=0.5"), env=OFFSCREEN),
             ("parser", "--show-scaled requires"),
             ("named", "the panorama's scaled window on a line that is not the panorama's (--show-scaled)",
              PANORAMAS)),
        Form("scaled_without_the_render_sink", lambda case: made(case.line("FAKE", "--show-scaled=0.5", stage=True)),
             ("plays",), ("named", "the panorama's scaled window without the render sink (--show-scaled)",
                          "write --enable-sinks=RENDER beside it")),
        # What the two option tables do not read alike. The launcher's parser reads each in its own way.
        Form("ends_the_options", lambda case: made(case.line() + ["--"]), ("either",),
             ("named", "the word that ends a line's options (--)", ENDS_OPTIONS)),
        Form("a_word_of_its_own", lambda case: made(case.line() + ["stray"]),
             ("parser", "Unexpected positional argument"),
             ("named", "a word that is neither an option nor an option's value (stray)", "write it as --name=value")),
        Form("letters_in_a_group", lambda case: made(case.line() + ["-ft=0.25"]), ("either",),
             ("named", "letters in a group, or a letter with its value attached (-ft=0.25)",
              "write each option as a word of its own, and its value as --name=value")),
        Form("a_value_that_begins_with_a_dash", lambda case: made(case.line() + ["--label", "-x"]), ("either",),
             ("named", "a value that begins with a dash as a word of its own (--label -x)", "write --label=-x")),
        Form("a_flag_given_a_value", lambda case: made(case.line() + ["--stitching-calibration-only=1"]), ("either",),
             ("named", "a flag that is given a value (--stitching-calibration-only=1)",
              "write --stitching-calibration-only")),
        Form("a_number_with_a_nought", lambda case: made(case.line() + ["--progress-ui", "--progress-ui-lines=010"]),
             ("either",), ("named", "a number the two option tables do not read alike (--progress-ui-lines=010)",
                           NUMBER)),
        Form("the_game_twice", lambda case: made(case.line() + ["-g", case.game.name]), ("either",),
             ("named", "the game named twice (--game-id)", "name it once")),
    ]
    for option, value, what, write in NVIDIAS:
        rows.append(Form("option_" + option[2:].replace("-", "_"),
                         lambda case, option=option, value=value: made(
                             case.line() + ([option + "=" + value] if value else [option])),
                         UNKNOWN, ("named", "%s (%s)" % (what, option), write)))
    for letter, value, what, write in LETTERS:
        rows.append(Form("letter_" + letter[1:],
                         lambda case, letter=letter, value=value: made(
                             case.line() + ([letter, value] if value else [letter])),
                         UNKNOWN, ("named", "%s (%s)" % (what, letter), write)))
    for question in QUESTIONS:
        rows.append(Form("question_" + (re.sub(r"[^a-z]+", "_", question).strip("_") or "mark"),
                         lambda case, question=question: made(case.line() + [question]), ("answers",),
                         ("named", "a question among a launch's words (%s)" % question, "ask it alone")))
    return rows


def form_case(context, form):
    """One refused form, launched once, held to the program's own answer."""
    case = Case(context, form.name)
    launch = form.make(case)
    case.configure(launch["settings"])
    before = listing(case.game)
    run = case.launch(launch["line"], env=launch["env"])
    answer = form.one if context.application else form.launcher
    if callable(answer):
        answer = answer(case)
    kind, tail, told = answer[0], run.text[-3000:], []
    played = bool(COMPLETE.search(run.text)) or "HSTREAM_AMD_FRAME " in run.text
    if kind == "plays":
        case.played(run)
    elif kind == "ends":
        assert run.code == 0, (form.name, "the status of a launch that ends well", run.code, tail)
        assert "MIOpen Error" not in run.text, (form.name, "MIOpen could not keep its kernels")
    elif kind == "parser":
        assert run.code == 1, (form.name, "the status of a line the parser turns down", run.code, tail)
        assert answer[1] in run.text, (form.name, "the parser's words", answer[1], tail)
        assert not played, (form.name, "a line the parser turned down played")
        after = listing(case.game)
        assert after == before, (form.name, "a line the parser turned down changed the game", moved(before, after))
    elif kind in ("main", "held"):
        assert run.code == 1, (form.name, "the status of a launch the launcher's main ends", run.code, tail)
        assert answer[1] in run.text, (form.name, "the main's words", answer[1], tail)
        assert not played, (form.name, "a launch the launcher's main ended played")
        after = listing(case.game)
        told = moved(before, after)
        assert but_for_journals(after, kind == "held") == but_for_journals(before, kind == "held"), (
            form.name, "a launch the launcher's main ended changed the game", told)
    elif kind == "answers":
        assert run.code in (0, 1) and not played, (form.name, "the parser's own answer", run.code, tail)
        assert ("Usage:" in run.text) if run.code == 0 else ("Unknown option" in run.text), (
            form.name, "the option table, or an option nobody knows", run.code, tail)
        after = listing(case.game)
        assert after == before, (form.name, "a word the parser answered changed the game", moved(before, after))
    elif kind == "either":
        assert run.code in (0, 1), (form.name, "the launcher's own reading of the form", run.code, tail)
        if run.code == 0:
            case.played(run)
        else:
            assert not played, (form.name, "a launch that failed played")
    else:
        assert run.code == REFUSED_LAUNCH, (form.name, "the status of a refused launch", run.code, tail)
        assert not played, (form.name, "a refused launch played")
        if kind == "named":
            assert run.text == not_taken(answer[1], answer[2]), (form.name, "the one line of a form not taken", tail)
        elif kind == "like":
            begins = "The AMD application does not take " + answer[1]
            ends = "%s (%s)\n" % (answer[2], START_UP)
            assert run.text.startswith(begins) and run.text.endswith(ends) and run.text.count("\n") == 1, (
                form.name, "the one line of a form not taken, around another library's words", tail)
        else:
            lines = run.text.splitlines()
            assert len(lines) == 1 and answer[1] in lines[0] and lines[0].endswith("(%s)" % START_UP), (
                form.name, "the one line, in the words that stand", tail)
        after = listing(case.game)
        assert after == before, (form.name, "a refused launch changed the game", moved(before, after))
    case.close()
    return dict(case=form.name, role=context.role, answer=kind, status=run.code, **({"moved": told} if told else {}))


def runner_variable_case(context, name):
    """A launch under the launcher's runner variable, three values."""
    case = Case(context, name)
    told = {}
    for value, says in context.answers["runner"].items():
        run = case.launch(case.line(), env={RUNNER: value})
        if says is None:
            assert run.code == 1 and RUNNER_REFUSED in run.text, (
                name, "a word that names no runner is refused", value, run.code, run.text[-2000:])
            assert not COMPLETE.search(run.text), (name, "a refused launch played", value)
            told[value] = "refused"
            continue
        case.played(run, " under " + value)
        assert run.text.count(RUNNER_RECORD) == (1 if says == RUNNER_RECORD else 0), (
            name, "the launcher's record of its runner", value, run.text[-2000:])
        ignored = RUNNER_IGNORED % value
        assert run.text.count(ignored) == (1 if says == ignored else 0), (
            name, "the line of a variable that is ignored", value, run.text[-2000:])
        told[value] = "plays"
    case.close()
    return dict(case=name, role=context.role, **told)


def forced_letter_case(context, name):
    """`-f` as a word of its own, on the panorama's line: the alignment is made again, and the panorama played.
    The line is the panorama's because a forced calibration retires the scoreboard's corners, and Program's
    line then asks for them at its first picture, where a case has nobody to answer. The game is one whose
    calibration frames nobody selected: a saved frame plan binds a solve to the frames it retained, and a
    copy of a game's saved state holds the plan without them, which neither program solves from."""
    case = Case(context, name)
    settings = case.state / "config.yaml"
    saved = yaml.safe_load(settings.read_text())
    for key in ("calibration_frame_selection", "calibration_frame_inputs_fingerprint"):
        (saved.get("stitching") or {}).pop(key, None)
    settings.write_text(yaml.safe_dump(saved, sort_keys=False))
    project = case.state / "hm_project.pto"
    before = project.stat().st_mtime_ns
    run = case.launch(case.line("FAKE", "-f", stage=True))
    case.played(run)
    assert run.text.count(CALIBRATED) >= 1, (name, "the forced calibration's completion", run.text[-3000:])
    assert project.stat().st_mtime_ns != before, (name, "the alignment was not made again")
    case.close()
    return dict(case=name, role=context.role, calibrated=True)


def window(context, case, ratio):
    """The size of the panorama's own window at one ratio, as the program of the role says it. The line is the
    desktop's for that window, which writes `--show` before the ratio."""
    line = case.line("RENDER", "--show", "--show-scaled=%g" % ratio, limit="-t=2", stage=True)
    if context.answers["window"] == "record":
        run = case.launch(line, env=OFFSCREEN)
        sizes = STITCHED_WINDOW.findall(run.text)
    else:
        picture = case.root / ("window-%g.png" % ratio)
        run = case.launch(line, env=OFFSCREEN, tell=[
            ("HSTREAM_AMD_FRAME ", "@capture-preview-frame main %s\n" % picture)])
        sizes = CAPTURED.findall(run.text)
    case.played(run, " at %g" % ratio)
    assert len(sizes) == 1, (case.name, "the window's size, said once", ratio, sizes, run.text[-3000:])
    return int(sizes[0][0]), int(sizes[0][1])


def show_scaled_case(context, name):
    """The panorama in a window of its own, scaled: half the ratio gives half the window. The two ratios are a
    fifth and a tenth. The application's window is read where its preview is captured, and the application
    saves a captured picture at no more than 1600 by 900 (PipelineApp.cpp, save_preview_frame): a window
    above that is not read from its capture, and the panorama of two 8K cameras at a ratio of a quarter is
    one."""
    case = Case(context, name)
    whole, half = window(context, case, 0.2), window(context, case, 0.1)
    for size in (whole, half):
        assert size[0] > 0 and size[1] > 0 and size[0] % 2 == 0 and size[1] % 2 == 0, (name, "an even size", size)
    captured = context.answers["window"] != "record"
    assert abs(half[0] * 2 - whole[0]) <= 4 and abs(half[1] * 2 - whole[1]) <= 4, (
        name, "half the ratio gives half the window", whole, half,
        "a capture is saved at no more than %d by %d" % SAVED_AT_MOST if captured else "the launcher's record")
    case.close()
    return dict(case=name, role=context.role, whole=list(whole), half=list(half))


def root_of_links_case(context, name):
    """A configuration root that is a view of the program's own directory. Under links to all of the
    program's files but the first, with the root's structural file named, as a desktop under the build
    tool's test runner names its own: both programs play. Under a whole tree of links, on a line that names
    no structural file: both play."""
    case = Case(context, name)
    own = own_configs(context)
    files = files_below(own)
    assert len(files) > 2 and STRUCTURAL in files[1:], (name, "the program's own directory", files[:6])
    part = root_of_links(case, "part-configs", lacking=files[:1])
    run = case.launch(case.line("FAKE", "-c", str(part / STRUCTURAL)), env={"HM_CONFIG_ROOT": str(part)})
    case.played(run, " under a view with its structural file named")
    whole = root_of_links(case, "whole-configs")
    run = case.launch(case.line(), env={"HM_CONFIG_ROOT": str(whole)})
    case.played(run, " under a whole tree of links")
    case.close()
    return dict(case=name, role=context.role, files=len(files), lacking=files[0])


SPECIAL = {"runner_variable": runner_variable_case, "forced_letter": forced_letter_case,
           "show_scaled": show_scaled_case, "root_of_links": root_of_links_case}
CASES = list(SPECIAL) + [form.name for form in forms()]


def play_case(context, name):
    if name in SPECIAL:
        return SPECIAL[name](context, name)
    for form in forms():
        if form.name == name:
            return form_case(context, form)
    raise AssertionError(("no such case", name, CASES))


def main(arguments):
    if not arguments:
        print(__doc__, file=sys.stderr)
        return 2
    cli, words = os.path.abspath(arguments[0]), arguments[1:]
    # The role is the flag, not read from the program: the build file pairs each program with its flag.
    application = "--one" in words
    cases = [word for word in words if not word.startswith("--")] or CASES
    source = Path(os.environ["HM_GAME_DIR"]) / os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    with tempfile.TemporaryDirectory(prefix="amd-line-forms-") as directory:
        context = Context(cli, application, source, start, directory)
        for name in cases:
            print(json.dumps(play_case(context, name)), flush=True)
    print(json.dumps(dict(played=len(cases), role=context.role)), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
