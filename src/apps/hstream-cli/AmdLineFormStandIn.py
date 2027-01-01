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
that ends at or before the launch's start or outlasts its time limit. Two more it ends once it holds the game,
and gives the game back: a memory profile it does not know and, on its default runner, a detector that passes
frames by. The application's own stitching benchmark is no option of its table.

The one application refuses each of those forms with one line and status 78, and reads nothing but the line,
the environment and the settings for it. It also refuses what it would end a launch for itself: a benchmark
without a time limit, a clip that does not fit, a pace given as 1 or 0, the video converter by an option, a
configuration that is not completed, a memory profile that is none, two tiles with another batch size, and the
sample application's tiled display on Program's line. A configuration root the environment names it takes
where the root is its own directory or a view of it: every file under the root its own file of that name,
and on a line that names no structural file none of its own files missing. It plays under the runner's
variable and says one line;
it calibrates for `-f`; and it shows the panorama's scaled window, whose size it says where the window is
captured: the size the picture is saved at, which is no more than 1600 by 900.

A launch that plays says three pairs and its last record, and leaves the game as a playback leaves it.
"""

import importlib.util
import json
import os
from pathlib import Path
import stat
import sys

import yaml

TOLD = json.loads(os.environ["LINE_FORM_STAND_IN"])
APPLICATION, FAULT = TOLD["application"], TOLD.get("fault")
RUNNER = "HSTREAM_AMD_PROGRAM_RUNNER"

# The options the launcher's table has, by the kind each takes: a value, or nothing. What the one application
# makes of a line's words is amd_sides/LineForms.py's.
VALUES = {"game-id", "enable-sources", "enable-sinks", "start-time", "time-limit", "clip-end-time", "options",
          "settings-overlay", "output-label", "label", "cfg-file", "render-window-id", "ui-preview-windows",
          "ui-preview-active", "stitch-frame-time", "clean-expected-invalidation-id", "progress-bar-lines",
          "progress-ui-lines", "progress-ui-refresh-ms", "progress-ui-start-threshold"}
FLAGS = {"stitching-calibration-only", "benchmark-stitching-only", "render-realtime", "progress-ui",
         "progress-ui-graph", "progress-ui-no-graph", "progress-ui-no-capture",
         "stitching-calibration-with-ice-mask", "force-reconfigure", "require-telemetry-replay",
         "benchmark-detection"}
# What the launcher's table has beside those, and the letters each program has.
LAUNCHERS = {"benchmark-stitching": False, "show-scaled": True, "show": False}
LETTERS = {"g": "game-id", "s": "start-time", "t": "time-limit", "c": "cfg-file"}
ASKS_THE_TABLE = {"--help", "-h", "-?", "--help-all"}
ARCHIVES = {"ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE", "ENCODE_PROGRAM_MOBILE_FILE", "ENCODE_STITCHED_FILE"}


def say(text):
    sys.stdout.write(text + "\n")
    sys.stdout.flush()


class Refused(Exception):
    """A form the one application does not take: what it is, and what to write instead."""


def line_forms():
    """The one application's reading of a launch's words (amd_sides/LineForms.py), which
    one_application_launch_test holds to the built program."""
    spec = importlib.util.spec_from_file_location(
        "line_forms", Path(__file__).parent / "amd_sides" / "LineForms.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


FORMS = line_forms()


def application_reads(words):
    """The one application's reading of a line's words: the options it holds, or the form it names."""
    try:
        return FORMS.read(words)
    except FORMS.NotTaken as form:
        raise Refused(form.what, form.write)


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


def files_below(directory):
    """Every file below a directory, by its name below it, with its identity behind its links. A directory
    is read once, by its identity; what cannot be walked is the root's to be refused for."""
    found, read = {}, set()

    def into(place, below):
        try:
            status = os.stat(place)
            names = sorted(os.listdir(place))
        except OSError:
            raise Refused("whose %s cannot be read" % below if below else "that cannot be listed")
        if (status.st_dev, status.st_ino) in read:
            raise Refused("whose %s leads to a directory that was read before" % below)
        read.add((status.st_dev, status.st_ino))
        for name in names:
            entry = below + "/" + name if below else name
            try:
                status = os.stat(os.path.join(place, name))
            except OSError:
                raise Refused("whose %s cannot be read" % entry)
            if stat.S_ISDIR(status.st_mode):
                into(os.path.join(place, name), entry)
            elif stat.S_ISREG(status.st_mode):
                found[entry] = (status.st_dev, status.st_ino)
            else:
                raise Refused("whose %s cannot be read" % entry)

    into(str(directory), "")
    return found


