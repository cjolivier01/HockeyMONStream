#!/usr/bin/env python3
"""A program that answers a launch's line as each of the two AMD programs does, without a device.

    AmdLineFormStandIn.py WORDS...

It is what amd_line_form_case_test plays the cases of a line's remaining forms against (AmdLineFormCases.py):
the cases' expectations are held to a program that meets them in each of the two roles, and to the same
program doing one thing wrong.

LINE_FORM_STAND_IN is a JSON document:
    application  true: the one application's role; false: the AMD launcher's
    structural   the one structural file a launch that names none reads
    fault        the one thing it does wrong, or nothing (the names are the branches below)

The launcher reads a line with its option parser, which knows the launcher's own options and letters, takes
an option's next word for its value whatever it begins with, takes a flag that is given a value, answers a
word that asks for its option table and turns down a word of its own and an option it does not know. It
plays whatever its parser takes: any set of sinks, a line without its sources, a structural file of the
launch's own, its own two benchmarks, the settings of any layer. Under its runner's variable it says a record
for `streaming` and refuses a word that names no runner. `-f` calibrates the game again. A scaled window is
the panorama's line's alone, and its size is said in a record.

The launcher ends two launches before it claims a game: a benchmark of its own without a duration, and a clip
that ends at or before the launch's start or outlasts its time limit. The application's own stitching benchmark
is no option of its table.

The one application refuses each of those forms with one line and status 78, and reads nothing but the line,
the environment and the settings for it. It also refuses what it would end a launch for itself: a benchmark
without a time limit, a clip that does not fit, a pace given as 1 or 0, the video converter by an option, a
configuration that is not completed, a memory profile that is none, two tiles with another batch size, and the
sample application's tiled display on Program's line. It plays under the runner's variable and says one line; it calibrates
for `-f`; and it shows the panorama's scaled window, whose size it says where the window is captured.

A launch that plays says three pairs and its last record, and leaves the game as a playback leaves it.
"""

import json
import os
from pathlib import Path
import sys

import yaml

TOLD = json.loads(os.environ["LINE_FORM_STAND_IN"])
APPLICATION, FAULT = TOLD["application"], TOLD.get("fault")
RUNNER = "HSTREAM_AMD_PROGRAM_RUNNER"

# The options both programs' tables have, by the kind each takes: a value, or nothing.
VALUES = {"game-id", "enable-sources", "enable-sinks", "start-time", "time-limit", "clip-end-time", "options",
          "settings-overlay", "output-label", "label", "cfg-file", "render-window-id", "ui-preview-windows",
          "ui-preview-active", "stitch-frame-time", "clean-expected-invalidation-id", "progress-bar-lines",
          "progress-ui-lines", "progress-ui-refresh-ms", "progress-ui-start-threshold"}
NUMBERS = {"render-window-id", "progress-bar-lines", "progress-ui-lines", "progress-ui-refresh-ms",
           "progress-ui-start-threshold"}
FLAGS = {"stitching-calibration-only", "benchmark-stitching-only", "render-realtime", "progress-ui",
         "progress-ui-graph", "progress-ui-no-graph", "progress-ui-no-capture",
         "stitching-calibration-with-ice-mask", "force-reconfigure", "require-telemetry-replay",
         "benchmark-detection"}
# What the launcher's table has beside those, and the letters each program has.
LAUNCHERS = {"benchmark-stitching": False, "show-scaled": True, "show": False}
LETTERS = {"g": "game-id", "s": "start-time", "t": "time-limit", "c": "cfg-file"}
ASKS_THE_TABLE = {"--help", "-h", "-?", "--help-all"}
QUESTIONS = ASKS_THE_TABLE | {"--help-gst", "--version", "-v", "--version-all", "--benchmark-backend",
                              "--program-batch-capabilities"}
ARCHIVES = {"ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE", "ENCODE_PROGRAM_MOBILE_FILE", "ENCODE_STITCHED_FILE"}

INT8 = ("the sampler of INT8 calibration images",
        "leave it out: the AMD detector runs FP16 or FP32 and has no INT8 engine to calibrate")
