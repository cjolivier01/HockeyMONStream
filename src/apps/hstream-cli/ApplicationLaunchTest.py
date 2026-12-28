#!/usr/bin/env python3
"""The built hstream-cli, launched in trees this test makes: what the application's start answers, refuses
and hands on.

    ApplicationLaunchTest.py CLI

application_startup_test holds NVIDIA's side of ApplicationStartup.h by itself. This holds the two sides
together, in the program that is built: main's order around the seam, the status main returns for a start-up
that ended the launch, the limit the option table reads and what the modes that judge it make of it, and
what the process that is executed again is handed. No GPU is needed, no pipeline is built and no game is
opened: a launch ends at an answer, at a refusal, at the option table, in the recorder that stands for the
process executed again, or at a configuration the test's tree does not have. Where a host has an NVIDIA
device, the first launch that reaches GStreamer opens it for a moment: the plugin scanner loads DeepStream's
plugins.

A launch finds its tree from where its program is. So each case has a tree of its own under TEST_TMPDIR,
with a hard link to one copy of CLI where a Bazel output tree or an installation has the program, and links
to the build's own plugins and libraries. Nothing of the build is changed. Each launch gets an environment
made from nothing, with a home, settings, state, cache, TensorRT cache and games directory of its own.
"""
import hashlib
import os
import platform
import shutil
import socket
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
PARSER = ARTIFACTS[-1]
PREVIEW_RUN = "5f0b7b9e-3c1a-4d53-9e3b-0d8f3a1b2c4d"
DEEPSTREAM = Path("/opt/nvidia/deepstream/deepstream")

SCAN_REFUSED = "INVALID_ARGUMENT: Invalid player scan arguments: use a completed baseline, 2..16 frames and -t=1..300"
SAMPLING_REFUSED = ("INVALID_ARGUMENT: INT8 sampling requires completed stitching and the full recording without "
                    "preview or time limits")
BENCHMARK_REFUSED = ("INVALID_ARGUMENT: The detection benchmark needs a time limit and cannot run calibration, "
                     "cleanup, scans, previews, pacing or publication")
# What the application's next test says of a command line with an offline mode and a browser preview: the
# mode's own test of its limit let the launch through.
ACCEPTED = "INVALID_ARGUMENT: Selectable WebRTC preview cannot share Qt targets or offline sampling"

failures = 0


def expect(condition, message):
    global failures
    if not condition:
        failures += 1
        print("FAILED: %s" % message, file=sys.stderr)
    return condition


def expect_equal(actual, wanted, message):
    return expect(actual == wanted, "%s\n  got    %r\n  wanted %r" % (message, actual, wanted))


class Build:
    """The build's own files, found from the program as a launch finds them."""

    def __init__(self, cli):
        self.cli = Path(cli).resolve()
        self.bin = self.cli.parents[3]
        assert self.bin.name == "bin" and self.bin.parents[1].name == "bazel-out", str(self.cli)
        self.configuration = self.bin.parent.name
        solibs = sorted(self.bin.glob("_solib_*"))
        assert len(solibs) == 1, solibs
        self.solib = solibs[0]
        # Where the program's shared libraries are, for a copy that stands where its run path does not reach.
        self.loader_path = ":".join(str(entry) for entry in sorted(self.solib.iterdir()) if entry.is_dir())


