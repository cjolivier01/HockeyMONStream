#!/usr/bin/env python3
"""The built hstream-cli, launched as far as its graph with configurations this test writes: which factory
each place that asks the factory table gets, and what a launch says where that factory is not there.

    FactoryTableLaunchTest.py CLI BASELINE

factory_table_test holds NVIDIA's side of FactoryTable.h by itself. This holds the places that ask it, in
the program that is built: the demux of an unstitched batch and of a stitched one, with the tiled display
off and with the tiler beside the demux; the field mask's element; the encoder the configurator asks for an
H.264 archive's limits; the converter of a configuration that names none; the analytics element; and the
render sink that makes its own window. GStreamer's own log says which factory each request names
(GST_ELEMENT_FACTORY), in the order of the requests, and the application's dump of the graph it built
(GST_DEBUG_DUMP_DOT_DIR) says what each element is named.

No launch plays a picture. Each names a recording that is not there, so it builds its graph and ends at
the graph's first change of state, or sooner where the case is a factory that is not there. A host needs
DeepStream's plugins and no game. A launch opens the host's NVIDIA device for a moment: the plugin scanner
loads DeepStream's plugins, and the graph is taken towards PAUSED.
The launch that prefers H.264 needs more of the device: the configurator asks the encoder for its limits
there, and on a host whose device gives none that launch makes no pipeline and this test fails.

A launch finds its tree from where its program is. So each kind of tree is made under TEST_TMPDIR, with a
hard link to one copy of CLI where a Bazel output tree has the program, links to the build's own plugins
and libraries, and the configuration files of BASELINE's directory. Nothing of the build is changed. Each
launch gets an environment made from nothing, with a home, settings, state, cache, TensorRT cache and games
directory of its own.
"""
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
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
FIELD_MASK, ANALYTICS, PARSER = ARTIFACTS[1], ARTIFACTS[2], ARTIFACTS[5]

# The stages of the structural configuration, each off unless a case turns it on.
STAGES = ("primary-gie", "hmstitcher", "ds-playtracker", "player-analytics", "ds-fieldmask", "tracker", "hmplaycropper")

# What a launch says when its graph is built and does not start: the recording is not there.
NOT_STARTED = "Failed to set pipeline to PAUSED"

# What the stitcher's bin needs said of a configuration that has no game behind it.
STITCHER = ["pipeline.hmstitcher.properties.high-bit-depth=0"]

failures = 0


def expect(condition, message):
    global failures
    if not condition:
        failures += 1
        print("FAILED: %s" % message, file=sys.stderr)
    return condition


def expect_equal(actual, wanted, message):
    return expect(actual == wanted, "%s\n  got    %r\n  wanted %r" % (message, actual, wanted))