A_GAME = "write -g GAME --enable-sources=URI-MULTIPLE, which plays a game's two cameras"
# The options and the letters the one application names.
NAMED = {
    "benchmark-stitching": ("the AMD launcher's own stitching benchmark",
                            "write --benchmark-stitching-only, which measures this program's graph"),
    "show-stitching": ("the stitcher's own window",
                       "write --stitching-calibration-only with --enable-sinks=RENDER, which shows the panorama"),
    "show-playtracker": ("the play tracker's own window", "leave it out: a preview's Play layer draws the play tracker"),
    "headless-render-video": ("a render sink that shows no picture",
                              "write --enable-sinks=FAKE, which plays into no window"),
    "ui-preview-realtime": ("the old name of a preview's pace", "write --render-realtime"),
    "int8-sample-output": INT8, "int8-sample-count": INT8, "int8-sample-width": INT8, "int8-sample-height": INT8,
    "web-preview-run-id": ("a browser's preview session",
                           "leave it out: a preview of this program is --enable-sinks=RENDER"),
    "source-render-window-ids": ("the cameras' own render windows",
                                 "write each camera as a channel of --ui-preview-windows, source0:WINDOW"),
    "tiledtext": ("the tiled display's labels", "leave it out: this program's graph has no tiled display"),
    "dump-pipeline-dot": ("a dot file of the pipeline", "leave it out"),
    "gpu-id": ("the NVIDIA application's option for the device", "write --options=runtime.amd.gpu_id=N"),
    "input-uri": ("one stream by its address", A_GAME),
}
NAMED_LETTERS = {
    "o": ("the AMD launcher's letter for a launch's options", "write --options=KEY=VALUE"),
    "p": ("the NVIDIA application's letter for a launch's options", "write --options=KEY=VALUE"),
    "e": ("the NVIDIA application's letter for a launch's sources", "write --enable-sources=URI-MULTIPLE"),
    "k": ("the NVIDIA application's letter for a launch's sinks", "write --enable-sinks=SINKS"),
    "x": ("the NVIDIA application's letter for the device", "write --options=runtime.amd.gpu_id=N"),
    "d": ("the NVIDIA application's letter for a dot file of the pipeline", "leave it out"),
    "i": ("the NVIDIA application's letter for one stream by its address", A_GAME),
}


def say(text):
    sys.stdout.write(text + "\n")
    sys.stdout.flush()


class Refused(Exception):
    """A form the one application does not take: what it is, and what to write instead."""


def plain(number):
    return number.isdigit() and len(number) <= 9 and not (len(number) > 1 and number[0] == "0")


