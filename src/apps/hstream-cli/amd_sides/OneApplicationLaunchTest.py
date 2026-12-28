#!/usr/bin/env python3
"""The built hstream-cli-one, launched: what the one application answers on AMD at this unit, and that a
launch it refuses starts nothing.

    OneApplicationLaunchTest.py CLI

amd_sides_test holds each AMD side by itself. This holds them in the program that is built, with the
application's own main and option table around them: the five words it answers (`--benchmark-backend` and
`--program-batch-capabilities`, which main answers itself, `--help`, `--version`, `--version-all`), each of
the application's 58 options given alone and given with a question word, a question word given as the value
of each option that takes one, the command lines the desktop sends, and the three words main answers through
a seam.

A launch asks a question only when every word of it is one. `--label -v` names a run `-v`: the option table
would take it, answer no version and go on to claim the game, so the start-up refuses it like any launch.

No GPU is needed. Each launch gets an environment made from nothing, with a home, settings, state, cache and
temporary directory of its own and no GStreamer plugin to load, and a game in that home, saved settings and
all. A launch that is refused at the start-up has to leave every one of them as it was: it ends before
diagnostics, before GStreamer and before the game is claimed. What a launch writes elsewhere (/var/tmp,
/dev/shm) this cannot see.
"""
import hashlib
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
# The words that ask the application about itself. A command line of these alone is a question.
QUESTIONS = ["--help", "-h", "-?", "--help-all", "--help-gst", "--version", "-v", "--version-all"]
# The game each launch finds in its home: its saved settings, and the lock a claim takes.
GAME = {"_hockeymon/config.yaml": "game:\n  stitching:\n    frame_offsets:\n      left: 0\n      right: 0\n",
        "_hockeymon/.game-operation.lock": "",
        "_hockeymon/hm_project.pto": "# a calibration that a clean would delete\n"}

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


def listed(root, names):
    """Every file and directory below the named places of `root`, with what a file holds and when it changed."""
    found = {}
    for name in names:
        for path in sorted((root / name).rglob("*")):
            status = path.lstat()
            content = hashlib.sha256(path.read_bytes()).hexdigest() if path.is_file() else ""
            found[str(path.relative_to(root))] = (status.st_size, status.st_mtime_ns, content)
    return found


