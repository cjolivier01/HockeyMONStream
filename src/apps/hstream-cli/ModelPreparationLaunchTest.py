#!/usr/bin/env python3
"""The built hstream-cli, launched as far as the preparation of its models with configurations this test
writes: what the launch's one preparation does to a detector and to the player models, in that order, what a
launch says where a model is not there, which detector the two memory profiles take, where the player models'
word goes under a desktop and without one, what an interrupt does while a builder runs, and what the sampler's
two launches answer where there is nothing to sample.

    ModelPreparationLaunchTest.py CLI BASELINE

model_preparation_test and low_memory_detector_test hold NVIDIA's side of ModelPreparation.h by itself. This
holds the places of the application's own files that ask it, in the program that is built.

No launch builds an engine, fetches a model or plays a picture. A detector's model is a few bytes that say
they are an ONNX model: the preparation stages it and names the engine DeepStream would build, and the launch
ends before its graph is made, at the player models. Their native builder is a script of this test, beside
the program, which answers the one question the preparation asks before it fetches a model; the fetch then
fails at once, because the launch is given a proxy that is not there. A host needs DeepStream's plugins and a
CUDA device that answers, and no game. Most launches open the device for a moment: GStreamer's plugin scanner,
which each of them starts for its own registry, loads DeepStream's plugins and makes most of the opens, and a
detector's preparation asks the device's name. Where CUDA finds no device the launches that prepare a detector
end at that question, and the test fails.

A launch finds its tree, and the builder, from where its program is. So a tree is made under TEST_TMPDIR, with
a hard link to one copy of CLI where a Bazel output tree has the program, links to the build's own plugins and
libraries, and the configuration files of BASELINE's directory. Nothing of the build is changed. Each launch
gets an environment made from nothing, with a home, settings, state, cache, TensorRT cache and games directory
of its own.
"""
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

# The six files a launch from a Bazel output tree has to find beside its program.
ARTIFACTS = (
    "src/gst-plugins/gst-dsxvideoconvert/libgstdsxvideoconvert.so",
    "src/gst-plugins/gst-fieldmask/libnvdsgst_dsfieldmask.so",
    "src/gst-plugins/gst-player-analytics/libgsthmplayeranalytics.so",
    "src/gst-plugins/gst-playtracker/libgstplaytracker.so",
    "src/gst-plugins/gst-videoprep/libnvdsgst_videoprep.so",
    "src/libs/nvdsinfer_custom_impl_Yolo/libnvdsinfer_custom_impl_Yolo.so",
)

# The stages of the structural configuration, each off unless a case turns it on.
STAGES = ("primary-gie", "hmstitcher", "ds-playtracker", "player-analytics", "ds-fieldmask", "tracker", "hmplaycropper")

# What a launch says when its graph is built and does not start. No launch of this test gets that far.
NOT_STARTED = "Failed to set pipeline to PAUSED"

# The longest one launch may take. All of them together take a fraction of it.
LAUNCH_SECONDS = 120

# The option that names a launch's memory profile.
PROFILE = "runtime.gpu_memory_profile="

# A launch with no game: one camera whose recording is not there, into a sink that discards.
DOCUMENT = """application:
  stage: 0
tiled-display:
  enable: 0
  rows: 1
  columns: 1
  width: 256
  height: 144
streammux:
  width: 256
  height: 144
  batch-size: 2
  live-source: 0
  batched-push-timeout: 40000
  buffer-pool-size: 8
  num-surfaces-per-frame: 1
  gpu-id: 0
sink0:
  enable: 1
  sink-id: 0
  type: 1
  sync: 0
  source-id: 0
  gpu-id: 0
source0:
  enable: 1
  type: 2
  uri: file://{directory}/no-such-recording.mp4
  source-id: 0
  gpu-id: 0
  cuda-memory-type: 0
"""

# The player models' native builder, as far as a preparation asks it before it fetches a model: its runtime's
# identity. It writes down that it was asked, and with BUILDER_WAITS set it then waits to be ended.
BUILDER = """#!/bin/sh
echo "$$ $*" >> "$BUILDER_LOG"
if [ -n "$BUILDER_WAITS" ]; then exec sleep 300; fi
for argument in "$@"; do
  if [ "$argument" = --runtime-info ]; then
    echo '{"tensorrt_version":"10.3.0","tensorrt_build_version":30,"cuda_runtime_version":12060,"gpu_name":"Test GPU","compute_capability":"8.7"}'
    exit 0
  fi
done
echo "the test's builder is asked to build" >&2
exit 42
"""

