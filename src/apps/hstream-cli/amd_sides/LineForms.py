"""A launch's words as the one application for AMD reads them for the forms it does not take, in Python.

The AMD start-up refuses a form of a launch's line that the application does not take and no unit opens by
the form's name, with what to write instead (LaunchForms.h, LineFormRefused): a word of the AMD launcher's own
or of the NVIDIA application's, a letter one of the two option tables does not have, a question among other
words, what the two tables do not read alike, a line without its sources, a benchmark without a time limit.
How the two tables take a long option is the start-up's to say (Startup.cpp, KindOf), and the three sets
below say it again.

The start-up comes to this reading for a line it reads no playback of. A line whose every word is a playback's
is asked the playback's questions first, the job's among them (JobLaunch.h): a job's line that is a benchmark's
is refused there by the job's name, with a time limit or without, and never reaches the form of a benchmark
without one.

This is that reading for the tests that launch a program. `read(words)` gives the options a line holds, or
raises NotTaken with the form's name and what to write; `sentence(what, write)` is the line the start-up says
for one. one_application_launch_test holds it to the built program: every line that test sees refused at the
start-up is refused in the words this gives for it. The cases' stand-in (AmdLineFormStandIn.py) answers by it,
so the cases that need no device are played against the reading the program is held to.
docs/gpu-backend-one-application-plan.md, unit 31h.
"""

START_UP = "hm::application::StartUp"

# How the start-up's two tables take a long option: bare, with a number both have to read alike, or with a
# value. A word of none of the three is no word of a line to this reading.
BARE = {"stitching-calibration-only", "benchmark-stitching-only", "render-realtime", "show", "progress-ui",
        "progress-ui-graph", "progress-ui-no-graph", "progress-ui-no-capture",
        "stitching-calibration-with-ice-mask", "force-reconfigure", "require-telemetry-replay",
        "benchmark-detection", "stitching-materialize-selected-frames", "encode-job"}
NUMBERS = {"render-window-id", "progress-bar-lines", "progress-ui-lines", "progress-ui-refresh-ms",
           "progress-ui-start-threshold", "stitching-player-scan-interval-ms",
           "stitching-player-scan-frame-count"}
VALUES = NUMBERS | {"game-id", "enable-sources", "enable-sinks", "start-time", "time-limit", "clip-end-time",
                    "options", "settings-overlay", "output-label", "label", "ui-preview-windows",
                    "ui-preview-active", "stitch-frame-time", "clean-expected-invalidation-id", "cfg-file",
                    "stitching-player-scan-output", "stitching-player-scan-reference",
                    "stitching-player-scan-playback-start", "stitch-rotate-degrees", "show-scaled"}
# The letters a line may hold as words of their own: four before their value, and one bare.
LETTERS = {"g": "game-id", "s": "start-time", "t": "time-limit", "c": "cfg-file"}
BARE_LETTERS = {"f": "force-reconfigure"}
# The words that ask the application about itself, which it answers where one stands alone.
QUESTIONS = {"--help", "-h", "-?", "--help-all", "--help-gst", "--version", "-v", "--version-all",
             "--benchmark-backend", "--program-batch-capabilities"}

INT8 = ("the sampler of INT8 calibration images",
        "leave it out: the AMD detector runs FP16 or FP32 and has no INT8 engine to calibrate")