class Launches:
    def __init__(self, build, work):
        self.build = build
        self.work = work
        self.copy = work / "hstream-cli"
        shutil.copy2(build.cli, self.copy)
        self.host = hashlib.sha256(socket.gethostname().encode()).hexdigest()[:16]
        self.count = 0
        self.architecture = platform.machine()

    def bazel_tree(self, name, without=None):
        """A Bazel output tree with a source root. `without` is one of the six artifacts, `solib` or
        `onnxruntime`. Returns the output directory and the program in it."""
        root = self.work / name / "root"
        out = root / "bazel-out" / self.build.configuration / "bin"
        (root / "configs").mkdir(parents=True)
        (root / "MODULE.bazel").touch()
        program = out / "src/apps/hstream-cli/hstream-cli"
        program.parent.mkdir(parents=True)
        os.link(self.copy, program)
        for artifact in ARTIFACTS:
            if artifact != without:
                (out / artifact).parent.mkdir(parents=True, exist_ok=True)
                (out / artifact).symlink_to(self.build.bin / artifact)
        solib = out / self.build.solib.name
        if without == "onnxruntime":
            solib.mkdir()
            for entry in self.build.solib.iterdir():
                if not any(found.name == "libonnxruntime.so.1" for found in entry.rglob("*")):
                    (solib / entry.name).symlink_to(entry)
        elif without != "solib":
            solib.symlink_to(self.build.solib)
        return out.resolve(), program

    def installed_tree(self, name, parser):
        """An installation: ROOT/bin with the program, ROOT/configs, and ROOT/lib with the parser library."""
        root = self.work / name / "installation"
        (root / "bin").mkdir(parents=True)
        (root / "configs").mkdir()
        os.link(self.copy, root / "bin/hstream-cli")
        if parser:
            (root / "lib/gst-plugins").mkdir(parents=True)
            (root / "lib" / Path(PARSER).name).symlink_to(self.build.bin / PARSER)
        return root.resolve(), root / "bin/hstream-cli"

    def recorder(self, name):
        """A command that writes down what it is executed with, to stand for the program executed again."""
        directory = self.work / name
        directory.mkdir(parents=True, exist_ok=True)
        script, record = directory / "recorder.sh", directory / "handed"
        script.write_text("#!/bin/sh\n{ printf 'argument=%%s\\n' \"$@\"; /usr/bin/env; } > '%s'\n" % record)
        script.chmod(0o755)
        return script, record

    def launch(self, name, program, arguments, environment=None, argv0=None, loader=False):
        """Starts `program` and waits. Returns its process number, status, output and messages, the
        messages without the diagnostics' own line and without what the plugin scanner says on a host."""
        directory = self.work / name
        private = {key: directory / key for key in ("home", "config", "state", "cache", "tmp", "tensorrt", "games")}
        for path in private.values():
            path.mkdir(parents=True, exist_ok=True)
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
            # One registry for the launches that reach GStreamer, or each would scan every plugin again.
            "HSTREAM_GST_REGISTRY_DIR": str(self.work / "registry"),
        }
        if loader:
            variables["LD_LIBRARY_PATH"] = self.build.loader_path
        variables.update(environment or {})
        self.count += 1
        process = subprocess.Popen(
            [str(argv0 or program)] + list(arguments), executable=str(program), env=variables,
            cwd=str(directory), stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            output, messages = process.communicate(timeout=120)
        except subprocess.TimeoutExpired:
            # A launch that does not end is the test's end: every other launch would wait as long.
            process.kill()
            process.communicate()
            print("FAILED: %s: the launch did not end in 120 s: %s" % (name, " ".join(arguments)), file=sys.stderr)
            print("FAILED")
            sys.exit(1)
        kept = [line for line in messages.decode(errors="replace").splitlines()
                if line.strip() and not line.startswith("HStream diagnostics: ") and "gst-plugin-scanner" not in line]
        return process.pid, process.returncode, output.decode(errors="replace"), kept, private["home"]


def handed(record, launched):
    """The arguments and the environment the recorder was executed with. A launch that did not reach its
    recorder wrote nothing: that is a failed expectation, with what the launch said."""
    arguments, environment = [], {}
    if not expect(record.is_file(), "The launch did not reach its recorder: %r" % (launched,)):
        return arguments, environment
    for line in record.read_text().splitlines():
        key, _, value = line.partition("=")
        if key == "argument":
            arguments.append(value)
        else:
            environment[key] = value
    return arguments, environment


def entries(directory):
    """The names in a directory; none where it is not there."""
    return sorted(entry.name for entry in directory.iterdir()) if directory.is_dir() else []


def test_answers_and_refusals(launches, program):
    for name, environment in (("backend", {}), ("backend-stale-parent", {"HSTREAM_UI_PARENT_PID": "1"})):
        _, status, output, messages, home = launches.launch(name, program, ["--benchmark-backend"], environment)
        expect_equal((status, output, messages), (0, "nvidia\n", []), "%s: the backend's name" % name)
        expect(not (home / ".hstream").exists(), "%s: the name is answered before anything is prepared" % name)
    _, status, output, messages, _ = launches.launch("capabilities", program, ["--program-batch-capabilities"])
    expect_equal((status, output, messages), (0, "program-headless-v1\n", []), "The batch capability")
    _, status, output, messages, home = launches.launch(
        "stale-parent", program, ["--version"], {"HSTREAM_UI_PARENT_PID": "1"})
    expect_equal(
        (status, output, messages), (78, "", ["hstream-cli refused a stale or invalid HSTREAM_UI_PARENT_PID"]),
        "A launch whose parent is not the desktop that started it")
    expect(not (home / ".hstream").exists(), "A launch refused for its parent has prepared nothing")
    _, status, output, messages, _ = launches.launch("version", program, ["--version"])
    expect_equal(status, 0, "--version: %r" % messages)
    expect(output.startswith("deepstream-app version "), "--version answers with the version: %r" % output)
    # The diagnostics start after the start-up: once for a launch, in the process that was executed again.
    sessions = sorted(session.name for session in (launches.work / "version/state/hstream/diagnostics").glob("run-*"))
    expect_equal(len(sessions), 1, "A launch that goes on has one diagnostics session: %r" % sessions)
    # What --help says the program is: the words the backend's identity gives the option table.
    _, status, output, messages, _ = launches.launch("help", program, ["--help"])
    expect_equal(status, 0, "--help: %r" % messages)
    usage = output.splitlines()[:2]
    expect(
        len(usage) == 2 and usage[0] == "Usage:" and usage[1].startswith("  ") and "[OPTION" in usage[1]
        and usage[1].endswith(" Nvidia DeepStream Demo"),
        "--help begins with the usage line that ends with the backend's summary: %r" % usage)
    expect("--time-limit" in output and "--enable-sinks" in output, "--help lists the application's options")
    _, status, _, messages, _ = launches.launch("unknown-option", program, ["--no-such-option"])
    expect_equal((status, messages[-1:]), (13, ["INTERNAL: Unknown option --no-such-option"]), "An unknown option")
    # The name is the answer to that one argument alone.
    _, status, _, messages, _ = launches.launch("backend-and-more", program, ["--benchmark-backend", "--version"])
    expect_equal(
        (status, messages[-1:]), (13, ["INTERNAL: Unknown option --benchmark-backend"]),
        "--benchmark-backend with another argument")


def test_refused_trees(launches):
    refusal = "hstream-cli runtime setup failed: NOT_FOUND: "
    for artifact in ARTIFACTS:
        name = "without-" + Path(artifact).stem
        out, program = launches.bazel_tree(name, artifact)
        _, status, output, messages, home = launches.launch(name, program, ["--version"])
        expect_equal(
            (status, output, messages),
            (78, "", ['%sMatching Bazel runtime artifact is missing: "%s"' % (refusal, out / artifact)]),
            "A Bazel tree without %s ends the launch" % artifact)
        expect(not (home / ".hstream").exists(), "%s: a launch refused for an artifact has chosen no cache" % name)
    # main's first answers do not wait for the tree to be whole.
    _, status, output, messages, _ = launches.launch(name + "-backend", program, ["--benchmark-backend"])
    expect_equal((status, output, messages), (0, "nvidia\n", []), "The backend's name in a tree that is refused")
    _, status, output, messages, _ = launches.launch(name + "-help", program, ["--help"])
    expect_equal((status, output), (78, ""), "--help in a tree that is refused: %r" % messages)
    # main starts the diagnostics after the start-up: a launch that ended there has left no session.
    expect_equal(
        entries(launches.work / (name + "-help") / "state"), [],
        "A launch refused in the start-up has started no diagnostics")
    # ... and answers its batch capability before it: by itself, as it answers the backend's name.
    _, status, output, messages, _ = launches.launch(name + "-capabilities", program, ["--program-batch-capabilities"])
    expect_equal(
        (status, output, messages), (0, "program-headless-v1\n", []), "The batch capability in a tree that is refused")

    out, program = launches.bazel_tree("without-solib", "solib")
    _, status, output, messages, _ = launches.launch("without-solib", program, ["--version"], loader=True)
    expect_equal(
        (status, output, messages),
        (78, "", ['%sMatching Bazel shared-library tree is missing: "%s"' % (refusal, out / launches.build.solib.name)]),
        "A Bazel tree without its shared-library tree ends the launch")
    out, program = launches.bazel_tree("without-onnxruntime", "onnxruntime")
    _, status, output, messages, _ = launches.launch("without-onnxruntime", program, ["--version"], loader=True)
    expect_equal(
        (status, output, messages),
        (78, "", ['%sMatching Bazel ONNX Runtime library is missing below "%s"' % (refusal, out)]),
        "A Bazel tree without ONNX Runtime ends the launch")


def test_limit_forms(launches, program):
    # The option table is read and --version ends the launch after it.
    for index, form in enumerate((
            ["-t", "5"], ["-t=5"], ["--time-limit=5"], ["--time-limit", "5"], ["-t", "0"], ["-t", "-1"],
            ["-t", "0x10"], ["-t", "010"], ["-t", "2147483647"])):
        _, status, output, messages, _ = launches.launch("limit-read-%d" % index, program, form + ["--version"])
        expect_equal(status, 0, "%s is read: %r" % (" ".join(form), messages))
        expect(output.startswith("deepstream-app version "), "%s: the launch goes on: %r" % (" ".join(form), output))
    for index, (form, value, words) in enumerate((
            (["-t", "1.5"], "1.5", "Cannot parse integer value"),
            (["-t", "00:00:05"], "00:00:05", "Cannot parse integer value"),
            (["-t", "5s"], "5s", "Cannot parse integer value"),
            (["-t", "2147483648"], "2147483648", "out of range"),
            # Without a value of its own the option takes the next argument for one.
            (["-t"], "--version", "Cannot parse integer value"),
            (["-t5"], "--version", "Cannot parse integer value"))):
        _, status, _, messages, _ = launches.launch("limit-refused-%d" % index, program, form + ["--version"])
        last = messages[-1] if messages else ""
        expect_equal(status, 13, "%s is refused: %r" % (" ".join(form), messages))
        expect(
            last.startswith("INTERNAL: ") and words in last and value in last and "for -t" in last,
            "The refusal of %s names the value and the option: %r" % (" ".join(form), last))


def test_what_a_limit_comes_to(launches, program):
    def judged(name, mode, limit):
        arguments = list(mode) + ([] if limit is None else ["-t", str(limit)])
        _, status, output, messages, _ = launches.launch(name, program, arguments)
        expect_equal((status, output), (3, ""), "%s: the launch ends at its command line: %r" % (name, messages))
        return messages[-1] if messages else ""

    scan = ["--stitching-player-scan-output", str(launches.work / "scan.yaml"), "--web-preview-run-id=" + PREVIEW_RUN]
    for limit, wanted in ((None, SCAN_REFUSED), (-1, SCAN_REFUSED), (0, SCAN_REFUSED), (1, ACCEPTED), (5, ACCEPTED),
                          (300, ACCEPTED), (301, SCAN_REFUSED)):
        expect_equal(judged("scan-%s" % limit, scan, limit), wanted, "A player scan with the limit %s" % limit)
    sampling = ["--int8-sample-output", str(launches.work / "samples"), "--web-preview-run-id=" + PREVIEW_RUN]
    for limit, wanted in ((None, ACCEPTED), (-1, ACCEPTED), (0, ACCEPTED), (1, SAMPLING_REFUSED),
                          (300, SAMPLING_REFUSED)):
        expect_equal(judged("sampling-%s" % limit, sampling, limit), wanted, "INT8 sampling with the limit %s" % limit)
    for limit in (None, -1, 0):
        expect_equal(
            judged("benchmark-%s" % limit, ["--benchmark-detection"], limit), BENCHMARK_REFUSED,
            "The detection benchmark with the limit %s" % limit)
    # What stands beside the limit in those two tests: each alone refuses the launch.
    for option in ("--show-stitching=1", "--show-playtracker=1", "--render-realtime"):
        expect_equal(
            judged("benchmark-5-" + option.strip("-"), ["--benchmark-detection", option], 5), BENCHMARK_REFUSED,
            "The detection benchmark with a limit and %s" % option)
    for option in ("--clean", "--clean-from-control-points", "--stitch-frame-time=00:00:05"):
        expect_equal(
            judged("sampling-" + option.strip("-"), sampling + [option], None), SAMPLING_REFUSED,
            "INT8 sampling without a limit and with %s" % option)
    # With a limit the benchmark's own test lets the launch through, and it goes on to its configuration,
    # which the test's tree does not have.
    _, status, _, messages, _ = launches.launch("benchmark-5", program, ["--benchmark-detection", "-t", "5"])
    expect(
        status == 5 and messages[-1:] and
        messages[-1].startswith("NOT_FOUND: Asset config does not exist or is not a regular file: "),
        "The detection benchmark with the limit 5 goes on to its configuration: %r %r" % (status, messages[-1:]))


def test_handed_on(launches):
    build = launches.build
    out, program = launches.bazel_tree("handed")
    script, record = launches.recorder("handed")
    pid, status, output, messages, home = launches.launch(
        "handed", program, ["--version", "one", "two words"], argv0=script)
    expect_equal((status, output, messages), (0, "", []), "The process executed again ends the launch")
    arguments, environment = handed(record, (status, output, messages))
    expect_equal(arguments, ["--version", "one", "two words"], "The process executed again gets the arguments")
    cache = home / ".hstream"
    key = "launch-%s-%d" % (launches.host, pid)
    plugins = cache / "gst-plugin-path" / launches.architecture / build.configuration / key
    libraries = cache / "runtime-lib-path" / launches.architecture / build.configuration / key
    for name, wanted in (
            ("HSTREAM_RUNTIME_ENV_READY", "1"),
            ("HSTREAM_RUNTIME_ENV_PID", str(pid)),
            ("USE_NEW_NVSTREAMMUX", "yes"),
            ("HSTREAM_RUNTIME_CACHE_DIR", str(cache)),
            ("GST_REGISTRY", "%s/registry.hstream.native-onnx-v1.%s.%s.%s.bin" % (
                launches.work / "registry", launches.architecture, launches.host, build.configuration)),
            ("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR", str(libraries))):
        expect_equal(environment.get(name), wanted, "Handed on: %s" % name)
    expect_equal(environment.get("GST_PLUGIN_PATH", "").split(":")[0], str(plugins), "The staged plugins come first")
    expect_equal(environment.get("LD_LIBRARY_PATH", "").split(":")[0], str(libraries), "The staged libraries too")
    expect_equal(entries(plugins), sorted(Path(a).name for a in ARTIFACTS[:-1]), "The build's five plugins are staged")
    expect_equal(
        os.path.realpath(libraries / Path(PARSER).name), os.path.realpath(build.bin / PARSER),
        "The staged parser library is the build's")
    expect((libraries / "libonnxruntime.so.1").is_file(), "ONNX Runtime is staged")


def test_installed(launches):
    root, program = launches.installed_tree("installed", parser=True)
    script, record = launches.recorder("installed")
    _, status, output, messages, home = launches.launch(
        "installed", program, ["-g", "game", "-t", "5"], argv0=script, loader=True)
    expect_equal((status, output, messages), (0, "", []), "An installed program prepares and is executed again")
    arguments, environment = handed(record, (status, output, messages))
    expect_equal(arguments, ["-g", "game", "-t", "5"], "Installed: the arguments")
    expect_equal(
        environment.get("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR"), str(root / "lib"),
        "An installation's parser library is named where it is installed")
    expect_equal(
        environment.get("GST_REGISTRY"),
        "%s/registry.hstream.native-onnx-v1.%s.%s.installed.bin" % (
            launches.work / "registry", launches.architecture, launches.host),
        "An installation's registry is named for it")
    deepstream = [str(DEEPSTREAM / "lib/gst-plugins"), str(DEEPSTREAM / "lib")] if (DEEPSTREAM / "lib").is_dir() else []
    expect_equal(
        environment.get("GST_PLUGIN_PATH", "").split(":"), deepstream[:1] + [str(root / "lib/gst-plugins")],
        "An installation's plugin path: DeepStream's directory and its own, and nothing staged")
    expect_equal(
        environment.get("LD_LIBRARY_PATH", "").split(":"),
        deepstream + [str(root / "lib/gst-plugins"), str(root / "lib")] + launches.build.loader_path.split(":"),
        "An installation's loader path: DeepStream's two directories, its own two, and what the launch had")
    expect(
        (home / ".hstream").is_dir() and not entries(home / ".hstream"),
        "An installation stages nothing: its cache is made and empty, its registry is where the launch named it")

    root, program = launches.installed_tree("installed-bare", parser=False)
    script, record = launches.recorder("installed-bare")
    _, status, output, messages, _ = launches.launch("installed-bare", program, ["--version"], argv0=script, loader=True)
    expect_equal((status, output, messages), (0, "", []), "An installation without a parser library goes on")
    _, environment = handed(record, (status, output, messages))
    expect("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR" not in environment, "No parser library, no directory named for it")
    expect_equal(
        environment.get("GST_PLUGIN_PATH", "").split(":"), deepstream[:1] or [""],
        "A directory that is not there is not put on the plugin path")


def main():
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    work = Path(tempfile.mkdtemp(prefix="application-launch-", dir=os.environ.get("TEST_TMPDIR"))).resolve()
    launches = Launches(Build(sys.argv[1]), work)
    _, program = launches.bazel_tree("whole")
    # A case that ends in an error the test did not foresee is a failed expectation, and the others still run.
    for case in (lambda: test_answers_and_refusals(launches, program), lambda: test_refused_trees(launches),
                 lambda: test_limit_forms(launches, program), lambda: test_what_a_limit_comes_to(launches, program),
                 lambda: test_handed_on(launches), lambda: test_installed(launches)):
        try:
            case()
        except Exception as error:  # pylint: disable=broad-except
            expect(False, "A case ended in %s: %s" % (type(error).__name__, error))
    if not failures:
        shutil.rmtree(work, ignore_errors=True)
    print("%s: %d launches" % ("FAILED" if failures else "PASSED", launches.count))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