def application_reads(words):
    """The one application's reading of a line's words: the options it holds, or the form it names."""
    if not words:
        raise Refused("a launch of no words", "write -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=SINKS")
    held, index = {}, 0
    while index < len(words):
        word = words[index]
        index += 1
        if word in QUESTIONS or word.split("=")[0] in QUESTIONS:
            raise Refused("a question among a launch's words (%s)" % word, "ask it alone")
        if word == "--":
            raise Refused("the word that ends a line's options (--)",
                          "leave it out: every word of a launch's line is an option or an option's value")
        value = None
        if word.startswith("--"):
            name, _, behind = word[2:].partition("=")
            given = "=" in word
            if name in NAMED:
                raise Refused("%s (--%s)" % (NAMED[name][0], name), NAMED[name][1])
            if name in FLAGS:
                if given:
                    raise Refused("a flag that is given a value (%s)" % word, "write --" + name)
                held[name] = True
                continue
            if name not in VALUES and name != "show-scaled":
                # A word this unit does not name: a launch nobody plays.
                held.setdefault("unknown", word)
                if not given and index < len(words) and not words[index].startswith("-"):
                    index += 1
                continue
            value = behind if given else None
        elif len(word) == 2 and word[0] == "-" and word[1] == "f":
            held["force-reconfigure"] = True
            continue
        elif len(word) == 2 and word[0] == "-" and word[1] in LETTERS:
            name = LETTERS[word[1]]
        elif word.startswith("-t="):
            name, value = "time-limit", word[3:]
        elif len(word) == 2 and word[0] == "-":
            if word[1] in NAMED_LETTERS:
                raise Refused("%s (%s)" % (NAMED_LETTERS[word[1]][0], word), NAMED_LETTERS[word[1]][1])
            held.setdefault("unknown", word)
            continue
        elif len(word) > 2 and word[0] == "-":
            raise Refused("letters in a group, or a letter with its value attached (%s)" % word,
                          "write each option as a word of its own, and its value as --name=value")
        else:
            raise Refused("a word that is neither an option nor an option's value (%s)" % word,
                          "write it as --name=value")
        if value is None:
            if index >= len(words):
                held.setdefault("unknown", word)
                break
            value = words[index]
            if value.startswith("-"):
                raise Refused("a value that begins with a dash as a word of its own (%s %s)" % (word, value),
                              "write --%s=%s" % (name, value))
            index += 1
        if name in NUMBERS and not plain(value):
            raise Refused("a number the two option tables do not read alike (--%s=%s)" % (name, value),
                          "write it in decimal digits with no nought before them")
        if name in ("game-id", "enable-sinks", "enable-sources") and name in held:
            what = {"game-id": "the game", "enable-sinks": "the sinks", "enable-sources": "the sources"}[name]
            raise Refused("%s named twice (--%s)" % (what, name), "name %s once" % ("it" if name == "game-id" else "them"))
        if name == "options":
            held.setdefault("options", []).append(value)
        else:
            held[name] = value
    for flag, name in (("benchmark-detection", "detection"), ("benchmark-stitching-only", "stitching")):
        if held.get(flag) and "time-limit" not in held:
            if "clip-end-time" in held:
                raise Refused("a benchmark's duration by a clip's end (--clip-end-time)", "write --time-limit=SECONDS")
            raise Refused("the %s benchmark without a time limit (--%s)" % (name, flag), "write --time-limit=SECONDS")
    if "game-id" in held and "enable-sinks" in held and "enable-sources" not in held:
        raise Refused("a line that does not name its sources", "write --enable-sources=URI-MULTIPLE")
    return held


def launcher_reads(words):
    """The AMD launcher's reading: the options its parser holds; it ends the launch for what it turns down."""
    held, index = {}, 0

    def turned_down(text):
        say("hstream-cli: INVALID_ARGUMENT: " + text)
        sys.exit(1)

    while index < len(words):
        word = words[index]
        index += 1
        if word in ASKS_THE_TABLE:
            say("Usage:\n  hstream-cli [OPTION…]")
            sys.exit(0)
        if word == "--":
            break
        if word.startswith("--"):
            name, _, behind = word[2:].partition("=")
            given = "=" in word
            if name == "benchmark-stitching-only":
                turned_down("Unknown option --" + name)
            if name in FLAGS or LAUNCHERS.get(name) is False:
                held[name] = True
                continue
            if name not in VALUES and not LAUNCHERS.get(name):
                turned_down("Unknown option --" + name)
            value = behind if given else None
        elif len(word) >= 2 and word[0] == "-" and word[1] in "gstco" and (len(word) == 2 or word[2] == "="):
            name = dict(LETTERS, o="options")[word[1]]
            value = word[3:] if len(word) > 2 else None
        elif word == "-f":
            held["force-reconfigure"] = True
            continue
        elif word.startswith("-") and len(word) > 1:
            if FAULT == "plays_an_unknown_option":
                continue
            turned_down("Unknown option " + word)
        else:
            turned_down("Unexpected positional argument")
        if value is None:
            if index >= len(words):
                turned_down("Missing argument for " + word)
            value = words[index]
            index += 1
        if name == "options":
            held.setdefault("options", []).append(value)
        else:
            held[name] = value
    if "show-scaled" in held and not held.get("stitching-calibration-only"):
        turned_down("--show-scaled requires a nonnegative stitched-preview scale in calibration-only mode")
    return held


