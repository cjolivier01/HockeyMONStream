#!/usr/bin/env python3
"""The list of the main window's line (WindowLine.py), held to the window's own source.

The one application's start-up for AMD opens the desktop's main window's line that plays (unit 30h), and what
it was shown to read is a list: every word, every key of `--options` and every variable of the launch's
environment, each with what the application does with it on a line that plays. The window's source cannot be
changed for that and is not included from it: this test reads it as text, and fails where the list and the
source part.
  - Every string of HStreamWindow::pipelineArguments that begins with a dash is a word of the list, as often
    as the list says, and every word of the list stands there. So does each statement the cases' lines follow.
  - The three controls whose own functions add words are called once each, and the strings of their functions
    are the list's; the rink framing's four switches and the player analytics' switches are the sources'.
  - The names HStreamWindow::enabledSinkNames gives a line's sinks are the list's.
  - The window's constants have their literal values: the group of options of a stitched preview, the scale of
    a stitched preview of its own, the default number of calibration frames.
  - Every variable HStreamWindow::startPipeline puts into the launch's environment or takes out of it is a
    variable of the list, as often as the list says, with what two more functions do for the native runner.
  - A key the list calls open stands as a line of one of the start-up's two tables, and no other key of the
    calibration's settings does.
  - The lines the cases build hold listed words alone, in the window's order.

Arguments: HStreamWindow.cpp, RinkFramingControls.cpp, PlayerAnalyticsControls.cpp, TelemetryReplayControls.cpp,
amd_sides/ProgramLaunch.h, amd_sides/CalibrationLaunch.h, the baseline.
"""
import collections
import re
import sys

import WindowLine as window

failures = []
checked = 0


def expect(condition, what):
    global checked
    checked += 1
    if not condition:
        failures.append(what)
        print("FAILED:", what)


def code(text):
    """C++ source without its comments; string and character literals are kept whole."""
    pattern = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', re.S)
    return pattern.sub(lambda found: found[0] if found[0][0] in "\"'" else " ", text)


def body(text, signature):
    """The text of the function whose definition begins with `signature`, from there to the brace that closes
    it at the start of a line; nothing where the source has no such function."""
    start = text.find("\n" + signature)
    end = text.find("\n}\n", start) if start >= 0 else -1
    return text[start:end] if end >= 0 else ""


def strings(text):
    """The string literals of a text, in order, each as it stands between its quotes."""
    return [found[1:-1] for found in re.findall(r'"(?:\\.|[^"\\\n])*"', text)]


def dashed(text):
    return [literal for literal in strings(text) if literal.startswith("-")]


def unescaped(literal):
    return literal.replace('\\"', '"')


def keys_of_the_calibration(path):
    roots = ("stitching", "hstream_ui", "game.videos", "game.stitching", "video_in.projection",
             "video_in.rotate_degrees", "pipeline.hmstitcher")
    return any(path == root or path.startswith(root + ".") for root in roots)


