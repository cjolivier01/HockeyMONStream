#!/usr/bin/env python3
"""The list of the main window's line (WindowLine.py), held to the window's own source.

The one application's start-up for AMD opens the desktop's main window's line that plays (unit 30h), and what
it was shown to read is a list: every word, every key of `--options` and every variable of the launch's
environment, each with what the application does with it on a line that plays. The window's source cannot be
changed for that and is not included from it: this test reads it as text, and fails where the list and the
source part.
  - Every string of HStreamWindow::pipelineArguments that begins with a dash is a word of the list, as often
    as the list says, and every word of the list stands there. So does each statement the cases' lines follow.
  - Every statement a word of that function stands under (each `if`, `else` and `for` around a statement that
    begins with `args`, and around a `continue` or a `return` that leaves a word out) is a statement of the
    list, and so is every declaration of the function those statements read, to the last one: when a word is
    sent is the window's text.
  - Between the arguments HStreamWindow::startPipeline is returned and the process it gives them to, the one
    statement that writes a word is the list's, with the statement it stands under; every other statement
    there that names the arguments is one the list has as reading them; and the arguments are given to the
    process once.
  - The three controls whose own functions add words are called once each, and the strings of their functions
    are the list's; the rink framing's four switches, the player analytics' switches and its other fields, in
    its constructor's order, are the sources', with the statements of its function that leave a field out or
    write a side's two words.
  - The names HStreamWindow::enabledSinkNames gives a line's sinks are the list's.
  - The window's constants have their literal values: the group of options of a stitched preview, the scale of
    a stitched preview of its own, the default number of calibration frames.
  - Every variable HStreamWindow::startPipeline puts into the launch's environment or takes out of it is a
    variable of the list, as often as the list says, with what three more functions do for the native runner
    (the scoreboard's prompt, the backend's preview and, for a ROCm build, the runtime's helper); every
    statement that hands the environment to a function is one the list has; and the three statements of the
    function that no case follows stand there once: the working directory and the guard the process is
    started under.
  - A key the list calls open stands as a line of one of the start-up's two tables, and no other key of the
    calibration's settings does.
  - The lines the cases build hold listed words alone, in the window's order, with the words the window
    writes in a line's state: Keep timeline's on a Play without an archive, a side's where the settings name
    one, the database's directory a second time behind a managed run that records.
  - Every typed word the list calls played or open is a word of the start-up's own lists of a line's words
    (Startup.cpp, RecordingLaunch.h), as a value or as a flag, one it calls refused is a word of none, and the
    two letters are the start-up's; the one
    typed word both parsers turn into a setting, the label's, is turned so by a statement that stands once in
    each parser (AmdPipelineOptions.cpp, PipelineApp.cpp); and every setting a built line names, by an option
    or by that word, is a line of one of the two tables wherever it is a setting of the calibration's.

What it does not see is what is made anywhere else, and what a statement is filled with: the value a word or
a variable is given, the condition a variable of the environment is set under, a statement of a control's
function beyond the ones named, the functions those functions call, and SupervisedProcess.cpp, which changes
the process the window starts. A statement is held as text, by its line: one that a formatter wraps another
way fails with no word changed.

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


def indent(line):
    return len(line) - len(line.lstrip(" "))


def statement_at(lines, index, until):
    """The statement that begins on a line of clang-formatted source, the lines it runs over joined by one
    blank: to the parenthesis that closes its first one (`until` is ")"), or to its semicolon (";")."""
    text = lines[index].strip()

    def closed(text):
        outside = re.sub(r'"(?:\\.|[^"\\])*"', '""', text)
        if until == ")":
            return outside.count("(") <= outside.count(")")
        return outside.rstrip().endswith(";") and outside.count("(") == outside.count(")")
    while not closed(text) and index + 1 < len(lines):
        index += 1
        text += " " + lines[index].strip()
    return text


WRITES = r"\s*args(?:\s*<<|\s*$)"
LEAVES = r"\s*(?:continue|return)\b"


def governing(function, begins, floor=2):
    """For every statement of `function` whose first line matches `begins` (WRITES: a statement that writes
    the arguments, `args <<` on one line or over two; LEAVES: a `continue` or a `return`), that statement and
    the statements it stands under, outermost first, each with the line it begins on: every `if`, `else` and
    `for` whose body holds it. An `else` is given with the condition it is the other side of. `floor` is the
    indentation of the function's own statements."""
    lines = function.split("\n")
    found = []
    for at, line in enumerate(lines):
        if not re.match(begins, line):
            continue
        chain, level, index = [], indent(line), at
        while level > floor:
            index -= 1
            if not lines[index].strip() or indent(lines[index]) >= level:
                continue
            level = indent(lines[index])
            statement = statement_at(lines, index, ")")
            if statement.startswith("} else"):
                back = index
                while True:
                    back -= 1
                    if lines[back].strip() and indent(lines[back]) == level \
                            and not lines[back].strip().startswith("}"):
                        statement = statement_at(lines, back, ")") + " ... " + statement
                        break
            chain.insert(0, (index, statement))
        found.append((statement_at(lines, at, ";"), chain))
    return found