failures = 0


def expect(condition, message):
    global failures
    if not condition:
        failures += 1
        print("FAILED: %s" % message, file=sys.stderr)
    return condition


def expect_equal(actual, wanted, message):
    return expect(actual == wanted, "%s\n  got    %r\n  wanted %r" % (message, actual, wanted))


def varint(value):
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        out.append(byte | (0x80 if value else 0))
        if not value:
            return bytes(out)


def model_bytes(description):
    """A file that says it is an ONNX model and holds no graph."""
    text = description.encode()
    return varint(1 << 3) + varint(8) + varint((6 << 3) | 2) + varint(len(text)) + text + varint((7 << 3) | 2) + varint(0)


def inference(model, mode):
    """A detector's inference file: its model, an engine that is not there, and its precision."""
    return ("property:\n  onnx-file: %s\n  model-engine-file: no-such.engine\n  batch-size: 1\n  gpu-id: 0\n"
            "  network-mode: %d\n" % (model, mode))


class Launch:
    """What one launch came to: its status, what it printed, and where its private directories are."""

    def __init__(self, name, status, output, messages, directory):
        self.name, self.status, self.output, self.messages, self.directory = name, status, output, messages, directory

    def said(self, text):
        return any(text in line for line in self.output + self.messages)

    def lines(self, pattern):
        expression = re.compile(pattern)
        return [line for line in self.output + self.messages if expression.fullmatch(line)]

    def describe(self):
        return "%s: status %s\n  output %r\n  messages %r" % (self.name, self.status, self.output, self.messages)