def main(source, framing, analytics, replay, program_launch, calibration_launch, baseline_file):
    main_window = code(open(source).read())
    arguments = body(main_window, "QStringList HStreamWindow::pipelineArguments(")
    expect(arguments, "the window's source has pipelineArguments")

    # The words: every dashed string of the function, as often as the list says.
    found = collections.Counter(dashed(arguments))
    listed = collections.Counter()
    for word in window.WORDS:
        listed[word.literal] += word.count
    for control in window.CONTROLS:
        expect(not set(control.literals) & set(listed), "a control's word is no word of the window's own function")
    for literal in sorted(set(found) | set(listed)):
        expect(found[literal] == listed[literal],
               "the word %r stands %d times in pipelineArguments and %d times in the list"
               % (literal, found[literal], listed[literal]))
    order = [word.literal for word in window.WORDS]
    first_seen = sorted(set(order), key=lambda literal: arguments.find('"' + literal + '"'))
    expect(first_seen == [literal for index, literal in enumerate(order) if literal not in order[:index]],
           "the list has the words in the function's order")
    for word in window.WORDS:
        expect(word.plays in (window.PLAYED, window.OPEN, window.REFUSED, window.NEVER) and word.by and word.when,
               "the word %r has its class, its unit and when it is sent" % word.literal)
        named = re.fullmatch(r"--options=([A-Za-z0-9_.\-]+)=(?:%1|1)?", word.literal)
        expect((named.group(1) if named else None) == word.key
               or (word.key is None and (not named or "%" in named.group(1))),
               "the word %r names the key the list gives it: %r" % (word.literal, word.key))
    for statement, count in window.GUARDS:
        expect(arguments.count(statement) == count,
               "the statement stands %d times in pipelineArguments: %s" % (count, statement))

    # The controls that add words of their own.
    sources = {"RinkFramingControls.cpp": code(open(framing).read()),
               "PlayerAnalyticsControls.cpp": code(open(analytics).read()),
               "TelemetryReplayControls.cpp": code(open(replay).read())}
    for control in window.CONTROLS:
        expect(arguments.count(control.call) == 1, "pipelineArguments calls %s once" % control.call)
        function = body(sources[control.source], "QStringList " + control.function + "(")
        expect(function, "%s has %s" % (control.source, control.function))
        expect(dashed(function) == control.literals,
               "the words of %s are the list's: %s" % (control.function, dashed(function)))
    switches = re.search(r"constexpr const char\* keys\[\]\{(.*?)\};", sources["RinkFramingControls.cpp"], re.S)
    expect(switches and strings(switches.group(1)) == window.RINK_FRAMING_KEYS,
           "the rink framing's four switches are the control's own")
    flags = []
    named = r'(?:kAnalytics \+ )?"[^"]+"'
    for first, second in re.findall(r"addFlag\(\s*(%s),\s*(\{\}|%s)" % (named, named),
                                    sources["PlayerAnalyticsControls.cpp"]):
        name = lambda spelled: None if spelled == "{}" else (
            (window.ANALYTICS if spelled.startswith("kAnalytics") else "") + strings(spelled)[0])
        flags.append((name(first), name(second)))
    expect(flags == window.ANALYTICS_SWITCHES, "the player analytics' switches are the control's own: %s" % flags)
    expect('const QString kAnalytics = "%s";' % window.ANALYTICS in sources["PlayerAnalyticsControls.cpp"],
           "the player analytics' prefix is the control's own")
    expect(sources["PlayerAnalyticsControls.cpp"].count(
        'if (field.key == "%s" && !changed(field))' % window.ANALYTICS_UNTOUCHED) >= 1,
        "the one switch that is left out while it is untouched")

    # The sinks' names.
    sink_names = body(main_window, "QStringList HStreamWindow::enabledSinkNames(")
    pushed = set(re.findall(r'push_(?:back|front)\("([A-Z0-9_]+)"\)', sink_names))
    expect(pushed == set(window.SINKS), "the names a line's sinks are given are the list's: %s" % sorted(pushed))
    expect(set(window.ARCHIVES) == {name for name in window.SINKS if name.startswith("ENCODE_")},
           "the archives are the sinks that encode a file")

    # The constants, at their literal values.
    group = re.search(r"constexpr char kStitchedPreviewPipelineOptions\[\] =\s*((?:\"[^\"]*\"\s*)+);", main_window)
    expect(group and "".join(strings(group.group(1))) == window.CONSTANTS["kStitchedPreviewPipelineOptions"],
           "the stitched preview's group of options has its literal value")
    expect('constexpr char kExternalStitchedPreviewRenderScale[] = "%s";'
           % window.CONSTANTS["kExternalStitchedPreviewRenderScale"] in main_window,
           "the scale of a stitched preview of its own has its literal value")
    expect("constexpr int kDefaultStitchCalibrationFrameCount = %s;"
           % window.CONSTANTS["kDefaultStitchCalibrationFrameCount"] in main_window,
           "the default number of calibration frames has its literal value")
    expect(window.GROUPS_CALIBRATION_KEY in window.CONSTANT_GROUP.split(","),
           "the group's one setting of the calibration is an item of the group")
    expect([item for item in window.CONSTANT_GROUP.split(",") if keys_of_the_calibration(item.split("=")[0])]
           == [window.GROUPS_CALIBRATION_KEY], "and no other item of the group is one")

    # The environment of the launch.
    launch = body(main_window, "void HStreamWindow::startPipeline(")
    start = launch.find("QProcessEnvironment env = QProcessEnvironment::systemEnvironment();")
    end = launch.find("pipeline_process_->setProcessEnvironment(env);")
    expect(0 <= start < end, "startPipeline makes the launch's environment")
    made = launch[start:end]
    acts = collections.Counter(
        (act, name.strip('"'))
        for act, name in re.findall(r"\benv\.(insert|remove)\(\s*(\"[A-Z0-9_]+\"|[A-Za-z_:]+)", made))
    variables = {variable.name: variable for variable in window.VARIABLES}
    expect(len(variables) == len(window.VARIABLES), "a variable is listed once")
    for name in sorted({name for _, name in acts} | set(variables)):
        variable = variables.get(name)
        expect(variable is not None and acts[("insert", name)] == variable.inserted
               and acts[("remove", name)] == variable.removed,
               "the variable %s is set %d times and taken out %d times, and the list says %s"
               % (name, acts[("insert", name)], acts[("remove", name)],
                  (variable.inserted, variable.removed) if variable else "nothing"))
    for function, name, _, plays, by in window.OTHER_VARIABLES:
        expect(made.count(function + "(env);") == 1, "startPipeline calls %s once" % function)
        other = body(main_window, "void HStreamWindow::" + function + "(")
        expect(re.search(r'environment\.(?:insert|remove)\("%s"' % name, other) is not None,
               "%s gives or takes %s" % (function, name))
    prompt = body(main_window, "void HStreamWindow::applyScoreboardPromptEnvironment(")
    expect(re.findall(r'environment\.(?:insert|remove)\("([A-Z0-9_]+)"', prompt) == ["HM_NO_SCOREBOARD"],
           "the scoreboard's prompt gives one variable")
    preview = body(main_window, "void HStreamWindow::prepareBackendPreview(")
    native = preview[:preview.find("if (!hockeyMonProgram())")]
    expect(sorted(set(re.findall(r'environment\.remove\("([A-Z0-9_]+)"', native)))
           == ["HM_UI_INITIAL_LAUNCH", "HSTREAM_UI_BACKEND_SESSION"]
           and "if (backend_.isHockeyMon()) {" in native,
           "for the native runner the backend's preview takes two variables out and gives none")

    # The open keys are lines of the start-up's tables, and the list calls every such key of the line open.
    tables = code(open(program_launch).read()) + code(open(calibration_launch).read())
    for word in window.WORDS:
        if word.key is None:
            continue
        line = '{"%s",' % word.key in tables
        if word.plays == window.OPEN:
            expect(line, "the open key %s is a line of a table" % word.key)
        elif keys_of_the_calibration(word.key) and word.plays != window.NEVER:
            expect(not line and word.plays == window.REFUSED,
                   "the calibration's key %s is a line of no table, and the list calls it refused" % word.key)
        expect(word.plays != window.OPEN or keys_of_the_calibration(word.key),
               "only a setting of the calibration's needs a table's line: %s" % word.key)

    # The cases' lines: listed words alone, in the window's order, with nothing held back but what is named.
    import yaml
    baseline = yaml.safe_load(open(baseline_file))
    stems = [unescaped(word.literal).split("%1")[0] for word in window.WORDS]
    framing_stem = "--options=pipeline.ds-playtracker.private-properties."
    plays = {
        "the default Play": window.Play("game", "/configs/ds_hockey_app_config.yaml", telemetry_directory="/out/game"),
        "every export at normal speed": window.Play(
            "game", "/c.yaml", realtime=True, archives=list(window.ARCHIVES), telemetry_directory="/out/game"),
        "Render off under the window": window.Play("game", "/c.yaml", render=False, drivegpt=False),
        "exports without the embedding": window.Play(
            "game", "/c.yaml", embedded=False, render=False, archives=["ENCODE_FILE"], telemetry_directory="/o/g"),
        "nothing at all": window.Play("game", "/c.yaml", embedded=False, render=False, drivegpt=False),
        "Stitching Calibration mode": window.Play("game", "/c.yaml", calibration_mode=True),
    }
    expected_sinks = {
        "the default Play": "RENDER",
        "every export at normal speed": "RENDER," + ",".join(window.ARCHIVES),
        "Render off under the window": "RENDER",
        "exports without the embedding": "ENCODE_FILE",
        "nothing at all": "FAKE",
        "Stitching Calibration mode": "RENDER",
    }
    for name, play in plays.items():
        whole = window.words(play, baseline, held_back={})
        line = window.words(play, baseline)
        expect("--enable-sinks=" + expected_sinks[name] in whole, "%s: the line's sinks: %s" % (name, whole))
        position = -1
        for word in whole:
            if word == play.game or word == play.structural:
                continue
            if word.startswith(framing_stem) and not word.startswith(framing_stem + "telemetry-"):
                expect(word.split("=")[1].split(".")[-1] in window.RINK_FRAMING_KEYS, "%s: %s" % (name, word))
                continue
            known = [index for index, stem in enumerate(stems) if word.startswith(stem)
                     and (stem.endswith("=") or stem == word or not stem.startswith("--options="))]
            switch = word.startswith("--options=") and any(
                word.split("=")[1] in pair for pair in window.ANALYTICS_SWITCHES)
            replayed = any(word.startswith(literal) for literal in window.CONTROLS[2].literals)
            expect(known or switch or replayed, "%s: the word %s is a word of the list" % (name, word))
            if known and not switch and not replayed:
                best = max(known, key=lambda index: len(stems[index]))
                expect(best >= position or word == "--show", "%s: %s stands in the window's order" % (name, word))
                position = max(position, best)
        left_out = [word for word in whole if word not in line]
        changed = [word for word in line if word not in whole]
        group = "--options=" + window.CONSTANT_GROUP
        without = "--options=" + ",".join(
            item for item in window.CONSTANT_GROUP.split(",") if item != window.GROUPS_CALIBRATION_KEY)
        expect(set(left_out) <= {"--show", group} and changed == ([without] if group in whole else []),
               "%s: what is held back is what is named: %s, %s" % (name, left_out, changed))
        expect(("--show" in whole) == (play.render or play.embedded), "%s: --show with a window" % name)
        expect(not any(window.GROUPS_CALIBRATION_KEY in word for word in line),
               "%s: the group's setting of the calibration is held back" % name)
        expect(("--stitching-calibration-only" in line) == play.calibration_mode, "%s: the stage's word" % name)
        expect(("--render-realtime" in line) == (play.render and play.realtime), "%s: the pace's word" % name)
        expect(any(word.startswith("--ui-preview-windows=") for word in line) == play.embedded,
               "%s: the windows with the embedding" % name)
        environment = window.environment(play, "/games", "/configs", 7)
        expect(set(environment) <= {variable.name for variable in window.VARIABLES}
               | {name for _, name, _, _, _ in window.OTHER_VARIABLES} | set(window.INHERITED),
               "%s: the environment holds listed variables alone: %s" % (name, sorted(environment)))
        expect("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR" not in environment and environment["HM_NO_SCOREBOARD"] == "0",
               "%s: the layout's variable is held back" % name)
    default = window.words(plays["the default Play"], baseline)
    expect("--options=stitching.sync_method=%s" % baseline["stitching"]["sync_method"] in default
           and "--options=pipeline.hmstitcher.properties.high-bit-depth=auto" in default
           and "--options=telemetry.reuse.mode=off" in default
           and "--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=/out/game" in default
           and "--options=hstream_ui.job.capture_telemetry=true" in default
           and default[-1] == "--options=pipeline.hmaudio.enable=1",
           "the default Play names the baseline's method and precision, records, and ends with the sound: %s" % default)
    stitched = window.words(plays["Stitching Calibration mode"], baseline, held_back={})
    expect("--options=" + window.CONSTANT_GROUP in stitched
           and "--options=pipeline.hmstitcher.calibration-frame-count=4" in stitched
           and "--ui-preview-windows=stitched:1001,source0:1003,source1:1004" in stitched
           and "--ui-preview-active=stitched" in stitched
           and "--options=hstream_ui.job.capture_telemetry=false" in stitched
           and not any("rink.tracking" in word or "telemetry-db-dir" in word for word in stitched),
           "Stitching Calibration mode names the group, the count and the stitched window, and none of Program's: %s"
           % stitched)

    print("%d checks, %d failed" % (checked, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    if len(sys.argv) != 8:
        print("usage: WindowLineStatementsTest.py HStreamWindow.cpp RinkFramingControls.cpp "
              "PlayerAnalyticsControls.cpp TelemetryReplayControls.cpp amd_sides/ProgramLaunch.h "
              "amd_sides/CalibrationLaunch.h baseline.yaml")
        sys.exit(2)
    sys.exit(main(*sys.argv[1:]))