def decided_by(function, statements):
    """The declarations of `function` that `statements` read, and the ones those read in turn: each a name
    the function gives a value where it declares it, with its whole statement. A lambda is none."""
    lines = function.split("\n")
    declared = {}
    for at, line in enumerate(lines):
        named = re.match(r"\s*(?:const\s+)?(?:bool|auto|QString|QStringList)\s+([a-z_]+)\s*=", line)
        if named:
            statement = statement_at(lines, at, ";")
            if not statement.split("=", 1)[1].lstrip().startswith("["):
                declared.setdefault(named.group(1), []).append(statement)
    wanted, seen, queue = [], set(), list(statements)
    while queue:
        read = re.sub(r'"(?:\\.|[^"\\])*"', '""', queue.pop(0))
        for name in re.findall(r"\b[a-z_]+\b", read):
            if name in declared and name not in seen:
                seen.add(name)
                for statement in declared[name]:
                    wanted.append(statement)
                    queue.append(statement.split("=", 1)[1])
    return wanted


def under(function):
    """The statements the words of `function` stand under, each once and in the function's order: around a
    statement that begins with `args`, and around a `continue` or a `return` inside a block."""
    found = {}
    for begins in (WRITES, LEAVES):
        for _, chain in governing(function, begins):
            for index, statement in chain:
                found.setdefault(index, statement)
    return [found[index] for index in sorted(found)]


def for_amd(text):
    """Source as a ROCm build compiles it: without what stands between `#ifndef HSTREAM_USE_HIP` and its
    `#endif`."""
    return re.sub(r"#ifndef HSTREAM_USE_HIP\n.*?#endif\n", "", text, flags=re.S)


def keys_of_the_calibration(path):
    roots = ("stitching", "hstream_ui", "game.videos", "game.stitching", "video_in.projection",
             "video_in.rotate_degrees", "pipeline.hmstitcher")
    return any(path == root or path.startswith(root + ".") for root in roots)