class Launches:
    def __init__(self, cli, baseline, work):
        self.cli = Path(cli).resolve()
        self.bin = self.cli.parents[3]
        assert self.bin.name == "bin" and self.bin.parents[1].name == "bazel-out", str(self.cli)
        solibs = sorted(self.bin.glob("_solib_*"))
        assert len(solibs) == 1, solibs
        self.solib = solibs[0]
        # The directory as the test was given it: under Bazel that is the files the targets declare.
        self.configs = Path(baseline).absolute().parent
        self.baseline = Path(baseline).read_text()
        self.work = work
        self.copy = work / "hstream-cli"
        shutil.copy2(self.cli, self.copy)
        self.count = 0
        self.program = self.tree("tree")

    def detector(self):
        """The inference file the baseline names for the detector: a launch whose configuration names none
        takes it, relative to its structural file's directory."""
        match = re.search(r"\n  primary-gie:\n    config-file: (\S+\.yaml)\n", self.baseline)
        assert match, "the baseline names the detector's inference file"
        return match.group(1)

    def tree(self, name):
        """A Bazel output tree with a source root, its configuration files, the program and, beside it, the
        test's builder. Returns the program in the tree."""
        root = self.work / name / "root"
        out = root / "bazel-out" / self.bin.parent.name / "bin"
        (root / "configs").mkdir(parents=True)
        (root / "MODULE.bazel").touch()
        for entry in self.configs.iterdir():
            (root / "configs" / entry.name).symlink_to(entry.resolve())
        program = out / "src/apps/hstream-cli/hstream-cli"
        program.parent.mkdir(parents=True)
        os.link(self.copy, program)
        builder = program.parent / "player-model-builder"
        builder.write_text(BUILDER)
        builder.chmod(0o755)
        for artifact in ARTIFACTS:
            (out / artifact).parent.mkdir(parents=True, exist_ok=True)
            (out / artifact).symlink_to(self.bin / artifact)
        (out / self.solib.name).symlink_to(self.solib)
        return program

    def directory(self, name):
        """The private directories of the launch `name`, made, and the file its builder writes to."""
        directory = self.work / name
        for key in ("home", "config", "state", "cache", "tmp", "tensorrt", "games", "configuration"):
            (directory / key).mkdir(parents=True, exist_ok=True)
        return directory

    def environment(self, directory, more=None):
        variables = {
            "HOME": str(directory / "home"),
            "PATH": "/usr/bin:/bin",
            "USER": "launch",
            "LOGNAME": "launch",
            "LANG": "C.UTF-8",
            "XDG_CONFIG_HOME": str(directory / "config"),
            "XDG_STATE_HOME": str(directory / "state"),
            "XDG_CACHE_HOME": str(directory / "cache"),
            "TMPDIR": str(directory / "tmp"),
            "CUDA_CACHE_PATH": str(directory / "cuda-cache"),
            "HSTREAM_TENSORRT_CACHE_DIR": str(directory / "tensorrt"),
            "HM_GAME_DIR": str(directory / "games"),
            # One registry for the launches of one tree, or each would scan every plugin again.
            "HSTREAM_GST_REGISTRY_DIR": str(self.program.parents[7] / "registry"),
            # A fetch ends at once: nothing listens there.
            "HTTP_PROXY": "http://127.0.0.1:1",
            "HTTPS_PROXY": "http://127.0.0.1:1",
            "BUILDER_LOG": str(directory / "builder.log"),
        }
        variables.update(more or {})
        return variables

    def start(self, directory, arguments, environment=None):
        self.count += 1
        return subprocess.Popen(
            [str(self.program)] + arguments, env=self.environment(directory, environment), cwd=str(directory),
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE)

    def finish(self, name, process, directory, arguments):
        try:
            output, messages = process.communicate(timeout=LAUNCH_SECONDS)
        except subprocess.TimeoutExpired:
            # A launch that does not end is the test's end: every other launch would wait as long.
            process.kill()
            output, messages = process.communicate()
            print("FAILED: %s: the launch did not end in %d s: %s\n  output %r\n  messages %r" % (
                name, LAUNCH_SECONDS, " ".join(arguments), output.decode(errors="replace").splitlines(),
                messages.decode(errors="replace").splitlines()), file=sys.stderr)
            print("FAILED")
            sys.exit(1)

        # The application's own lines carry `<function:line>`: the line is the source's, not the launch's.
        def lines(text):
            return [re.sub(r"<(\w+):\d+>", r"<\1>", line) for line in text.decode(errors="replace").splitlines()
                    if line.strip() and not line.startswith(("HStream diagnostics: ", "HSTREAM_TIMING "))
                    and "gst-plugin-scanner" not in line]
        launch = Launch(name, process.returncode, lines(output), lines(messages), directory)
        print("launch %s: status %s, %d lines of output and %d of messages" % (
            name, launch.status, len(launch.output), len(launch.messages)))
        return launch

    def arguments(self, directory, on=(), options=()):
        (directory / "configuration/launch.yml").write_text(DOCUMENT.replace("{directory}", str(directory)))
        stages = ["pipeline.%s.enable=%d" % (stage, stage in on) for stage in STAGES]
        # The standard memory profile, unless a case names one: the automatic one follows the host's device.
        profile = [] if any(option.startswith(PROFILE) for option in options) else [PROFILE + "standard"]
        return ["-c", str(directory / "configuration/launch.yml"), "--enable-sources=URI", "--enable-sinks=FAKE",
                "--options=" + ",".join(stages + profile + list(options))]

    def launch(self, name, on=(), options=(), environment=None, files=None):
        """Starts the program on a configuration with no game and waits for its end. `files` are written into
        the structural file's directory first."""
        directory = self.directory(name)
        for file, content in (files or {}).items():
            path = directory / "configuration" / file
            path.parent.mkdir(parents=True, exist_ok=True)
            if isinstance(content, bytes):
                path.write_bytes(content)
            else:
                path.write_text(content)
        arguments = self.arguments(directory, on, options)
        return self.finish(name, self.start(directory, arguments, environment), directory, arguments)

    def answer(self, name, arguments, environment=None):
        """Starts the program with `arguments` alone and waits for its end."""
        directory = self.directory(name)
        return self.finish(name, self.start(directory, arguments, environment), directory, arguments)


# The player models are refused where the tracker is off: a launch whose detector is prepared ends there,
# before its graph is made.
PLAYERS_REFUSED = ["pipeline.player-analytics.pose.enable=1"]
REFUSAL = "FAILED_PRECONDITION: Player analytics and ReID require pipeline.tracker.enable=1"