A_GAME = "write -g GAME --enable-sources=URI-MULTIPLE, which plays a game's two cameras"
# The long options that are named: the first is the AMD launcher's own, the others the NVIDIA application's.
NAMED = {
    "benchmark-stitching": ("the AMD launcher's own stitching benchmark",
                            "write --benchmark-stitching-only, which measures this program's graph"),
    "show-stitching": ("the stitcher's own window",
                       "write --stitching-calibration-only with --enable-sinks=RENDER, which shows the panorama"),
    "show-playtracker": ("the play tracker's own window",
                         "leave it out: a preview's Play layer draws the play tracker"),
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
# A letter one of the two tables does not have: `-o` is the launcher's, the others the application's.
NAMED_LETTERS = {
    "o": ("the AMD launcher's letter for a launch's options", "write --options=KEY=VALUE"),
    "p": ("the NVIDIA application's letter for a launch's options", "write --options=KEY=VALUE"),
    "e": ("the NVIDIA application's letter for a launch's sources", "write --enable-sources=URI-MULTIPLE"),
    "k": ("the NVIDIA application's letter for a launch's sinks", "write --enable-sinks=SINKS"),
    "x": ("the NVIDIA application's letter for the device", "write --options=runtime.amd.gpu_id=N"),
    "d": ("the NVIDIA application's letter for a dot file of the pipeline", "leave it out"),
    "i": ("the NVIDIA application's letter for one stream by its address", A_GAME),
}
ONCE = {"game-id": "the game", "enable-sinks": "the sinks", "enable-sources": "the sources"}
BENCHMARKS = {"benchmark-detection": "detection", "benchmark-stitching-only": "stitching"}


class NotTaken(Exception):
    """A form the one application does not take: what it is, and what to write instead."""

    def __init__(self, what, write):
        super().__init__(what, write)
        self.what, self.write = what, write


def sentence(what, write, function=START_UP):
    """The line the application says of a form it does not take."""
    return "The AMD application does not take %s: %s (%s)\n" % (what, write, function)


def plain(number):
    """A number both tables read alike: decimal digits with no nought before them, short enough for an int."""
    return number.isdigit() and number.isascii() and len(number) <= 9 and not (len(number) > 1 and number[0] == "0")


def read(words):
    """The options a line's words hold, by their long names: True for one that stands bare, the value of one
    that takes a value (of `options`, each group in a list), under `benchmark` the first benchmark's flag, and
    under `unknown` the first word neither table has. Raises NotTaken for the first word that is a form the
    application does not take, and behind the words for a benchmark without a time limit and for a line that
    names a game and its sinks and not its sources. A line of questions alone holds nothing: the application
    answers it."""
    if not words:
        raise NotTaken("a launch of no words", "write -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=SINKS")
    held = {}
    if all(word in QUESTIONS for word in words):
        return held
    index = 0
    while index < len(words):
        word = words[index]
        index += 1
        if word in QUESTIONS or word.split("=")[0] in QUESTIONS:
            raise NotTaken("a question among a launch's words (%s)" % word, "ask it alone")
        if word == "--":
            raise NotTaken("the word that ends a line's options (--)",
                           "leave it out: every word of a launch's line is an option or an option's value")
        value = None
        if word.startswith("--"):
            name, _, behind = word[2:].partition("=")
            given = "=" in word
            if name in NAMED:
                raise NotTaken("%s (--%s)" % (NAMED[name][0], name), NAMED[name][1])
            if name in BARE:
                if given:
                    raise NotTaken("a flag that is given a value (%s)" % word, "write --" + name)
                held[name] = True
                if name in BENCHMARKS:
                    held.setdefault("benchmark", name)
                continue
            if name not in VALUES:
                # A word of neither table and not of the list: not named, and neither is the word behind it,
                # which may be its value.
                held.setdefault("unknown", word)
                if not given and index < len(words) and not words[index].startswith("-"):
                    index += 1
                continue
            value = behind if given else None
        elif len(word) == 2 and word[0] == "-" and word[1] in BARE_LETTERS:
            held[BARE_LETTERS[word[1]]] = True
            continue
        elif len(word) == 2 and word[0] == "-" and word[1] in LETTERS:
            name = LETTERS[word[1]]
        elif word.startswith("-t="):
            name, value = "time-limit", word[3:]
        elif len(word) == 2 and word[0] == "-":
            if word[1] in NAMED_LETTERS:
                raise NotTaken("%s (%s)" % (NAMED_LETTERS[word[1]][0], word), NAMED_LETTERS[word[1]][1])
            # A letter neither table has: both refuse it, in their own words. The word behind it is not judged.
            held.setdefault("unknown", word)
            if index < len(words) and not words[index].startswith("-"):
                index += 1
            continue
        elif len(word) > 2 and word[0] == "-":
            raise NotTaken("letters in a group, or a letter with its value attached (%s)" % word,
                           "write each option as a word of its own, and its value as --name=value")
        else:
            raise NotTaken("a word that is neither an option nor an option's value (%s)" % word,
                           "write it as --name=value")
        if value is None:
            # A value's option as the line's last word: both tables refuse it alike.
            if index >= len(words):
                held.setdefault("unknown", word)
                break
            value = words[index]
            if value.startswith("-"):
                raise NotTaken("a value that begins with a dash as a word of its own (%s %s)" % (word, value),
                               "write --%s=%s" % (name, value))
            index += 1
        if name in NUMBERS and not plain(value):
            raise NotTaken("a number the two option tables do not read alike (--%s=%s)" % (name, value),
                           "write it in decimal digits with no nought before them")
        if name in ONCE and name in held:
            raise NotTaken("%s named twice (--%s)" % (ONCE[name], name),
                           "name %s once" % ("it" if name == "game-id" else "them"))
        if name == "options":
            held.setdefault("options", []).append(value)
        else:
            held[name] = value
    # A benchmark without a time limit, by the first of the two flags the line holds.
    if "benchmark" in held and "time-limit" not in held:
        if "clip-end-time" in held:
            raise NotTaken("a benchmark's duration by a clip's end (--clip-end-time)", "write --time-limit=SECONDS")
        raise NotTaken("the %s benchmark without a time limit (--%s)" % (BENCHMARKS[held["benchmark"]],
                                                                         held["benchmark"]),
                       "write --time-limit=SECONDS")
    if "game-id" in held and "enable-sinks" in held and "enable-sources" not in held:
        raise NotTaken("a line that does not name its sources", "write --enable-sources=URI-MULTIPLE")
    return held


def named(words):
    """The line the start-up says of a launch's words where one of them is a form the application does not
    take, or nothing."""
    try:
        read(list(words))
    except NotTaken as form:
        return sentence(form.what, form.write)
    return None