def main(source, framing, analytics, replay, program_launch, calibration_launch, baseline_file, startup,
         recording_launch, launcher_options, application):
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
    # The keys a pattern's word can name: the flips' full names stand in the window's source, once each.
    for name in window.FLIP_NAMES:
        expect(main_window.count(name) == 1, "the window's source names the flip once: %s" % name)
    expect(sorted(key for key in window.PATTERN_KEYS["--options=rink.scoreboard.%1=%2"])
           == sorted(name.strip('",') for name in window.FLIP_NAMES),
           "a flip's word names the two flips the source names")

    # When a word is sent: every statement a word stands under, and every declaration those read.
    stood_under = under(arguments)
    for statement in sorted(set(stood_under) | set(window.GOVERNING)):
        expect(statement in stood_under and statement in window.GOVERNING,
               "a word of pipelineArguments stands under it %s, and the list has it %s: %s"
               % ("in the source" if statement in stood_under else "NOWHERE in the source",
                  "too" if statement in window.GOVERNING else "NOT", statement))
    expect(stood_under == window.GOVERNING, "the list has those statements in the function's order")
    read = decided_by(arguments, stood_under)
    for statement in sorted(set(read) | set(window.DECIDED_BY)):
        expect(statement in read and statement in window.DECIDED_BY,
               "a statement over a word reads this declaration %s, and the list has it %s: %s"
               % ("in the source" if statement in read else "NOWHERE in the source",
                  "too" if statement in window.DECIDED_BY else "NOT", statement))
    expect(len(governing(arguments, WRITES)) == window.STATEMENTS_OF_ARGS,
           "pipelineArguments has %d statements that write its arguments: %d"
           % (window.STATEMENTS_OF_ARGS, len(governing(arguments, WRITES))))
    others = [line.strip() for line in arguments.split("\n")
              if re.search(r"\bargs\b", line) and not re.match(WRITES, line)]
    expect(others == ["QStringList args;", "return args;"],
           "every other line of pipelineArguments that names its arguments declares or returns them: %s" % others)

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
    # The control's fields that are no switch, and the statements of its function that decide a field's words.
    control = sources["PlayerAnalyticsControls.cpp"]
    built = control[:control.find("\nvoid PlayerAnalyticsControls::addFlag(")]
    kinds = {"addModel": "model", "addPath": "path"}
    fields = []
    for call, first, second, kind in re.findall(
            r'\b(addModel|addPath|fields_\.push_back)\(\{?\s*(%s),\s*(?:(\{\}|%s),\s*Kind::k([A-Za-z]+))?'
            % (named, named),
            built):
        name = lambda spelled: None if spelled in ("{}", "") else (
            (window.ANALYTICS if spelled.startswith("kAnalytics") else "") + strings(spelled)[0])
        fields.append((name(first), name(second), kinds.get(call) or kind.lower()))
    expect(fields == window.ANALYTICS_FIELDS, "the player analytics' other fields are the control's own: %s" % fields)
    expect(window.ANALYTICS_SIDE == next(
        (key, second) for key, second, kind in window.ANALYTICS_FIELDS if kind == "side")
           and [kind for _, _, kind in window.ANALYTICS_FIELDS].count("side") == 1,
           "one field of the control is a side, and its two keys are the list's")
    switches_and_side = [key for key, _ in window.ANALYTICS_SWITCHES]
    expect(built.find('"game.home_is_dark"') > built.find('addFlag("%s"' % window.ANALYTICS_SIDE_BEHIND) > 0
           and all(built.find('"game.home_is_dark"') < built.find('addFlag("%s"' % later) for later in
                   switches_and_side[switches_and_side.index(window.ANALYTICS_SIDE_BEHIND) + 1:]
                   if built.find('addFlag("%s"' % later) > 0),
           "the side's field stands behind the team's switch and before the switches after it")
    function = body(control, "QStringList PlayerAnalyticsControls::arguments(")
    for statement in window.ANALYTICS_GUARDS:
        expect(function.count(statement) == 1, "the control's function has the statement once: %s" % statement)
    expect(function.count("append(") == 5 and function.count("continue;") == 6,
           "the control's function writes at five places and goes on to the next field at six: %d, %d"
           % (function.count("append("), function.count("continue;")))
    for key in window.ANALYTICS_SIDE:
        expect(not keys_of_the_calibration(key), "the side's key %s is no setting of the calibration's" % key)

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

    # What startPipeline does to the arguments before the process has them.
    launch = body(main_window, "void HStreamWindow::startPipeline(")
    expect(launch.count(window.START_FROM) == 1 and launch.count(window.START_TO) == 1
           and launch.count("pipeline_process_->setArguments(") == 1 and launch.count("pipelineArguments(") == 1,
           "startPipeline is returned its arguments once and gives them to the process once")
    stretch = launch[launch.find(window.START_FROM) + len(window.START_FROM):launch.find(window.START_TO)]
    writes = governing(stretch, WRITES)
    expect([[statement for _, statement in chain] for _, chain in writes] == [window.START_UNDER],
           "one statement of startPipeline writes a word behind its arguments, under the list's statement: %s"
           % writes)
    written = collections.Counter(literal for statement, _ in writes for literal in dashed(statement))
    listed = collections.Counter()
    for word in window.START_WORDS:
        listed[word.literal] += word.count
        expect(word.plays in (window.PLAYED, window.OPEN, window.REFUSED, window.NEVER) and word.by and word.when
               and re.fullmatch(r"--options=([A-Za-z0-9_.\-]+)=%1", word.literal).group(1) == word.key,
               "startPipeline's word %r has its class, its unit, when it is sent and its key" % word.literal)
        expect(any(word.literal == other.literal for other in window.WORDS),
               "startPipeline's word %r is a word pipelineArguments writes too: the same key a second time"
               % word.literal)
    expect(written == listed, "the words startPipeline writes are the list's: %s" % dict(written))
    named = [line.strip() for line in stretch.split("\n") if re.search(r"\bargs\b", line)]
    expect(len(writes) == 1 and named[:1] and writes[0][0].startswith(named[0]) and named[1:] == window.START_READS,
           "every other line of that stretch that names the arguments is one the list has as reading them: %s"
           % named)
    expect(main_window.count(window.PRETRAINED_ASSETS) == 1,
           "the function of the pretrained assets takes the arguments as they are")

    # The environment of the launch.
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
    # Every statement that hands the environment to a function, and what the runtime's function gives a
    # launch of a ROCm build of the desktop.
    handed = [statement_at(made.split("\n"), index, ";") for index, line in enumerate(made.split("\n"))
              if re.search(r"\(env[,)]", line)]
    after = launch[end:launch.find("\n", end)].strip()
    expect(handed + [after] == window.ENVIRONMENT_HANDED,
           "the statements of startPipeline that hand the environment to a function are the list's: %s"
           % (handed + [after]))
    runtime = for_amd(body(main_window, window.RUNTIME_FUNCTION))
    expect(runtime and "QProcessEnvironment& env," in runtime, "the runtime's function takes the launch's environment")
    expect(re.findall(r"env\.(?:insert|remove)\([^;]*;", runtime) == window.RUNTIME_SETS,
           "what the runtime's function sets for a ROCm build is the list's: %s"
           % re.findall(r"env\.(?:insert|remove)\([^;]*;", runtime))
    expect(re.findall(r'prepend_env_path\(env, "([A-Z_]+)"', runtime) == window.RUNTIME_PREPENDS,
           "the search paths the runtime's function leads for a ROCm build are the list's")
    expect(window.RUNTIME_CACHE in {variable.name for variable in window.VARIABLES},
           "the runtime cache is a variable of the list")
    preview = body(main_window, "void HStreamWindow::prepareBackendPreview(")
    native = preview[:preview.find("if (!hockeyMonProgram())")]
    expect(sorted(set(re.findall(r'environment\.remove\("([A-Z0-9_]+)"', native)))
           == ["HM_UI_INITIAL_LAUNCH", "HSTREAM_UI_BACKEND_SESSION"]
           and all(chain and chain[0][1] == "if (backend_.isHockeyMon()) {"
                   for _, chain in governing(native, r"\s*environment\.insert\("))
           and re.search(r"if \(!hockeyMonProgram\(\)\)\s*return;", preview) is not None,
           "for the native runner the backend's preview takes two variables out and gives none: what it gives "
           "stands under the other backend's condition, and the rest of the function behind the other program's")
    expect(launch.count("setProcessEnvironment(") == 1 and launch.count("processEnvironment()") == 0,
           "startPipeline gives the process its environment once and takes it back nowhere")
    # What stands between the window and its runner beside the words and the environment, which no case
    # follows: the working directory, and the guard the process is started under.
    for statement in window.NOT_FOLLOWED:
        expect(launch.count(statement) == 1, "startPipeline has the statement once: %s" % statement)
    expect(launch.count("setWorkingDirectory(") == 1 and launch.count("PrepareSupervisedProcess(") == 1
           and launch.find(window.START_TO) < launch.find("PrepareSupervisedProcess(")
           < launch.find("pipeline_process_->start();") and launch.count("pipeline_process_->start(") == 1,
           "the process is given its working directory once and is prepared for its guard once, behind its "
           "arguments and before it starts")

    # THE LINE THE WINDOW EXPORTS AS A JOB, and the recipe it saves of it (unit 30n): the statements by which
    # a line that stands alone has no window, no pace, no owner, no rotation's word and no switch of the job's
    # recording stand in pipelineArguments, and the four the recipe leaves out stand once each in the window's
    # source, in the function that saves the preset.
    for statement in window.JOB_STATEMENTS:
        expect(arguments.count(statement) >= 1, "pipelineArguments has the job's statement: %s" % statement)
    saves = body(main_window, "bool HStreamWindow::applySavedControlConfig(")
    for statement in window.RECIPE_STATEMENTS:
        expect(main_window.count(statement) == 1 and saves.count(statement) == 1,
               "the function that saves a preset has the recipe's statement, once in the source: %s" % statement)
    # The rotation's word is a whole number of degrees: the function its value comes from answers an integer,
    # and the statement that writes a moved control into a game writes the same number.
    turn = body(main_window, window.ROTATION_FUNCTION)
    for statement in window.ROTATION_STATEMENTS:
        expect(turn.count(statement) == 1, "the function of the rotation's word has the statement once: %s" % statement)
    expect(main_window.count(window.ROTATION_SAVED) == 1,
           "a moved Rotation control is saved as ninety less the control's whole number, once in the source")

    # Restart Stage forces a calibration for a run in Stitching Calibration mode alone (unit 30i): the member
    # pipelineArguments writes its word under is given that one value and `false`, and the request it is made
    # of comes from the button's function, for that mode.
    restart = body(main_window, window.RESTART_FUNCTION)
    for statement in window.RESTART_ASKS:
        expect(restart.count(statement) == 1, "Restart Stage's function has the statement once: %s" % statement)
    for statement in window.RESTART_TAKEN:
        expect(launch.count(statement) == 1 and main_window.count(statement) == 1,
               "startPipeline has the statement once, and nothing else has it: %s" % statement)
    expect(body(main_window, window.RESTART_MODE_FUNCTION).count(window.RESTART_MODE) == 1,
           "a run of Stitching Calibration mode is one whose mode's control says so")
    for member, values in window.RESTART_VALUES.items():
        given = set(re.findall(r"\b%s = ([^;]*);" % member, main_window))
        expect(given == values, "%s is given the list's values and no other: %s" % (member, sorted(given ^ values)))
    expect(arguments.count("active_force_reconfigure_") == 1,
           "pipelineArguments reads the member once, for the word")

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

    # The typed words. The start-up's own lists hold every one the list calls played or open, as a value or
    # as a flag; the two letters are the start-up's; and the label's word is a setting by a statement of each
    # parser, which stands there once.
    lists = code(open(startup).read()) + code(open(recording_launch).read())

    def strings_of(name):
        many = re.search(r"constexpr const char\* %s\[\] = \{(.*?)\};" % name, lists, re.S)
        one = re.search(r'constexpr char %s\[\] = "([^"]+)";' % name, lists)
        return re.findall(r'"([^"]+)"', many.group(1)) if many else [one.group(1)] if one else []

    values = {name: strings_of(name) for name in window.STARTUP_VALUES}
    flags = {name: strings_of(name) for name in window.STARTUP_FLAGS}
    expect(all(values.values()) and all(flags.values()),
           "each of the start-up's lists is read: %s" % sorted(
               name for name, found in {**values, **flags}.items() if not found))
    takes_a_value = {word for found in values.values() for word in found}
    stands_bare = {word for found in flags.values() for word in found}
    typed = [(word.literal, word.plays) for word in window.WORDS + window.START_WORDS
             if not word.literal.startswith("--options=")]
    typed += [(literal, window.CONTROLS[2].plays) for literal in window.CONTROLS[2].literals
              if not literal.startswith("--options=")]
    expect(len(typed) >= 14, "the list's typed words are read: %s" % [literal for literal, _ in typed])
    for literal, plays in typed:
        if literal in window.STARTUP_LETTERS:
            # The letter's branch with the option's name as the statement behind it: one pattern over both.
            expect(re.search(r'\} else if \(word == "%s"\) \{\s*name = "%s";' % (
                       re.escape(literal), re.escape(window.STARTUP_LETTERS[literal])), lists),
                   "the letter %s is the start-up's, for %s" % (literal, window.STARTUP_LETTERS[literal]))
            continue
        name = literal[2:].split("=", 1)[0]
        # A word the list calls never sent on a line that plays is a calibrating line's, and may be either.
        listed_so = name in (takes_a_value if "=" in literal else stands_bare)
        if plays != window.NEVER:
            expect(listed_so == (plays in (window.PLAYED, window.OPEN)),
                   "the typed word %s is a word of the start-up's lists where the list calls it played or open, "
                   "and none where it calls it refused (%s)" % (literal, plays))
    for file, text in (("AmdPipelineOptions.cpp", open(launcher_options).read()),
                       ("PipelineApp.cpp", open(application).read())):
        expect(code(text).count(window.TYPED_STATEMENTS[file]) == 1,
               "%s turns the label's word into its setting by one statement" % file)
    expect(all(any(word.literal == literal for word in window.WORDS) and not keys_of_the_calibration(key)
               for literal, key in window.TYPED_KEYS.items()),
           "a typed word that is a setting is a word of the list, and no setting of the calibration's")

    # The lines the list's builder makes: listed words alone, each in the window's order.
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
        "the job of the 4K copy": window.Play(
            "game", "/c.yaml", job=True, embedded=False, render=False, archives=["ENCODE_PROGRAM_4K_FILE"],
            telemetry_directory="/out/game"),
        "the job of the stitched archive alone": window.Play(
            "game", "/c.yaml", job=True, embedded=False, render=False, archives=["ENCODE_STITCHED_FILE"],
            calibration_mode=True),
    }
    expected_sinks = {
        "the default Play": "RENDER",
        "every export at normal speed": "RENDER," + ",".join(window.ARCHIVES),
        "Render off under the window": "RENDER",
        "exports without the embedding": "ENCODE_FILE",
        "nothing at all": "FAKE",
        "Stitching Calibration mode": "RENDER",
        "the job of the 4K copy": "ENCODE_PROGRAM_4K_FILE",
        "the job of the stitched archive alone": "ENCODE_STITCHED_FILE",
    }
    for name, play in plays.items():
        whole = line = window.words(play, baseline)
        expect("--enable-sinks=" + expected_sinks[name] in whole, "%s: the line's sinks: %s" % (name, whole))
        if play.job:
            # A job's line has no word of a window, a pace, an owner, a rotation or the job's own recording,
            # and its recipe is the line less the game, the structural file and the sources' word.
            absent = ("--show", "--ui-preview-", "--render-realtime", "--clean-expected-invalidation-id=",
                      "--force-reconfigure", "--options=stitching.post_stitch_rotate_degrees=",
                      "--options=hstream_ui.job.capture_telemetry=")
            expect(not any(word.startswith(absent) for word in whole), "%s: a job's line: %s" % (name, whole))
            expect(("--stitching-calibration-only" in whole) == (expected_sinks[name] == "ENCODE_STITCHED_FILE"),
                   "%s: a job into the stitched archive alone is the panorama's line" % name)
            saved = window.recipe(play, baseline)
            left_out = ["-g", play.game, "--enable-sources=URI-MULTIPLE", "-c", play.structural]
            expect(saved == [word for word in whole if word not in left_out] and len(saved) == len(whole) - 5,
                   "%s: the recipe is the job's line less the game, the structural file and the sources' word: %s"
                   % (name, saved))
        position = -1
        for word in whole:
            if word == play.game or word == play.structural:
                continue
            if word.startswith(framing_stem) and not word.startswith(framing_stem + "telemetry-"):
                expect(word.split("=")[1].split(".")[-1] in window.RINK_FRAMING_KEYS, "%s: %s" % (name, word))
                continue
            known = [index for index, stem in enumerate(stems) if word.startswith(stem)
                     and (stem.endswith("=") or stem == word or not stem.startswith("--options="))]
            # A word that names its key by a pattern (a flip's, a side's) is the pattern's word.
            known += [index for index, listed_word in enumerate(window.WORDS)
                      if word[len("--options="):].split("=", 1)[0] in window.PATTERN_KEYS.get(listed_word.literal, ())]
            switch = word.startswith("--options=") and any(
                word.split("=")[1] in pair for pair in window.ANALYTICS_SWITCHES + [window.ANALYTICS_SIDE])
            replayed = any(word.startswith(literal) for literal in window.CONTROLS[2].literals)
            expect(known or switch or replayed, "%s: the word %s is a word of the list" % (name, word))
            if known and not switch and not replayed:
                best = max(known, key=lambda index: len(stems[index]))
                expect(best >= position, "%s: %s stands in the window's order" % (name, word))
                position = max(position, best)
        # Every setting the line names, by an option or by the typed word both parsers make one of: where it
        # is a setting of the calibration's it is a line of a table, at whatever value; any other is asked
        # nothing on a line that plays.
        named = [item.split("=", 1)[0] for word in line if word.startswith("--options=")
                 for item in word[len("--options="):].split(",")]
        named += [key for literal, key in window.TYPED_KEYS.items() if any(word.startswith(literal) for word in line)]
        expect("output.label" in named and len(named) > 10, "%s: the line's settings are read: %s" % (name, named))
        closed = sorted(key for key in set(named) if keys_of_the_calibration(key) and '{"%s",' % key not in tables)
        expect(not closed, "%s: every setting of the calibration's the line names is a line of a table: %s"
               % (name, closed))
        group = "--options=" + window.CONSTANT_GROUP
        expect(("--show" in whole) == (play.render or play.embedded), "%s: --show with a window" % name)
        expect((group in line) == play.calibration_mode,
               "%s: the constant group, whole, on the stitched line and on no other" % name)
        expect(("--stitching-calibration-only" in line) == play.calibration_mode, "%s: the stage's word" % name)
        expect(("--render-realtime" in line) == (play.render and play.realtime), "%s: the pace's word" % name)
        expect(any(word.startswith("--ui-preview-windows=") for word in line) == play.embedded,
               "%s: the windows with the embedding" % name)
        # Keep timeline's word, where the window writes it: a Play of Program without an archive of a game
        # that keeps a timeline is told to keep none; no other line of an untouched box has the word.
        kept = [word for word in line if word.startswith("--options=rink.scoreboard.readings.record=")]
        archive = any(sink.startswith("ENCODE_") for sink in window.sinks(play))
        expect(baseline["rink"]["scoreboard"]["readings"]["record"] is True,
               "the baseline keeps a timeline, which the rows below stand on")
        told = [] if play.calibration_mode or archive else ["--options=rink.scoreboard.readings.record=false"]
        expect(kept == told,
               "%s: Keep timeline's word on a Play of Program without an archive, and on no other: %s" % (name, kept))
        # startPipeline's word: the database's directory a second time, for a managed run that records.
        behind = window.started_words(play, "/out/game/runs/R")
        expect(behind == (["--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=/out/game/runs/R"]
                          if play.capture_telemetry() else []),
               "%s: the run's own directory behind the line, where a managed run records: %s" % (name, behind))
        expect(not behind or sum(word.startswith(behind[0].rsplit("=", 1)[0] + "=") for word in line + behind) == 2,
               "%s: the database's directory stands twice on that line, the run's own last" % name)
        environment = window.environment(play, "/games", "/configs", 7, runtime_cache="/cache",
                                         layout_frames="/frames")
        expect((environment.get(window.RUNTIME_CACHE) == "/cache") == (not play.managed()),
               "%s: a runtime cache of the launch's own where the launch is no managed run" % name)
        expect(set(environment) <= {variable.name for variable in window.VARIABLES}
               | {name for _, name, _, _, _ in window.OTHER_VARIABLES} | set(window.INHERITED),
               "%s: the environment holds listed variables alone: %s" % (name, sorted(environment)))
        expect(environment["HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR"] == "/frames"
               and window.LAYOUT_FRAMES == "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR"
               and window.LAYOUT_FRAMES not in window.environment(play, "/games", "/configs", 7)
               and environment["HM_NO_SCOREBOARD"] == "0",
               "%s: the layout's variable at the directory its caller names, and the selector switched on" % name)
    off = dict(baseline, rink=dict(baseline["rink"], scoreboard=dict(
        baseline["rink"]["scoreboard"], readings=dict(baseline["rink"]["scoreboard"]["readings"], record=False))))
    record = lambda document, **switched: [
        word.split("=")[-1] for word in window.words(window.Play("game", "/c.yaml", **switched), document)
        if word.startswith("--options=rink.scoreboard.readings.record=")]
    expect(record(off) == [] and record(off, archives=["ENCODE_FILE"]) == [],
           "a game that keeps no timeline: an untouched box writes no word, with an archive or without")
    expect(record(off, keep_timeline=True) == []
           and record(off, keep_timeline=True, archives=["ENCODE_FILE"]) == ["true"],
           "the box switched on keeps a timeline only with an archive on the line")
    expect(record(baseline, keep_timeline=False, archives=["ENCODE_FILE"]) == ["false"]
           and record(baseline, keep_timeline=False) == ["false"],
           "the box switched off of a game that keeps one writes the word on every line of Program")
    # The side's two words, behind the team's switch, on a line of a game that names which sweater is Home's.
    sided = lambda value, key="game": window.words(window.Play("game", "/c.yaml", drivegpt=False), dict(
        baseline, **({"game": dict(baseline.get("game") or {}, home_is_dark=value)} if key == "game" else {
            "pipeline": dict(baseline["pipeline"], **{"player-analytics": dict(
                baseline["pipeline"].get("player-analytics") or {}, **{"home-is-dark": value})})})))
    pair = lambda value: ["--options=game.home_is_dark=" + value,
                          "--options=pipeline.player-analytics.home-is-dark=" + value]
    for value, written in ((True, "true"), (False, "false"), (1, "true"), ("0", "false")):
        line = sided(value)
        at = line.index("--options=pipeline.player-analytics.team.enable=false")
        expect(line[at + 1:at + 3] == pair(written), "a game whose settings name Home's sweater %r: %s" % (value, line))
    expect(sided(True, key="native")[sided(True, key="native").index(pair("true")[0]):][:2] == pair("true"),
           "the second key names the side where the first does not")
    expect(not any("home" in word for word in window.words(plays["the default Play"], baseline))
           and not any("home" in word for word in window.words(
               window.Play("game", "/c.yaml", calibration_mode=True), dict(baseline, game=dict(home_is_dark=True)))),
           "no side's word where the settings name none, and none in Stitching Calibration mode")
    default = window.words(plays["the default Play"], baseline)
    expect("--options=stitching.sync_method=%s" % baseline["stitching"]["sync_method"] in default
           and "--options=pipeline.hmstitcher.properties.high-bit-depth=auto" in default
           and "--options=telemetry.reuse.mode=off" in default
           and "--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=/out/game" in default
           and "--options=hstream_ui.job.capture_telemetry=true" in default
           and default[-1] == "--options=pipeline.hmaudio.enable=1",
           "the default Play names the baseline's method and precision, records, and ends with the sound: %s" % default)
    stitched = window.words(plays["Stitching Calibration mode"], baseline)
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
    if len(sys.argv) != 12:
        print("usage: WindowLineStatementsTest.py HStreamWindow.cpp RinkFramingControls.cpp "
              "PlayerAnalyticsControls.cpp TelemetryReplayControls.cpp amd_sides/ProgramLaunch.h "
              "amd_sides/CalibrationLaunch.h baseline.yaml amd_sides/Startup.cpp amd_sides/RecordingLaunch.h "
              "AmdPipelineOptions.cpp PipelineApp.cpp")
        sys.exit(2)
    sys.exit(main(*sys.argv[1:]))