def staged_engines(launch):
    """The engines a launch said are not in its cache yet, as (directory's name, engine's name)."""
    cache = re.escape(str(launch.directory / "tensorrt"))
    found = []
    for line in launch.output:
        match = re.fullmatch(r'TensorRT engine cache miss: "%s/([^/"]+)/([^/"]+)"' % cache, line)
        if match:
            found.append(match.groups())
    return found


def test_preparation(launches):
    """One preparation: the detector first, staged in the launch's cache, and then the player models, whose
    refusal ends the launch before a graph is made."""
    detector = launches.detector()
    stem = detector[:-len(".yaml")]
    files = {detector: inference("models/detector.onnx", 0), "models/detector.onnx": model_bytes("a detector")}
    launch = launches.launch("prepared", on=["primary-gie", "player-analytics"], options=PLAYERS_REFUSED, files=files)
    engines = staged_engines(launch)
    expect(launch.status == 9 and launch.said(REFUSAL),
           "A launch whose detector is there and whose player models are refused ends with their refusal:\n  %s"
           % launch.describe())
    if expect(len(engines) == 1, "The detector's engine is named once as not in the cache:\n  %s" % launch.describe()):
        directory, engine = engines[0]
        match = re.fullmatch(r"[0-9a-f]{16}-[0-9a-f]{16}-(\w+)", directory)
        if expect(match, "The model's directory in the cache carries two digests and the device's name: %r" % directory):
            device = match.group(1)
            expect_equal(engine, "detector_%s.onnx_b1_gpu0_fp32.engine" % device,
                         "The engine DeepStream would build is named after the staged model and its device")
            cached = launch.directory / "tensorrt" / directory
            expect((cached / ("detector_%s.onnx" % device)).is_file(), "The model is staged in the cache: %s" % cached)
            runtime = sorted(entry.name for entry in cached.glob("*.runtime.yaml"))
            expect(len(runtime) == 1 and re.fullmatch(r"%s\.[0-9a-f]{64}\.runtime\.yaml" % re.escape(stem), runtime[0]),
                   "The runtime inference file is beside it, with its digest in its name: %r" % runtime)
    expect(not launch.said(NOT_STARTED), "No graph is made:\n  %s" % launch.describe())
    position = [index for index, line in enumerate(launch.output) if line.startswith("TensorRT engine cache miss: ")]
    refusal = [index for index, line in enumerate(launch.output + launch.messages) if REFUSAL in line]
    expect(position and refusal, "Both the detector's line and the refusal are printed")

    # A model that is not there: the detector's refusal ends the launch, and the player models are not looked at.
    absent = launches.launch("absent", on=["primary-gie", "player-analytics"], options=PLAYERS_REFUSED,
                             files={detector: inference("models/detector.onnx", 0)})
    wanted = "NOT_FOUND: Configured ONNX model does not exist: %s" % (
        absent.directory / "configuration/models/detector.onnx")
    expect(absent.status == 5 and absent.said(wanted),
           "A launch whose detector's model is not there ends with status 5 and says which:\n  %s" % absent.describe())
    expect(not absent.said(REFUSAL) and not staged_engines(absent) and not absent.said(NOT_STARTED),
           "and neither names an engine, looks at the player models nor makes a graph:\n  %s" % absent.describe())
    expect(not any((absent.directory / "tensorrt").glob("*-*-*")), "and stages nothing in its cache")

    # No model to prepare at all: the launch goes on to its graph, which does not start.
    none = launches.launch("no-models")
    expect(none.status == 13 and none.said(NOT_STARTED) and not staged_engines(none),
           "A launch with no model to prepare builds its graph and ends where it does not start:\n  %s"
           % none.describe())