class Launch:
    """What one launch came to: its status, what it printed, the factories it asked GStreamer for, and the
    names of the elements of the graph it built, where it built one whole."""

    def __init__(self, name, status, output, messages, factories, elements):
        self.name, self.status, self.output, self.messages, self.factories = name, status, output, messages, factories
        self.elements = elements

    def said(self, text):
        return any(text in line for line in self.output + self.messages)

    def describe(self):
        return "%s: status %s\n  output %r\n  messages %r\n  factories %r\n  elements %r" % (
            self.name, self.status, self.output, self.messages, self.factories, sorted(self.elements))

    def asks(self, wanted, unwanted=()):
        """Holds that the launch asked for each factory of `wanted` and for none of `unwanted`."""
        for factory in wanted:
            expect(factory in self.factories, "%s did not ask for %s:\n  %s" % (self.name, factory, self.describe()))
        for factory in unwanted:
            expect(factory not in self.factories, "%s asked for %s:\n  %s" % (self.name, factory, self.describe()))

    def names(self, wanted, unwanted=()):
        """Holds that the graph the launch built has an element of each name of `wanted` and none of `unwanted`."""
        for element in wanted:
            expect(element in self.elements,
                   "%s built no element named %s:\n  %s" % (self.name, element, self.describe()))
        for element in unwanted:
            expect(element not in self.elements,
                   "%s built an element named %s:\n  %s" % (self.name, element, self.describe()))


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
        self.work = work
        self.copy = work / "hstream-cli"
        shutil.copy2(self.cli, self.copy)
        self.count = 0

    def tree(self, name, replaced=None):
        """A Bazel output tree with a source root and its configuration files. `replaced` is one of the six
        artifacts: its name then leads to the parser library, a file that is there and is no GStreamer
        plugin, so the factory of that artifact is not registered. Returns the program in the tree."""
        root = self.work / name / "root"
        out = root / "bazel-out" / self.bin.parent.name / "bin"
        (root / "configs").mkdir(parents=True)
        (root / "MODULE.bazel").touch()
        for entry in self.configs.iterdir():
            (root / "configs" / entry.name).symlink_to(entry.resolve())
        program = out / "src/apps/hstream-cli/hstream-cli"
        program.parent.mkdir(parents=True)
        os.link(self.copy, program)
        for artifact in ARTIFACTS:
            (out / artifact).parent.mkdir(parents=True, exist_ok=True)
            (out / artifact).symlink_to(self.bin / (PARSER if artifact == replaced else artifact))
        (out / self.solib.name).symlink_to(self.solib)
        return program

    def launch(self, name, program, document, sinks, on=(), options=(), environment=None):
        """Starts `program` on the configuration `document` and waits for its end."""
        directory = self.work / name
        private = {key: directory / key for key in ("home", "config", "state", "cache", "tmp", "tensorrt", "games")}
        for path in private.values():
            path.mkdir(parents=True, exist_ok=True)
        configuration, log, dumps = directory / "launch.yml", directory / "gstreamer.log", directory / "graphs"
        dumps.mkdir()
        configuration.write_text(document.replace("{directory}", str(directory)))
        stages = ["pipeline.%s.enable=%d" % (stage, stage in on) for stage in STAGES]
        more = [option.replace("{directory}", str(directory)) for option in options]
        arguments = ["-c", str(configuration), "--enable-sources=URI", "--enable-sinks=" + sinks,
                     "--options=" + ",".join(stages + more)]
        variables = {
            "HOME": str(private["home"]),
            "PATH": "/usr/bin:/bin",
            "USER": "launch",
            "LOGNAME": "launch",
            "LANG": "C.UTF-8",
            "XDG_CONFIG_HOME": str(private["config"]),
            "XDG_STATE_HOME": str(private["state"]),
            "XDG_CACHE_HOME": str(private["cache"]),
            "TMPDIR": str(private["tmp"]),
            "HSTREAM_TENSORRT_CACHE_DIR": str(private["tensorrt"]),
            "HM_GAME_DIR": str(private["games"]),
            # One registry for the launches of one tree, or each would scan every plugin again.
            "HSTREAM_GST_REGISTRY_DIR": str(program.parents[7] / "registry"),
            "GST_DEBUG": "GST_ELEMENT_FACTORY:6",
            "GST_DEBUG_NO_COLOR": "1",
            "GST_DEBUG_FILE": str(log),
            "GST_DEBUG_DUMP_DOT_DIR": str(dumps),
        }
        variables.update(environment or {})
        self.count += 1
        process = subprocess.Popen(
            [str(program)] + arguments, env=variables, cwd=str(directory), stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            output, messages = process.communicate(timeout=120)
        except subprocess.TimeoutExpired:
            # A launch that does not end is the test's end: every other launch would wait as long.
            process.kill()
            process.communicate()
            print("FAILED: %s: the launch did not end in 120 s: %s" % (name, " ".join(arguments)), file=sys.stderr)
            print("FAILED")
            sys.exit(1)
        # The application's own lines carry `<function:line>`: the line is the source's, not the launch's.
        def lines(text):
            return [re.sub(r"<(\w+):\d+>", r"<\1>", line) for line in text.decode(errors="replace").splitlines()
                    if line.strip() and not line.startswith(("HStream diagnostics: ", "HSTREAM_TIMING "))
                    and "gst-plugin-scanner" not in line]
        asked = log.read_text(errors="replace") if log.is_file() else ""
        factories = re.findall(r'gstelementfactory: make "([^"]*)"', asked)
        # The graph as it stands when it has been built, before any state: every element's type and name.
        elements = {}
        for dump in sorted(dumps.glob("*ds-app-null.dot")):
            elements.update((element, kind) for kind, element in re.findall(
                r'label="(\w+)\\n([^\\"]+)', dump.read_text(errors="replace")))
        return Launch(name, process.returncode, lines(output), lines(messages), factories, elements)


def groups(tiled, sources, sink, more=""):
    """A configuration: the tiled display's mode, `sources` cameras whose recordings are not there, sink 0 of
    type `sink`, and `more` groups."""
    document = """application:
  stage: 0
tiled-display:
  enable: %d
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
  type: %d
  sync: 0
  source-id: 0
  gpu-id: 0
%s""" % (tiled, sink, "  link-to-demux: 1\n" if tiled == 2 else "")
    for index in range(sources):
        document += """source%d:
  enable: 1
  type: 2
  uri: file://{directory}/no-such-recording-%d.mp4
  source-id: %d
  gpu-id: 0
  cuda-memory-type: 0
""" % (index, index, index)
    return document + more


ARCHIVE = """sink1:
  enable: 1
  sink-id: 1
  type: 3
  container: 2
  output-file: {directory}/archive.mkv
  codec: 2
  enc-type: 0
  sync: 0
  bitrate: 1000000
  profile: 0
  source-id: 0
  gpu-id: 0
"""


def test_demux_and_converter(launches, program):
    """The demux, at both of its places and for both kinds of batch, and the converter no configuration names."""
    plain = launches.launch("plain", program, groups(0, 1, 1), "FAKE")
    expect(plain.status == 13 and plain.said(NOT_STARTED),
           "A launch without the stitcher builds its graph and ends where it does not start:\n  %s" % plain.describe())
    plain.asks(["nvstreamdemux", "nvvideoconvert"], ["hstreambatchdemux", "dsxvideoconvert", "nvmultistreamtiler"])
    plain.names(["demuxer"])
    expect_equal(plain.factories.count("nvstreamdemux"), 1, "An unstitched batch has one demux")

    stitched = launches.launch("stitched", program, groups(0, 2, 1), "FAKE", on=["hmstitcher"], options=STITCHER)
    stitched.asks(["hstreambatchdemux", "videoprep"], ["nvstreamdemux"])
    stitched.names(["demuxer", "hmstitcher0"])
    expect_equal(stitched.factories.count("hstreambatchdemux"), 1, "A stitched batch has one demux")
    expect(stitched.elements.get("demuxer") != plain.elements.get("demuxer"),
           "The demux of a stitched batch is the element the demux of an unstitched one is:\n  %s"
           % stitched.describe())

    tiled = launches.launch("tiled", program, groups(2, 1, 1), "FAKE")
    expect(tiled.status == 13 and tiled.said(NOT_STARTED),
           "A launch with the tiler beside the demux builds its graph and ends where it does not start:\n  %s"
           % tiled.describe())
    tiled.asks(["nvstreamdemux", "nvmultistreamtiler"], ["hstreambatchdemux"])
    tiled.names(["demuxer"])
    expect_equal(tiled.factories.count("nvstreamdemux"), 1, "The tiler's graph has one demux")
    expect_equal(tiled.elements.get("demuxer"), plain.elements.get("demuxer"), "The tiler's demux and the plain one")

    tiled_stitched = launches.launch(
        "tiled-stitched", program, groups(2, 2, 1), "FAKE", on=["hmstitcher"], options=STITCHER)
    tiled_stitched.asks(["hstreambatchdemux"], ["nvstreamdemux"])
    tiled_stitched.names(["demuxer"])
    expect_equal(
        tiled_stitched.elements.get("demuxer"), stitched.elements.get("demuxer"),
        "The tiler's demux of a stitched batch and the plain one")


def test_field_mask(launches, program):
    mask = launches.launch("mask", program, groups(0, 1, 1), "FAKE", on=["ds-fieldmask"])
    expect(mask.status == 13 and mask.said(NOT_STARTED),
           "A launch with the field mask builds its graph and ends where it does not start:\n  %s" % mask.describe())
    mask.asks(["dsfieldmask"])
    mask.names(["dsfieldmask0", "dsfieldmask_bin"])
    without = launches.launch("no-mask", program, groups(0, 1, 1), "FAKE")
    without.asks([], ["dsfieldmask"])
    without.names([], ["dsfieldmask0"])

    # The mask's plugin is not there: the bin says which element it could not make, and the launch ends.
    bare = launches.tree("mask-plugin-missing", replaced=FIELD_MASK)
    missing = launches.launch("mask-missing", bare, groups(0, 1, 1), "FAKE", on=["ds-fieldmask"])
    missing.asks(["dsfieldmask"])
    expect_equal(
        (missing.status, [line for line in missing.output if line.startswith("** ERROR")], missing.messages[-1:]),
        (13,
         ["** ERROR: <create_dsfieldmask_bin>: Failed to create 'dsfieldmask0'",
          "** ERROR: <create_dsfieldmask_bin>: create_dsfieldmask_bin failed",
          "** ERROR: <create_pipeline>: create_pipeline failed",
          "** ERROR: <createPipelines>: Failed to create pipeline"],
         ["INTERNAL: Failed to create pipeline"]),
        "A launch whose field mask element is not registered:\n  %s" % missing.describe())


def test_player_analytics(launches, program):
    options = ["pipeline.player-analytics.pose.enable=1",
               "pipeline.player-analytics.pose.bundle={directory}/no-such-bundle"]
    analytics = launches.launch(
        "analytics", program, groups(0, 1, 1), "FAKE", on=["player-analytics", "tracker"], options=options)
    analytics.asks(["hmplayeranalytics", "nvtracker"])
    analytics.names(["player_analytics"])
    expect(analytics.status == 13 and analytics.said(NOT_STARTED),
           "A launch with player analytics builds its graph and ends where it does not start:\n  %s"
           % analytics.describe())
    without = launches.launch("no-analytics", program, groups(0, 1, 1), "FAKE", on=["tracker"])
    without.asks(["nvtracker"], ["hmplayeranalytics"])

    bare = launches.tree("analytics-plugin-missing", replaced=ANALYTICS)
    missing = launches.launch(
        "analytics-missing", bare, groups(0, 1, 1), "FAKE", on=["player-analytics", "tracker"], options=options)
    missing.asks(["hmplayeranalytics"])
    expect(missing.status == 13 and missing.said(
        "NOT_FOUND: The enabled hmplayeranalytics plugin is not installed or could not be loaded"),
           "A launch whose analytics element is not registered says so:\n  %s" % missing.describe())


def test_archive_encoder(launches, program):
    """The configurator asks one encoder what an H.264 archive may measure, before any graph is built, and
    only for an archive that prefers H.264."""
    size = ["pipeline.hmplaycropper.output-width=1280", "pipeline.hmplaycropper.output-height=720"]
    preferred = launches.launch(
        "h264-preferred", program, groups(0, 1, 1, ARCHIVE), "ENCODE_FILE",
        options=["video_out.prefer_h264=true"] + size)
    expect(preferred.factories[:1] == ["nvv4l2h264enc"] and "pipeline" in preferred.factories[1:],
           "The first factory a launch that prefers H.264 asks for is the encoder it asks for limits:\n  %s"
           % preferred.describe())
    # The answer needs a device that gives the encoder's limits. Where it gives none the launch says so and
    # makes no pipeline: the expectation above fails there, and the two below with it.
    answered = [line for line in preferred.output if line.startswith("HSTREAM_ARCHIVE_CODEC ")]
    expect_equal(answered, ["HSTREAM_ARCHIVE_CODEC sink=sink1 width=1280 height=720 codec=h264"],
                 "A 1280x720 archive that prefers H.264 is H.264")
    expect_equal(preferred.factories.count("nvv4l2h264enc"), 2, "The limits' encoder, and the archive's own")

    ordinary = launches.launch(
        "h264-not-preferred", program, groups(0, 1, 1, ARCHIVE), "ENCODE_FILE",
        options=["video_out.prefer_h264=false"] + size)
    expect("pipeline" in ordinary.factories and ordinary.factories[:1] != ["nvv4l2h264enc"],
           "An archive that does not prefer H.264 asks no encoder for limits:\n  %s" % ordinary.describe())
    expect(not any(line.startswith("HSTREAM_ARCHIVE_CODEC ") for line in ordinary.output),
           "An archive that does not prefer H.264 prints no codec answer:\n  %s" % ordinary.describe())


def test_window(launches, program):
    """A render sink that makes its own window is given none: with no display the launch gets as far as the
    sink's own start. A sink that takes a window makes the application open the display, which is not there."""
    no_display = "Could not open X Display"
    own = launches.launch("own-window", program, groups(0, 1, 2), "RENDER", environment={"HM_RENDER_SINK": "nv3dsink"})
    own.asks(["nv3dsink"])
    expect(not own.said(no_display) and own.said(NOT_STARTED),
           "A sink that makes its own window is given none:\n  %s" % own.describe())
    if platform.machine() == "x86_64":
        given = launches.launch(
            "given-window", program, groups(0, 1, 2), "RENDER", environment={"HM_RENDER_SINK": "ximagesink"})
        given.asks(["ximagesink"], ["nv3dsink"])
        expect(given.said(no_display),
               "A sink that takes a window has the display opened for it:\n  %s" % given.describe())


def main():
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    work = Path(tempfile.mkdtemp(prefix="factory-table-launch-", dir=os.environ.get("TEST_TMPDIR"))).resolve()
    count = 0
    # An error the test did not foresee is a failed expectation: in a case, and the others still run; in the
    # making of the trees, and no case runs.
    try:
        launches = Launches(sys.argv[1], sys.argv[2], work)
        program = launches.tree("whole")
    except Exception as error:  # pylint: disable=broad-except
        expect(False, "The trees could not be made: %s: %s" % (type(error).__name__, error))
    else:
        for case in (test_demux_and_converter, test_field_mask, test_player_analytics, test_archive_encoder,
                     test_window):
            try:
                case(launches, program)
            except Exception as error:  # pylint: disable=broad-except
                expect(False, "%s ended in %s: %s" % (case.__name__, type(error).__name__, error))
        count = launches.count
    if not failures:
        shutil.rmtree(work, ignore_errors=True)
    print("%s: %d launches" % ("FAILED" if failures else "PASSED", count))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