def clip_refused(held):
    """Why both programs end a launch for its clip, in the words both say, or nothing."""
    if "clip-end-time" not in held:
        return None
    start, end = float(held.get("start-time", 0)), float(held["clip-end-time"])
    if end <= start:
        return "--clip-end-time must be later than --start-time"
    if "time-limit" in held and float(held["time-limit"]) < end - start:
        return "--time-limit ends before --clip-end-time"
    return None


def options_of(held):
    """The line's options, key by key as the line writes them: of a key written twice, the first of a group
    and the last group."""
    named = {}
    for group in held.get("options", []):
        first = {}
        for item in group.split(","):
            key, _, value = item.partition("=")
            first.setdefault(key, value)
        named.update(first)
    return named


def settings():
    path = os.environ.get("HSTREAM_USER_CONFIG_SNAPSHOT")
    return (yaml.safe_load(Path(path).read_text()) or {}).get("values") or {} if path else {}


def application_asks(held):
    """What the one application refuses of a line it could read: its sinks, its window, its settings."""
    sinks = set(held.get("enable-sinks", "").split(","))
    stage, values = bool(held.get("stitching-calibration-only")), settings()
    if not stage and "FAKE" in sinks and sinks & ARCHIVES:
        raise Refused("the sink that discards beside %s (--enable-sinks=%s)" % (
            "a preview and archives" if "RENDER" in sinks else "archives", ",".join(sorted(sinks))),
            "leave FAKE out: it adds nothing to a launch that writes an archive")
    if "show-scaled" in held:
        ratio = float(held["show-scaled"])
        if ratio == 0:
            raise Refused("a window scaled to nought (--show-scaled=0)",
                          "write --enable-sinks=FAKE, which plays into no window")
        if not stage:
            raise Refused("the panorama's scaled window on a line that is not the panorama's (--show-scaled)",
                          "leave it out: Program's preview has the size its settings give; the panorama's line is "
                          "--stitching-calibration-only")
        if "RENDER" not in sinks:
            raise Refused("the panorama's scaled window without the render sink (--show-scaled)",
                          "write --enable-sinks=RENDER beside it")
    root = os.environ.get("HM_CONFIG_ROOT")
    if root and not Path(root).samefile(Path(TOLD["structural"]).parent):
        raise Refused("a configuration root whose ds_hockey_app_config.yaml is not this program's own (HM_CONFIG_ROOT)",
                      "unset HM_CONFIG_ROOT, or name the root this program is installed with")
    cropper = (values.get("pipeline") or {}).get("hmplaycropper") or {}
    for crop, names in ((True, ("no-crop", "no_crop")), (False, ("output-width", "output_width", "output-height",
                                                                "output_height"))):
        for name in names:
            for owned in ("properties", "private-properties"):
                if name in (cropper.get(owned) or {}):
                    raise Refused("the cropper's own property map for its %s (pipeline.hmplaycropper.%s.%s)" % (
                        "crop" if crop else "size", owned, name),
                        "write apply_camera.crop_output_image, or pipeline.hmplaycropper.no-crop" if crop
                        else "write video_out.output_width and video_out.output_height")
    for key in ("ui-preview", "ui_preview"):
        if ((values.get("pipeline") or {}).get("hmstitcher") or {}).get(key) and "ui-preview-windows" not in held:
            raise Refused("the stitcher's own preview sink (pipeline.hmstitcher.%s)" % key,
                          "take the key out of the settings: --stitching-calibration-only with --enable-sinks=RENDER "
                          "shows the panorama")
    rink_map = (values.get("output") or {}).get("rink-map") or {}
    if stage and rink_map.get("size", "compact") not in ("icon", "compact", "standard", "large"):
        raise Refused("the output's rink map by settings that do not resolve (Invalid output.rink-map size, position "
                      "or pool-frames (2..32))", "correct output.rink-map: the application resolves it for this line too")
    clip = clip_refused(held)
    if clip:
        raise Refused("a clip both programs end a launch for (%s)" % clip,
                      "write a --clip-end-time behind the launch's start, and a --time-limit that covers the clip or "
                      "none")
    named = options_of(held)
    if named.get("playback.realtime") in ("0", "1"):
        raise Refused("a pace the application does not read (playback.realtime: Invalid playback settings: bad "
                      "conversion)", "write playback.realtime as true or false")
    for key in named:
        if key.replace("-", "_") in ("runtime.video_converter", "pipeline.application.video_converter"):
            raise Refused("the video converter by an option of the line (--options=%s: Video converter selection "
                          "must be set in YAML config files)" % key,
                          "leave it out: this program has one converter, for both of the names a settings file can "
                          "hold")
    if named.get("pipeline.application.complete-configuration") == "0":
        raise Refused("a launch whose configuration is not completed (pipeline.application.complete-configuration "
                      "is nought or not there)",
                      "leave the key as the bundled structural file has it, 1: without it the application reads no "
                      "game, neither its cameras nor its calibration")
    for key in ("runtime.gpu-memory-profile", "runtime.gpu_memory_profile"):
        if key in named:
            profile = named[key].lower().replace("_", "-")
            profile = {"low-memory": "low", "full": "standard", "normal": "standard"}.get(profile, profile)
            if profile not in ("auto", "low", "standard"):
                raise Refused("a memory profile that is none (runtime.gpu_memory_profile must be auto, low, or "
                              "standard (got '%s'))" % profile, "write auto, low or standard")
            break
    batch = named.get("pipeline.primary-gie.batch-size")
    if named.get("pipeline.primary-gie.tiled-inference.enable") == "1" and batch is not None and batch != "2":
        raise Refused("two tiles with a batch size that is not two (pipeline.primary-gie.batch-size=%s: Two-tile "
                      "inference requires primary-gie.batch-size=2)" % batch,
                      "write 2, or leave the batch size out: two tiles choose it")
    display = named.get("pipeline.tiled-display.enable")
    if not stage and display is not None and display != "0":
        raise Refused("the sample application's tiled display (pipeline.tiled-display.enable=%s)" % display,
                      "leave it at 0, as the bundled structural file has it: this program plays one Program picture "
                      "and has no tiler")
    if not stage and sinks == {"RENDER", "FAKE"} and any(
            option.startswith("pipeline.primary-gie.interval=") and not option.endswith("=0")
            for option in held.get("options", [])):
        return ("a preview and the sink that discards beside a detector that passes frames by "
                "(pipeline.primary-gie.interval with RENDER and FAKE)")
    structural = held.get("cfg-file")
    if structural and not Path(structural).samefile(TOLD["structural"]):
        return ("a structural file of the launch's own (--cfg-file %s): the one application for AMD reads the "
                "bundled ds_hockey_app_config.yaml alone" % structural)
    return None