def root_asked(held):
    """The one application's question of a configuration root the environment names: its own directory, or a
    view of it. Every file under the root is the program's own file of that name; the two files both
    readers read are there; and on a line that names no structural file the root lacks none of the program's
    files."""
    root = os.environ.get("HM_CONFIG_ROOT")
    if not root or FAULT == "takes_any_root":
        return
    own = Path(os.path.realpath(Path(TOLD["structural"]).parent))
    if os.path.isdir(root) and os.path.samefile(root, own):
        return
    start = "start the desktop or the launch with HM_CONFIG_ROOT=%s, this program's own directory" % own

    def refused(what, write=start):
        raise Refused("a configuration root %s (HM_CONFIG_ROOT)" % what, write)

    if FAULT == "refuses_a_view":
        refused("whose ds_hockey_app_config.yaml is not this program's own")
    try:
        theirs = files_below(root)
    except Refused as unread:
        refused(unread.args[0])
    for name in sorted(theirs):
        if not (own / name).is_file():
            refused("whose %s is no file of this program's own configs" % name)
        status = os.stat(own / name)
        if (status.st_dev, status.st_ino) != theirs[name]:
            refused("whose %s is another file than this program's own" % name)
    for needed in ("baseline.yaml", "ds_hockey_app_config.yaml"):
        if needed not in theirs:
            refused("without " + needed)
    if "cfg-file" not in held:
        try:
            ours = files_below(own)
        except Refused:
            refused("beside this program's own configs, which cannot be listed")
        for name in sorted(ours):
            if name not in theirs:
                refused("without this program's %s, on a line that names no structural file" % name,
                        "name the root's ds_hockey_app_config.yaml with --cfg-file, or " + start)


def application_asks(held):
    """What the one application refuses of a line it could read: its configuration's root, its sinks, its
    window, its settings."""
    root_asked(held)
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
                      "or pool-frames (2..32))",
                      "correct output.rink-map: the application resolves it for this line too")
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
    if FAULT == "claims_and_gives_back" and game:
        # What a claim that was taken and given back leaves of a game: no path more or less and no file
        # changed; the time of the directory the claim stood in.
        claim = game / "_hockeymon" / "game-operation.yaml"
        claim.write_text("owner: stand-in\n")
        claim.unlink()
    say(line)
    sys.exit(1 if FAULT == "status_of_a_failure" else 78)


def saved(size):
    """The size the application saves a captured picture at: the picture's, or the largest of its shape
    within 1600 by 900."""
    scale = min(1.0, 1600 / size[0], 900 / size[1])
    return size if scale >= 1.0 else (max(1, round(size[0] * scale)), max(1, round(size[1] * scale)))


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
        # The window of the panorama of two 8K cameras: the ratio of the larger camera's width, in the
        # panorama's shape.
        ratio = 1.0 if FAULT == "window_not_scaled" else float(held.get("show-scaled", 1))
        size = (int(7680 * ratio) & ~1, int(2026 * ratio) & ~1)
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
                    say("runtime preview frame channel=%s path=%s width=%d height=%d" %
                        (asked[1], asked[2], *saved(size)))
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
    # What the launcher's main ends a launch for once it has read the game's settings, under the game's locks:
    # a clip that does not fit, before it claims the game; and a memory profile it does not know and, on its
    # default runner, a detector that passes frames by, once it holds the game. A journal's time changes, and
    # for a launch that held the game the time of the state's directory, in which the claim is made and
    # removed; nothing else of the game.
    ended, claimed = None, FAULT == "main_claims"
    clip = clip_refused(held)
    if clip and FAULT != "takes_any_clip":
        ended = ("INVALID_ARGUMENT", clip)
    named = dict(option.split("=", 1) for group in held.get("options", []) for option in group.split(",")
                 if "=" in option)
    profile = named.get("runtime.gpu_memory_profile")
    if ended is None and profile is not None and profile not in ("auto", "low", "standard"):
        ended, claimed = ("INVALID_ARGUMENT", "runtime.gpu_memory_profile must be auto, low, or standard (got '%s')" %
                          profile), True
    if ended is None and runner != "streaming" and named.get("pipeline.primary-gie.interval", "0") != "0" and (
            FAULT != "plays_any_interval"):
        ended, claimed = ("UNIMPLEMENTED", "AMD Program currently requires pipeline.primary-gie.interval=0"), True
    if ended is not None:
        state = Path(os.environ["HM_GAME_DIR"]) / held["game-id"] / "_hockeymon"
        if state.is_dir():
            (state / ".hstream-rink-journal-v1").touch()
            if claimed:
                (state / "game-operation.yaml").write_text("owner: stand-in\n")
                (state / "game-operation.yaml").unlink()
            if FAULT == "main_writes_the_settings" and (state / "config.yaml").exists():
                (state / "config.yaml").write_text((state / "config.yaml").read_text() + "# written\n")
        say("hstream-cli: %s: %s" % ended)
        return 1
    if runner not in ("", "default", "streaming") and FAULT != "takes_any_runner":
        say("hstream-cli: INVALID_ARGUMENT: %s is default or streaming" % RUNNER)
        return 1
    if runner == "streaming" and FAULT != "no_record":
        say("HSTREAM_AMD_RUNNER runner=streaming selected-by=" + RUNNER)
    return plays(held, Path(os.environ["HM_GAME_DIR"]) / held["game-id"])


if __name__ == "__main__":
    sys.exit(main())