class Launch:
    """One launch in a tree of its own, with a game in its home. `made` is every path of its home, settings,
    state, cache, temporary directory and working directory that is new, gone or changed after it."""

    def __init__(self, cli, root, arguments):
        global launches
        launches += 1
        self.root = Path(tempfile.mkdtemp(dir=root))
        kept = ("home", "config", "state", "cache", "tmp", "work")
        places = {name: self.root / name for name in kept + ("plugins",)}
        for place in places.values():
            place.mkdir()
        for name, text in GAME.items():
            path = places["home"] / "Videos" / "game" / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
        before = listed(self.root, kept)
        environment = {
            "PATH": "/usr/bin:/bin",
            "HOME": str(places["home"]),
            "TMPDIR": str(places["tmp"]),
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
        after = listed(self.root, kept)
        self.made = sorted(path for path in set(before) | set(after) if before.get(path) != after.get(path))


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
        expect(run.made == [], f"{name}: a refused launch leaves its game and everything else as it was: {run.made}")

    # The questions.
    run = launch("--benchmark-backend")
    expect((run.status, run.out, run.err) == (0, "amd\n", ""),
           f"--benchmark-backend: {run.status} {run.out!r} {run.err!r}")
    expect(run.made == [], f"--benchmark-backend leaves nothing: {run.made}")
    run = launch("--program-batch-capabilities")
    expect((run.status, run.out, run.err) == (0, "program-headless-v1\n", ""),
           f"--program-batch-capabilities: {run.status} {run.out!r} {run.err!r}")
    expect(run.made == [], f"--program-batch-capabilities leaves nothing: {run.made}")
    def game_untouched(run, name):
        changed = [path for path in run.made if path.startswith("home/Videos")]
        expect(changed == [], f"{name}: a question leaves the game as it was: {changed}")

    for word in ("--version", "-v"):
        run = launch(word)
        expect((run.status, run.out, run.err) == (0, VERSION, ""), f"{word}: {run.status} {run.out!r} {run.err!r}")
        game_untouched(run, word)
    run = launch("--version-all")
    lines = run.out.splitlines(keepends=True)
    expect(run.status == 0 and "".join(lines[:2]) == VERSION and len(lines) == 3 and lines[2].startswith("GStreamer "),
           f"--version-all: {run.status} {run.out!r}")
    game_untouched(run, "--version-all")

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
    # start-up, by name, and leaves its game and everything else as it was.
    refused_at_the_start([])
    for option in OPTIONS:
        if option[0] not in ANSWERED:
            refused_at_the_start(list(option))
    for arguments in DESKTOP:
        refused_at_the_start(arguments)
    for arguments in (["--benchmark-decode"], ["--benchmark-decode", "game"], ["--versions"],
                      ["--tensorrt-runtime-info", "x"], ["--resolve-engine-path"]):
        refused_at_the_start(arguments)

    # Each option with a question word beside it is a launch, in either order: the option table would take
    # the option and answer the version, and with another option's value in the word's place it would not.
    for option in OPTIONS:
        if option[0] not in ANSWERED:
            refused_at_the_start([*option, "--version"])
    for arguments in (["--version", "--clean"], ["-v", "-g", "game"], ["--help", "--label", "x"],
                      ["--time-limit=5", "--version"], ["-t=5", "--version"], ["-t", "0:00:05.5", "--version"],
                      ["--time-limit", "0", "--version"], ["--ui-preview-windows", "program:1", "--version-all"]):
        refused_at_the_start(arguments)

    # A question word as the value of each option that takes one: by itself, in a clean of the game, and
    # behind the decode benchmark's word, which main looks for before the option table is read.
    for option in OPTIONS:
        if len(option) == 2:
            refused_at_the_start([option[0], "-v"])
            refused_at_the_start(["-g", "game", "--clean", option[0], "-v"])
            refused_at_the_start(["--benchmark-decode", option[0], "-v"])
    for word in QUESTIONS:
        refused_at_the_start(["-g", "game", "--clean", "--label", word])
        refused_at_the_start(["--benchmark-decode", word])
    expect(sum(len(option) == 2 for option in OPTIONS) == 37, "37 options take a value")

    # A command line of question words alone is a question.
    run = launch("-v", "--version")
    expect((run.status, run.out, run.err) == (0, VERSION, ""), f"-v --version: {run.status} {run.out!r} {run.err!r}")
    game_untouched(run, "-v --version")
    run = launch("--version", "--help")
    expect(run.status == 0 and run.out.startswith("Usage:\n  hstream-cli-one [OPTION…]"),
           f"--version --help: {run.status} {run.out[:60]!r}")

    # The three words main answers through a seam: the function that would answer refuses by its name.
    run = launch("--tensorrt-runtime-info")
    expect((run.status, run.out) == (78, "") and run.err == refusal(
        "hm::application::PrintInferenceRuntime", "reporting its inference runtime and device"),
        f"--tensorrt-runtime-info: {run.status} {run.err!r}")
    for path in ("a{gpu}.engine", "-v"):
        run = launch("--resolve-engine-path", path)
        expect((run.status, run.out) == (12, "") and run.err == "UNIMPLEMENTED: " + refusal(
            "hm::application::DeviceName", "naming a device"),
            f"--resolve-engine-path {path}: {run.status} {run.err!r}")
    run = launch("--int8-sample-verify", "samples")
    expect((run.status, run.out) == (12, "") and run.err == "UNIMPLEMENTED: " + refusal(
        "hm::application::VerifyFrameSamples", "verifying sampled frames"),
        f"--int8-sample-verify: {run.status} {run.err!r}")

    print(f"{launches} launches, {len(failures)} failed expectations")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