def refuse(line, game=None):
    if FAULT == "says_more":
        say("AMD runtime: a note.")
    if FAULT == "touches_the_game" and game:
        (game / "_hockeymon" / "manifest.json").write_text("{}")
    say(line)
    sys.exit(1 if FAULT == "status_of_a_failure" else 78)


def plays(held, game):
    """A launch that plays: a calibration where the line forces one, the window, three pairs and the last
    record."""
    state = game / "_hockeymon"
    claim = state / "game-operation.yaml"
    claim.write_text("owner: stand-in\n")
    forced = held.get("force-reconfigure")
    if forced and FAULT != "does_not_calibrate" and (state / "hm_project.pto").exists():
        project = state / "hm_project.pto"
        project.write_text(project.read_text() + "# again\n")
        say("HSTREAM_CALIBRATION stage=calibration status=complete message=Stitching calibration complete")
    stage, sinks = bool(held.get("stitching-calibration-only")), set(held.get("enable-sinks", "").split(","))
    size = None
    if stage and "RENDER" in sinks and float(held.get("show-scaled", 1)) != 0:
        ratio = 1.0 if FAULT == "window_not_scaled" else float(held.get("show-scaled", 1))
        size = (int(1920 * ratio) & ~1, int(620 * ratio) & ~1)
        if FAULT == "odd_window":
            size = (size[0] + 1, size[1])
        if not APPLICATION:
            say("HSTREAM_AMD_STITCHED_PREVIEW width=%d height=%d" % size)
    if held.get("benchmark-stitching") or held.get("benchmark-detection") or held.get("benchmark-stitching-only"):
        say("HSTREAM_BENCHMARK frames=3")
    else:
        for pair in range(3):
            say("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (pair, 3_000_000_000 + pair * 16_683_333))
            if pair == 0 and APPLICATION and size and "show-scaled" in held:
                asked = sys.stdin.readline().split()
                if len(asked) == 3 and asked[0] == "@capture-preview-frame":
                    say("runtime preview frame channel=%s path=%s width=%d height=%d" % (asked[1], asked[2], *size))
        say("HSTREAM_AMD_COMPLETE frames=3 track-observations=0")
    if FAULT != "leaves_a_claim":
        claim.unlink()
    return 0


def main():
    words = sys.argv[1:]
    runner = os.environ.get(RUNNER, "")
    if APPLICATION:
        try:
            held = application_reads(words)
            if "unknown" in held or not all(name in held for name in ("game-id", "enable-sinks", "enable-sources")):
                refuse("The AMD application does not yet support starting a launch: %s (hm::application::StartUp)" %
                       " ".join(words))
            game = Path(os.environ["HM_GAME_DIR"]) / held["game-id"]
            if FAULT == "plays_a_named_form":
                return plays(held, game)
            stands = application_asks(held)
            if stands:
                refuse("The AMD application does not yet support %s (hm::application::StartUp)" % stands, game)
        except Refused as form:
            if FAULT == "plays_a_named_form" and "-o" in words:
                held = launcher_reads(words)
                return plays(held, Path(os.environ["HM_GAME_DIR"]) / held["game-id"])
            what, write = form.args
            if FAULT == "other_words":
                write = write.replace("write", "say")
            game = None
            for index, word in enumerate(words):
                if word == "-g" and index + 1 < len(words):
                    game = Path(os.environ["HM_GAME_DIR"]) / words[index + 1]
            refuse("The AMD application does not take %s: %s (hm::application::StartUp)" % (what, write),
                   game if game and game.is_dir() else None)
        if runner and FAULT != "no_line":
            say("AMD session: %s=%s is ignored: this program has one Program graph." % (RUNNER, runner))
        if runner == "streaming" and FAULT == "says_the_record":
            say("HSTREAM_AMD_RUNNER runner=streaming selected-by=" + RUNNER)
        return plays(held, game)
    held = launcher_reads(words)
    if "game-id" not in held or "enable-sinks" not in held:
        say("hstream-cli: INVALID_ARGUMENT: Program requires --game-id and --enable-sinks")
        return 1
    if FAULT == "refuses_its_letter" and "-o" in words:
        say("hstream-cli: INVALID_ARGUMENT: Unknown option -o")
        return 1
    if held.get("benchmark-detection") and "time-limit" not in held and "clip-end-time" not in held and (
            FAULT != "benchmarks_without_a_duration"):
        say("hstream-cli: INVALID_ARGUMENT: A benchmark requires FAKE output and a finite video duration")
        return 1
    clip = clip_refused(held)
    if clip and FAULT != "takes_any_clip":
        say("hstream-cli: INVALID_ARGUMENT: " + clip)
        return 1
    if runner not in ("", "default", "streaming") and FAULT != "takes_any_runner":
        say("hstream-cli: INVALID_ARGUMENT: %s is default or streaming" % RUNNER)
        return 1
    if runner == "streaming" and FAULT != "no_record":
        say("HSTREAM_AMD_RUNNER runner=streaming selected-by=" + RUNNER)
    return plays(held, Path(os.environ["HM_GAME_DIR"]) / held["game-id"])


if __name__ == "__main__":
    sys.exit(main())
