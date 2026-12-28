#!/usr/bin/env python3
"""The built hstream-cli-one, launched: what the one application answers on AMD at this unit, and that a
launch it refuses starts nothing.

    OneApplicationLaunchTest.py CLI

amd_sides_test holds each AMD side by itself. This holds them in the program that is built, with the
application's own main and option table around them: the questions it answers (`--benchmark-backend`,
`--help`, `--version`, `--version-all`), each of the application's 58 options given alone and given with
`--version`, the command lines the desktop sends, and the three words main answers through a seam.

No GPU is needed and no game is opened. Each launch gets an environment made from nothing, with a home,
settings, state and cache of its own and no GStreamer plugin to load. A launch that is refused at the
start-up has to leave all of them empty: it ends before diagnostics, before GStreamer and before a game is
claimed.
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

VERSION = ("deepstream-app version 9.2.0\n"
           "AMD backend: the batch layer of DeepStream 9.2.0, built from its published sources\n")
PREVIEW_RUN = "5f0b7b9e-3c1a-4d53-9e3b-0d8f3a1b2c4d"

# The application's option table: every long name, with a value where the option takes one. The table is
# PipelineApp.cpp's; the time limit's entry is the start-up seam's, in AMD's form.
OPTIONS = [
    ("--require-telemetry-replay",), ("--output-label", "x"), ("--label", "x"), ("--version",), ("--show",),
    ("--encode-job",), ("--show-stitching", "1.0"), ("--show-playtracker", "1.0"), ("--show-scaled", "1.0"),
    ("--render-window-id", "5"), ("--headless-render-video",), ("--render-realtime",), ("--ui-preview-realtime",),
    ("--stitching-calibration-only",), ("--benchmark-detection",), ("--stitching-calibration-with-ice-mask",),
    ("--stitching-materialize-selected-frames",), ("--stitching-player-scan-output", "x"),
    ("--stitching-player-scan-reference", "x"), ("--stitching-player-scan-playback-start", "x"),
    ("--int8-sample-output", "x"), ("--int8-sample-count", "1"), ("--int8-sample-width", "1"),
    ("--int8-sample-height", "1"), ("--stitching-player-scan-interval-ms", "1"),
    ("--stitching-player-scan-frame-count", "1"), ("--ui-preview-windows", "program:1"),
    ("--web-preview-run-id", PREVIEW_RUN), ("--ui-preview-active", "program"), ("--source-render-window-ids", "1,2"),
    ("--stitch-rotate-degrees", "1.5"), ("--tiledtext",), ("--dump-pipeline-dot",), ("--version-all",),
    ("--gpu-id", "0"), ("--time-limit", "5"), ("--clip-end-time", "x"), ("--progress-ui",),
    ("--progress-bar-lines", "1"), ("--progress-ui-lines", "1"), ("--progress-ui-refresh-ms", "1"),
    ("--progress-ui-start-threshold", "1"), ("--progress-ui-graph",), ("--progress-ui-no-graph",),
    ("--progress-ui-no-capture",), ("--options", "x"), ("--cfg-file", "x"), ("--settings-overlay", "x"),
    ("--enable-sources", "x"), ("--enable-sinks", "x"), ("--game-id", "x"), ("--force-reconfigure",), ("--clean",),
    ("--clean-from-control-points",), ("--clean-expected-invalidation-id", "x"), ("--start-time", "x"),
    ("--stitch-frame-time", "x"), ("--input-uri", "x"),
]
ANSWERED = {"--version", "--version-all"}
# One option of the table is not listed by `--help`: the application hides it.
HIDDEN = {"--ui-preview-realtime"}
# Options that ask for a mode which needs more than itself: the application's own test of the command line
# refuses them before the version is answered, in its own words, on either backend.
NEEDS_MORE = {
    "--benchmark-detection": "The detection benchmark needs a time limit and cannot run calibration, cleanup, scans, "
                             "previews, pacing or publication",
    "--stitching-calibration-with-ice-mask": "--stitching-calibration-with-ice-mask requires "
                                             "--stitching-calibration-only",
    "--stitching-materialize-selected-frames": "Frame materialization requires --clean-expected-invalidation-id",
    "--stitching-player-scan-output": "Invalid player scan arguments: use a completed baseline, 2..16 frames and "
                                      "-t=1..300",
    "--stitching-player-scan-reference": "A wrapped player scan requires reference, Playback start and report path",
    "--stitching-player-scan-playback-start": "A wrapped player scan requires reference, Playback start and report "
                                              "path",
}

# What the desktop and the job script send: Play into a window with previews, Play into archives, a
# calibration, a clean and an encode job.
DESKTOP = [
    ["-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER", "--options=pipeline.hmaudio.enable=1",
     "--render-window-id", "41943046", "--ui-preview-windows=program:41943047,stitched:41943048",
     "--ui-preview-active=program", "--render-realtime", "--progress-ui-lines=0"],
    ["--output-label=", "-g", "game", "--enable-sources=URI-MULTIPLE",
     "--enable-sinks=ENCODE_FILE,ENCODE_PROGRAM_4K_FILE",
     "--clean-expected-invalidation-id=8829c680-ca2d-4a48-90ac-4c39669a597e", "-c", "ds_hockey_app_config.yaml",
     "-t=5"],
    ["-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER", "--stitching-calibration-only",
     "--stitching-calibration-with-ice-mask"],
    ["-g", "game", "--clean"],
    ["--encode-job", "-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE"],
]

failures = []
launches = 0


def expect(condition, what):
    if not condition:
        failures.append(what)
        print("FAILED:", what, flush=True)


def refusal(function, what):
    return f"The AMD application does not yet support {what} ({function})\n"


class Launch:
    """One launch in a tree of its own. `made` is what it left in its home, settings, state and cache."""

    def __init__(self, cli, root, arguments):
        global launches
        launches += 1
        self.root = Path(tempfile.mkdtemp(dir=root))
        places = {name: self.root / name for name in ("home", "config", "state", "cache", "plugins", "work")}
        for place in places.values():
            place.mkdir()
        environment = {
            "PATH": "/usr/bin:/bin",
            "HOME": str(places["home"]),
            "XDG_CONFIG_HOME": str(places["config"]),
            "XDG_STATE_HOME": str(places["state"]),
            "XDG_CACHE_HOME": str(places["cache"]),
            # GStreamer starts in the option parse of a launch that goes on: it finds no plugin to load.
            "GST_PLUGIN_SYSTEM_PATH_1_0": str(places["plugins"]),
            "GST_REGISTRY_1_0": str(places["cache"] / "registry.bin"),
            "GST_REGISTRY_FORK": "no",
        }
        done = subprocess.run([cli, *arguments], cwd=places["work"], env=environment, capture_output=True,
                              text=True, timeout=120)
        self.status, self.out = done.returncode, done.stdout
        # The line that says where the diagnostics of a launch that goes on are kept is the application's.
        self.err = "".join(line for line in done.stderr.splitlines(keepends=True)
                           if not line.startswith("HStream diagnostics: "))
        self.made = sorted(str(path.relative_to(self.root)) for name in ("home", "config", "state", "cache", "work")
                           for path in places[name].rglob("*"))


def main():
    cli = os.path.abspath(sys.argv[1])
    root = os.environ.get("TEST_TMPDIR") or tempfile.mkdtemp()

    def launch(*arguments):
        return Launch(cli, root, list(arguments))

    def refused_at_the_start(arguments):
        run = launch(*arguments)
        asked = ": " + " ".join(arguments) if arguments else ""
        words = refusal("hm::application::StartUp", "starting a launch" + asked)
        name = " ".join(arguments) or "(no argument)"
        expect(run.status == 78, f"{name}: a refused launch ends with 78, not {run.status}")
        expect(run.err == words, f"{name}: the start-up refuses it by name: {run.err!r}")
        expect(run.out == "", f"{name}: a refused launch prints nothing: {run.out!r}")
        expect(run.made == [], f"{name}: a refused launch leaves nothing: {run.made}")

    # The questions.
    run = launch("--benchmark-backend")
    expect((run.status, run.out, run.err) == (0, "amd\n", ""),
           f"--benchmark-backend: {run.status} {run.out!r} {run.err!r}")
    expect(run.made == [], f"--benchmark-backend leaves nothing: {run.made}")
    run = launch("--program-batch-capabilities")
    expect((run.status, run.out) == (0, "program-headless-v1\n"), f"--program-batch-capabilities: {run.out!r}")
    for word in ("--version", "-v"):
        run = launch(word)
        expect((run.status, run.out, run.err) == (0, VERSION, ""), f"{word}: {run.status} {run.out!r} {run.err!r}")
    run = launch("--version-all")
    lines = run.out.splitlines(keepends=True)
    expect(run.status == 0 and "".join(lines[:2]) == VERSION and len(lines) == 3 and lines[2].startswith("GStreamer "),
           f"--version-all: {run.status} {run.out!r}")

    # The option table is the application's, introduced with AMD's words, and has every option.
    for word in ("--help", "-h"):
        run = launch(word)
        expect(run.status == 0 and run.err == "", f"{word}: {run.status} {run.err!r}")
        expect(run.out.startswith("Usage:\n  hstream-cli-one [OPTION…] — the one application, built for AMD\n"),
               f"{word}: the first lines: {run.out[:120]!r}")
        for option in OPTIONS:
            listed = any(line.strip().split("  ")[0].split(", ")[-1].split("=")[0] == option[0]
                         for line in run.out.splitlines() if line.startswith("  -"))
            expect(listed != (option[0] in HIDDEN), f"{word} lists {option[0]}: {listed}")
        expect("  -t, --time-limit=SECONDS|HH:MM:SS" in run.out, f"{word}: the time limit in AMD's form")
    expect(len(OPTIONS) == 58 and len({option[0] for option in OPTIONS}) == 58, "the table has 58 options")

    # Each option alone: the two that ask the version are answered; every other launch is refused at the
    # start-up, by name, and leaves nothing.
    refused_at_the_start([])
    for option in OPTIONS:
        if option[0] not in ANSWERED:
            refused_at_the_start(list(option))
    for arguments in DESKTOP:
        refused_at_the_start(arguments)
    for arguments in (["--benchmark-decode"], ["--benchmark-decode", "game"], ["--versions"],
                      ["--tensorrt-runtime-info", "x"], ["--resolve-engine-path"]):
        refused_at_the_start(arguments)

    # Each option with `--version`: the application's table takes it and the version is answered. One is
    # refused there by the side it asks: preview windows ask for the desktop's renderer before the version.
    # Six ask for a mode that needs more than the option, and the application says so itself.
    for option in OPTIONS:
        if option[0] in ANSWERED:
            continue
        run = launch(*option, "--version")
        if option[0] == "--ui-preview-windows":
            expect(run.status == 9 and run.out == "" and
                   run.err.startswith(refusal("hm::gpu_preview::renderer_available", "the desktop's preview renderer")),
                   f"{option[0]} --version: {run.status} {run.err!r}")
        elif option[0] in NEEDS_MORE:
            expect((run.status, run.out, run.err) == (3, "", f"INVALID_ARGUMENT: {NEEDS_MORE[option[0]]}\n"),
                   f"{' '.join(option)} --version: {run.status} {run.out!r} {run.err!r}")
        else:
            expect((run.status, run.out, run.err) == (0, VERSION, ""),
                   f"{' '.join(option)} --version: {run.status} {run.out!r} {run.err!r}")

    # The time limit is read in AMD's form: seconds, or hours, minutes and seconds.
    for form in (["--time-limit=5"], ["-t=5"], ["-t", "0:00:05.5"], ["--time-limit", "1:02:03"]):
        run = launch(*form, "--version")
        expect((run.status, run.out) == (0, VERSION), f"{' '.join(form)} --version: {run.status} {run.out!r}")
    for value, words in (("0", "Time limit must be positive"), ("soon", "Invalid --time-limit: ")):
        run = launch("--time-limit", value, "--version")
        expect(run.status != 0 and VERSION not in run.out and ("INTERNAL: " + words) in run.err,
               f"--time-limit {value} --version: {run.status} {run.err!r}")

    # The three words main answers through a seam: the function that would answer refuses by its name.
    run = launch("--tensorrt-runtime-info")
    expect((run.status, run.out) == (78, "") and run.err == refusal(
        "hm::application::PrintInferenceRuntime", "reporting its inference runtime and device"),
        f"--tensorrt-runtime-info: {run.status} {run.err!r}")
    run = launch("--resolve-engine-path", "a{gpu}.engine")
    expect((run.status, run.out) == (12, "") and run.err == "UNIMPLEMENTED: " + refusal(
        "hm::application::DeviceName", "naming a device"), f"--resolve-engine-path: {run.status} {run.err!r}")
    run = launch("--int8-sample-verify", "samples")
    expect((run.status, run.out) == (12, "") and run.err == "UNIMPLEMENTED: " + refusal(
        "hm::application::VerifyFrameSamples", "verifying sampled frames"),
        f"--int8-sample-verify: {run.status} {run.err!r}")

    print(f"{launches} launches, {len(failures)} failed expectations")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