def test_profiles(launches):
    """The low-memory profile takes the FP16 file of the bundled detector, the standard profile keeps the
    file in force, the automatic profile does the one or the other as it says of the device, and a detector
    the launch names itself is kept."""
    detector = launches.detector()
    stem = detector[:-len(".yaml")]
    files = {
        detector: inference("models/full.onnx", 0),
        stem + "_fp16.yaml": inference("models/half.onnx", 2),
        "own.yaml": inference("models/own.onnx", 0),
        "models/full.onnx": model_bytes("the detector at FP32"),
        "models/half.onnx": model_bytes("the detector at FP16"),
        "models/own.onnx": model_bytes("a detector of the launch's own"),
    }

    def engine_of(name, more):
        launch = launches.launch(
            name, on=["primary-gie", "player-analytics"], options=PLAYERS_REFUSED + more, files=files)
        engines = staged_engines(launch)
        expect(launch.status == 9 and len(engines) == 1,
               "%s: the launch prepares one detector and ends at the player models:\n  %s" % (name, launch.describe()))
        low = [line for line in launch.output if line.startswith("GPU memory profile: low (GPU 0")]
        return (engines[0][1] if engines else None), len(low)

    half, full = r"half_\w+\.onnx_b1_gpu0_fp16\.engine", r"full_\w+\.onnx_b1_gpu0_fp32\.engine"
    low, said = engine_of("profile-low", [PROFILE + "low"])
    expect(low is not None and re.fullmatch(half, low) and said == 1,
           "Under the low-memory profile the bundled detector is prepared from its FP16 file: %r" % low)
    standard, said = engine_of("profile-standard", [PROFILE + "standard"])
    expect(standard is not None and re.fullmatch(full, standard) and said == 0,
           "Under the standard profile it is prepared from the file in force: %r" % standard)
    automatic, said = engine_of("profile-automatic", [PROFILE + "auto"])
    expect(automatic is not None and re.fullmatch(half if said else full, automatic),
           "Under the automatic profile it is prepared from its FP16 file exactly where the launch says that "
           "the device's profile is the low one (said %d times): %r" % (said, automatic))
    own, said = engine_of("profile-low-own", [PROFILE + "low", "pipeline.primary-gie.config-file=own.yaml"])
    expect(own is not None and re.fullmatch(r"own_\w+\.onnx_b1_gpu0_fp32\.engine", own) and said == 1,
           "A detector the launch names itself is kept under the low-memory profile: %r" % own)


def builder_calls(launch):
    log = launch.directory / "builder.log"
    return log.read_text().splitlines() if log.is_file() else []


def test_player_models(launches):
    """The player models' word: a line of standard output on the console, the start-up stage under a desktop.
    The builder is asked for its runtime, and the fetch that follows fails where nothing listens."""
    options = ["pipeline.player-analytics.pose.enable=1"]
    stages = ["player-analytics", "tracker"]
    console = launches.launch("players-console", on=stages, options=options)
    words = console.lines(r"Player models: Downloading .+")
    expect(len(words) == 1 and not console.lines(r"HSTREAM_STARTUP .*"),
           "On the console the player models' word is one line, and no start-up stage is printed:\n  %s"
           % console.describe())
    expect(console.status not in (0, 13) and not console.said(NOT_STARTED),
           "The fetch that follows fails and ends the launch before a graph is made:\n  %s" % console.describe())
    calls = builder_calls(console)
    expect(len(calls) == 1 and "--runtime-info" in calls[0] and "--gpu-id 0" in calls[0],
           "The builder beside the program is asked once, for its runtime on device 0: %r" % calls)

    desktop = launches.launch("players-desktop", on=stages, options=options,
                              environment={"HSTREAM_UI_PARENT_PID": str(os.getpid())})
    stage = desktop.lines(r"HSTREAM_STARTUP stage=models message=.*")
    expect(len(stage) == 2 and stage[0] == "HSTREAM_STARTUP stage=models message=Preparing TensorRT models and engine caches"
           and words and stage[1] == "HSTREAM_STARTUP stage=models message=" + words[0][len("Player models: "):],
           "Under a desktop the stage is announced, and then the player models' word as the stage's message:\n  %s"
           % desktop.describe())
    expect(not desktop.lines(r"Player models: .*"), "and no line of the console's is printed:\n  %s" % desktop.describe())
    expect_equal(desktop.status, console.status, "The launch ends as it does on the console")


def test_interrupt(launches):
    """An interrupt while the builder runs ends the preparation, the builder and the launch."""
    directory = launches.directory("interrupted")
    arguments = launches.arguments(
        directory, on=["player-analytics", "tracker"], options=["pipeline.player-analytics.pose.enable=1"])
    process = launches.start(directory, arguments, {"BUILDER_WAITS": "1"})
    log = directory / "builder.log"
    limit = time.monotonic() + LAUNCH_SECONDS
    while not log.is_file() and process.poll() is None and time.monotonic() < limit:
        time.sleep(0.02)
    asked = log.is_file()
    if asked:
        process.send_signal(signal.SIGINT)
    launch = launches.finish("interrupted", process, directory, arguments)
    if not expect(asked, "The launch gets as far as its builder:\n  %s" % launch.describe()):
        return
    expect(launch.status == 1 and launch.said("CANCELLED: Player model preparation cancelled"),
           "An interrupt while the builder runs ends the launch as cancelled:\n  %s" % launch.describe())
    expect(not launch.said(NOT_STARTED), "No graph is made:\n  %s" % launch.describe())
    builder = int(builder_calls(launch)[0].split()[0])
    gone = False
    for _ in range(250):
        try:
            os.kill(builder, 0)
        except ProcessLookupError:
            gone = True
            break
        time.sleep(0.02)
    expect(gone, "The builder is ended with the preparation (process %d)" % builder)
    staging = [str(entry) for entry in (directory / "home").rglob(".preparing-*")]
    expect(not staging, "Nothing half prepared is left: %r" % staging)


def test_sampler(launches):
    """The sampler's two launches where there is nothing to sample: the verification of a directory, and a
    sampling launch, which gets as far as the sampler's factory."""
    nothing = launches.answer("verify-nothing", ["--int8-sample-verify", str(launches.work / "no-such-samples")])
    expect(nothing.status == 9 and len(nothing.lines(r"FAILED_PRECONDITION: INT8 sampling: .+")) == 1
           and not nothing.output,
           "A directory without its manifest is refused with status 9, on standard error:\n  %s" % nothing.describe())
    samples = launches.work / "samples-no-game"
    samples.mkdir()
    (samples / "samples.json").write_text('{"game": "", "generation": "g", "sources": []}\n')
    game = launches.answer("verify-no-game", ["--int8-sample-verify", str(samples)])
    expect(game.status == 3 and game.messages == ["INVALID_ARGUMENT: A game directory is required"] and not game.output,
           "A manifest whose game is none is refused with status 3, by the game:\n  %s" % game.describe())
    more = launches.answer("verify-more", ["--int8-sample-verify", str(samples), "more"])
    expect(more.status == 13 and more.said("Unknown option --int8-sample-verify")
           and not more.said("A game directory is required"),
           "With an argument more the command line is the option table's, which does not know it:\n  %s"
           % more.describe())

    # A sampling launch with no recording: its graph is made, the factory is asked, and the plan is refused.
    directory = launches.directory("sampling")
    arguments = launches.arguments(directory) + ["--int8-sample-output=" + str(directory / "samples")]
    sampling = launches.finish("sampling", launches.start(directory, arguments), directory, arguments)
    expect(sampling.status == 3 and sampling.said(
        "INVALID_ARGUMENT: INT8 sampling requires 16..256 frames and a recording between 0.1s per sample and 24h"),
           "A sampling launch without a recording ends at the sampler, whose plan is refused:\n  %s"
           % sampling.describe())
    expect(not sampling.said(NOT_STARTED) and not (directory / "samples").exists(),
           "before its graph is started, and no output is made:\n  %s" % sampling.describe())


def main():
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    work = Path(tempfile.mkdtemp(prefix="model-preparation-launch-", dir=os.environ.get("TEST_TMPDIR"))).resolve()
    count = 0
    # An error the test did not foresee is a failed expectation: in a case, and the others still run; in the
    # making of the tree, and no case runs.
    try:
        launches = Launches(sys.argv[1], sys.argv[2], work)
    except Exception as error:  # pylint: disable=broad-except
        expect(False, "The tree could not be made: %s: %s" % (type(error).__name__, error))
    else:
        for case in (test_preparation, test_profiles, test_player_models, test_interrupt, test_sampler):
            try:
                case(launches)
            except Exception as error:  # pylint: disable=broad-except
                expect(False, "%s ended in %s: %s" % (case.__name__, type(error).__name__, error))
        count = launches.count
    if not failures:
        shutil.rmtree(work, ignore_errors=True)
    print("%s: %d launches" % ("FAILED" if failures else "PASSED", count))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
