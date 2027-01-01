#!/usr/bin/env python3
"""The list of the main window's line, on a line the start-up sees calibrate, against the start-up's tables.

    WindowCalibrationListTest.py amd_sides/WindowCalibration.h amd_sides/CalibrationLaunch.h baseline.yaml \
        AmdPipelineOptions.cpp

amd_sides/WindowLine.py lists every word, key and variable the main window writes, and its second column says
what the one application for AMD does with each on a line the start-up sees calibrate (unit 30i). A setting
such a line may name stands in one of two tables of the start-up: the closed table of a launch that
calibrates (CalibrationLaunch.h, kOpenCalibrationSettings) and the window's table of such a line
(WindowCalibration.h, kWindowCalibrationSettings). This test reads the two tables as text and holds the
column to them, both ways:

  - every word, control's key and variable of the list has its place in the column;
  - a key the column calls open by a table is a line of that table, and of no other;
  - a key the column calls refused, or never sent, is a line of neither;
  - every line of the window's table is a key the list has: the table opens nothing the window does not write;
  - a line of the window's table is of both of the window's lines exactly where the list's builder writes its
    key on the panorama's line (Stitching Calibration mode), and of Program's line alone otherwise;
  - the lines the builder makes for a calibration the window has still to make hold the calibration's words
    and variables, in the window's order, and name no key the column calls refused;
  - every key such a line names by its own words is a line of a table on that line, the scoreboard's among
    them (Keep timeline's word, which a Play without an archive of a game that keeps a timeline has on every
    line, and the keys of the board's controls where one was moved: unit 30n's lines of the window's table):
    the keys of its options, and the keys the parser makes of its typed words (the window's `--output-label=`
    is the key `output.label`). Those typed words are the list's PARSERS_KEYS, held here to the statements of
    the parser the start-up reads a line with: a word the parser turns into an option, which the list has
    not, fails this test. The window's own typed word, as the list's TYPED_KEYS writes it with its key, is
    one of them.

The list is held to the window's source by amd_window_line_statements_test; this test reads no source of the
desktop. It runs nothing.
docs/gpu-backend-one-application-plan.md, unit 30i.
"""

import re
import sys

import WindowLine as window
import WindowTables as tables
from WindowTables import code, table, windows_lines

checked = 0
failures = []


def expect(condition, what):
    global checked
    checked += 1
    if not condition:
        failures.append(what)
        print("FAILED: " + what)


# The statements of the parser the start-up reads a line with (AmdPipelineOptions.cpp) that add an option of the
# parser's own making, without their white space: the line's own groups as they stand, the label's key from the
# label's word, and the rotation's two keys from the rotation's word.
PARSERS_OPTIONS = [
    "result.options.emplace_back(*option);",
    'result.options.emplace_back("output.label="+hm::output_label::Normalize(raw.output_label));',
    'result.options.emplace_back("stitching.post_stitch_rotate_degrees="+text+'
    '",pipeline.hmstitcher.post-stitch-rotate-degrees="+text);',
]
# The parser's option table's lines for the words that fill those two values, without their white space up to
# the value's name.
PARSERS_WORDS = {
    "--output-label": '{"output-label",0,0,G_OPTION_ARG_STRING,&raw.output_label,',
    "--label": '{"label",0,0,G_OPTION_ARG_STRING,&raw.output_label,',
    "--stitch-rotate-degrees": '{"stitch-rotate-degrees",0,0,G_OPTION_ARG_STRING,&raw.rotation,',
}


def the_parsers_typed_words(source):
    """The list's typed words against the parser's statements: every statement that adds an option of the
    parser's own is one of the three the list knows, the words that fill their values are the list's, and each
    key those statements write is a key the list gives its word."""
    text = re.sub(r"\s+", "", code(open(source).read()))
    added = re.findall(r"result\.options\.emplace_back\(.*?\);", text)
    expect(sorted(added) == sorted(PARSERS_OPTIONS),
           "the parser adds the options the list knows and no other: %s" % sorted(set(added) ^ set(PARSERS_OPTIONS)))
    expect(set(window.PARSERS_KEYS) == set(PARSERS_WORDS), "the list's typed words are the parser's three")
    expect(all(word.endswith("=") and (key,) == tuple(window.PARSERS_KEYS.get(word[:-1], ()))
               for word, key in window.TYPED_KEYS.items()),
           "the window's typed word and its key are the parser's: %s" % window.TYPED_KEYS)
    for word, line in PARSERS_WORDS.items():
        expect(text.count(line) == 1, "the parser's table has %s once, for its value" % word)
    for value, count in (("&raw.output_label,", 2), ("&raw.rotation,", 1)):
        expect(text.count(value) == count, "%s is filled by %d words of the parser's table" % (value, count))
    written = {
        "raw.output_label": re.findall(r'"([a-z_.\-]+)="', PARSERS_OPTIONS[1]),
        "raw.rotation": re.findall(r'"?,?([a-z_.\-]+)="', PARSERS_OPTIONS[2]),
    }
    for word, line in PARSERS_WORDS.items():
        value = "raw.output_label" if "raw.output_label" in line else "raw.rotation"
        expect(list(window.PARSERS_KEYS[word]) == written[value],
               "%s makes the keys the parser's statement writes: %s" % (word, written[value]))


def key_of(word):
    """The setting an option names, or nothing for another word."""
    return word[len("--options="):].split("=", 1)[0] if word.startswith("--options=") else None


def main(windows_header, closed_header, baseline_file, parser_source):
    import yaml
    windows_text, closed_text = code(open(windows_header).read()), code(open(closed_header).read())
    lines = windows_lines(windows_text)
    of_the_window = set(lines)
    of_the_closed = set(table(closed_text, tables.CLOSED))
    expect(len(lines) == len(table(windows_text, tables.WINDOWS)),
           "every line of the window's table says which of the window's lines names it")
    both_tables = tables.read(windows_header, closed_header)
    expect(set(both_tables["closed"]) == of_the_closed
           and set(both_tables["both"]) | set(both_tables["program"]) == of_the_window
           and not set(both_tables["both"]) & set(both_tables["program"]),
           "the tables as the cases' stand-in is given them are the two tables")
    the_parsers_typed_words(parser_source)
    # One key is a line of both tables: the sound's switch. The window's table holds it as the constant the
    # window writes, which is what the column says of the window's line; the closed table holds it as 0 or 1 of
    # the line's own word, the one rule asked of an exported job's line (unit 31j, JobLaunch.h).
    in_both = {"pipeline.hmaudio.enable"}
    expect(of_the_window and of_the_closed and of_the_window & of_the_closed == in_both,
           "the two tables are read, and the sound's switch alone is a line of both: %s"
           % sorted(of_the_window & of_the_closed))
    classes = (window.PLAYED, window.OPEN, window.REFUSED, window.NEVER)

    # Every word of the list has its place in the column, and the column has no word the list has not.
    words = [word for word in window.WORDS + window.START_WORDS]
    literals = {word.literal for word in words}
    expect(literals == set(window.CALIBRATING),
           "the column has the list's words and no other: %s" % sorted(literals ^ set(window.CALIBRATING)))
    for literal, (kind, by) in window.CALIBRATING.items():
        expect(kind in classes and by, "the column says what a line that calibrates does with %s" % literal)
    names = {variable.name for variable in window.VARIABLES} | {name for _, name, _, _, _ in window.OTHER_VARIABLES}
    expect(names == set(window.CALIBRATING_VARIABLES),
           "the column has the list's variables and no other: %s" % sorted(names ^ set(window.CALIBRATING_VARIABLES)))
    for name, (kind, by) in window.CALIBRATING_VARIABLES.items():
        expect(kind in classes and by, "the column says what a line that calibrates does with %s" % name)
    # The controls' keys: the framing's four, every switch of the player analytics with its second key, the
    # side's two, the fields of a switch that is on, and the replay's.
    controls = {"pipeline.ds-playtracker.private-properties." + key for key in window.RINK_FRAMING_KEYS}
    controls |= {key for pair in window.ANALYTICS_SWITCHES + [window.ANALYTICS_SIDE] for key in pair if key}
    controls |= {key for key, second, _ in window.ANALYTICS_FIELDS for key in (key, second) if key}
    replays = {key_of(literal) or literal for literal in window.CONTROLS[2].literals}
    controls |= replays
    expect(controls == set(window.CALIBRATING_CONTROLS),
           "the column has the controls' keys and no other: %s" % sorted(controls ^ set(window.CALIBRATING_CONTROLS)))

    # A key the column calls open is a line of the table it names, and of no other; a key it calls refused, or
    # never sent, is a line of neither.
    placed = {}
    for word in words:
        if word.key is not None:
            placed[word.key] = window.CALIBRATING[word.literal]
        # A typed word the parser makes a key of is placed by that key.
        for key in window.PARSERS_KEYS.get(word.literal.rstrip("="), ()):
            placed[key] = window.CALIBRATING[word.literal]
    # A word that names its key by a pattern is placed by each key the pattern can name (PATTERN_KEYS): a
    # flip's two and a side's six, all the scoreboard's.
    # (The group's word, `--options=%1`, is a whole group of settings and no key's pattern.)
    patterned = {word.literal for word in words if word.key is None and word.literal.startswith("--options=")
                 and "%" in word.literal.split("=", 2)[1] and not word.literal.startswith("--options=%")}
    expect(patterned == set(window.PATTERN_KEYS),
           "the words that name a key by a pattern are the list's: %s" % sorted(patterned ^ set(window.PATTERN_KEYS)))
    for literal, keys in window.PATTERN_KEYS.items():
        stem = literal[len("--options="):].split("%1")[0]
        expect(keys and all(key.startswith(stem) for key in keys), "the keys of %s begin as the word does" % literal)
        placed.update((key, window.CALIBRATING[literal]) for key in keys)
    placed.update((key, place) for key, place in window.CALIBRATING_CONTROLS.items() if not key.startswith("--"))
    for key, (kind, by) in sorted(placed.items()):
        if kind == window.OPEN:
            expect(by.startswith((window.CLOSED_TABLE, window.WINDOWS_TABLE)),
                   "an open key names its table: %s" % key)
            in_the_window = by.startswith(window.WINDOWS_TABLE)
            expect((key in of_the_window) == in_the_window
                   and (key in of_the_closed) == (not in_the_window or key in in_both),
                   "the open key %s is a line of the table the column names, and of no other but for the sound's "
                   "switch" % key)
        else:
            expect(key not in of_the_window and key not in of_the_closed,
                   "the key %s, which the column calls %s, is a line of neither table" % (key, kind))
    # The group's six are the closed table's constants, each a line of it.
    for item in window.CONSTANT_GROUP.split(","):
        expect(item.split("=")[0] in of_the_closed, "the group's %s is a line of the closed table" % item)
    # The window's table opens nothing the window does not write.
    for key in sorted(of_the_window):
        expect(key in placed and placed[key][0] == window.OPEN,
               "the window's table's %s is a key the list has, open on a line that calibrates" % key)

    # THE LINES. A calibration the window has still to make, in each of its three forms: Play of a game still
    # to calibrate, the same in Stitching Calibration mode, and Restart Stage; with everything the builder can
    # switch on, so that every key it writes is on a line.
    baseline = yaml.safe_load(open(baseline_file))
    sided = dict(baseline, game=dict(baseline.get("game") or {}, home_is_dark=True))
    points = baseline["stitching"]["control_point_limit"]
    pending = dict(pending="input", owner="OWNER", control_points=points)
    states = {
        "Play of a game still to calibrate": window.Play(
            "game", "/c.yaml", telemetry_directory="/out/game", memory_profile="low", **pending),
        "the same without a window, into an archive": window.Play(
            "game", "/c.yaml", embedded=False, render=False, archives=["ENCODE_FILE"],
            telemetry_directory="/out/game", **pending),
        "the same into the sink that discards": window.Play(
            "game", "/c.yaml", embedded=False, render=False, drivegpt=False, **pending),
        "Stitching Calibration mode of such a game": window.Play(
            "game", "/c.yaml", calibration_mode=True, memory_profile="low", **pending),
        "a calibration pending from a later stage": window.Play(
            "game", "/c.yaml", telemetry_directory="/out/game", **dict(pending, pending="features")),
        "Restart Stage": window.Play(
            "game", "/c.yaml", calibration_mode=True, paint=True, forced=True, **pending),
        "Restart Stage without a window": window.Play(
            "game", "/c.yaml", calibration_mode=True, embedded=False, render=False, forced=True, **pending),
        # Every control of the scoreboard moved (unit 30n): the scale, the two flips, the position, the
        # display, the layout, the rate and the generated graphic's two sides, with Keep timeline's word.
        "Play of a game still to calibrate, the scoreboard's controls moved": window.Play(
            "game", "/c.yaml", embedded=False, render=False, drivegpt=False, scoreboard_scale=1.25,
            flips=dict(flip_horizontal=True, flip_vertical=True), scoreboard_position="upper-right",
            display="both", layout="vallco", reading_rate=5,
            teams=dict(home=dict(name="Sharks", color="#006D75"), away=dict(name="Ducks", color="#F47A38")),
            **pending),
    }
    moved = "Play of a game still to calibrate, the scoreboard's controls moved"
    # Restart Stage forces in Stitching Calibration mode alone: the builder makes no forced line of Program's.
    try:
        window.words(window.Play("game", "/c.yaml", forced=True, **pending), sided)
    except AssertionError as error:
        expect("Stitching Calibration mode alone" in str(error), "a forced line of Program's is none: %s" % error)
    else:
        expect(False, "the builder makes no forced line of Program's")
    order = [word.literal for word in window.WORDS]
    on_the_panorama, on_program = set(), set()
    for name, play in states.items():
        whole = window.words(play, sided)
        line = window.words(play, sided)
        expect("--clean-expected-invalidation-id=OWNER" in line, "%s: the owner's word" % name)
        expect(("--force-reconfigure" in line) == play.forced, "%s: Restart Stage's word" % name)
        expect("--options=" + window.CONSTANT_GROUP in whole
               and "--options=pipeline.hmstitcher.calibration-frame-count=%d" % play.frame_count in line,
               "%s: the group and the count of a pending calibration" % name)
        expect(("--stitching-calibration-with-ice-mask" in line) == (play.calibration_mode and play.paint),
               "%s: the mask's word with the paint, in Stitching Calibration mode" % name)
        # The calibration's words stand where the window writes them: behind the pace's word and before the
        # stage's and the structural file's.
        at = [line.index(word) for word in line
              if word in ("--force-reconfigure", "-c") or word.startswith("--clean-expected-invalidation-id=")]
        expect(at == sorted(at) and line.index("-c") > line.index("--enable-sources=URI-MULTIPLE"),
               "%s: the calibration's words in the window's order: %s" % (name, line[:8]))
        expect(order.index("--force-reconfigure") < order.index("--clean-expected-invalidation-id=%1")
               < order.index("--stitching-calibration-only"), "the list has those words in that order")
        for word in whole:
            key = key_of(word)
            if key is None or "," in word:
                continue
            (on_the_panorama if play.calibration_mode else on_program).add(key)
            kind, by = placed.get(key, (None, None))
            expect(kind == window.OPEN, "%s: %s is open on a line that calibrates: %s" % (name, key, kind))
        # Every key the line names by its own words, the parser's typed words among them, is a line of a table
        # on that line: the start-up would refuse the line for the first that is not.
        named = window.launch_keys(whole)
        expect("output.label" in named, "%s: the window's word of the label is the label's key" % name)
        (on_the_panorama if play.calibration_mode else on_program).update(
            key for key in named if key in window.PARSERS_KEYS["--output-label"])
        refused = tables.outside(both_tables, named, not play.calibration_mode)
        expect(refused is None, "%s: the tables hold every key the line names: %s is outside them" % (name, refused))
        # The scoreboard's keys on the line: Keep timeline's alone where no control was moved, on a Play of
        # Program without an archive; every key of the board where each was.
        boards = sorted(key for key in named if key.startswith("rink.scoreboard."))
        every = sorted(["rink.scoreboard.scoreboard_scale", "rink.scoreboard.position", "rink.scoreboard.display",
                        "rink.scoreboard.readings.layout", "rink.scoreboard.readings.per_second",
                        "rink.scoreboard.readings.record"]
                       + [key for keys in window.PATTERN_KEYS.values() for key in keys])
        expect(boards == every if name == moved else boards in ([], ["rink.scoreboard.readings.record"]),
               "%s: the scoreboard's keys on the line: %s" % (name, boards))
        expect(all(key in of_the_window for key in boards), "%s: each is a line of the window's table" % name)
        environment = window.environment(play, "/games", "/configs", 7, runtime_cache="/cache",
                                         layout_frames="/frames")
        expect(environment.get(window.LAYOUT_FRAMES) == "/frames",
               "%s: the scoreboard layout's directory is on a line that calibrates" % name)
        expect(environment.get("HSTREAM_CALIBRATION_PENDING") == "1"
               and environment.get("HSTREAM_CALIBRATION_START_STAGE") == play.pending
               and environment.get("HSTREAM_CALIBRATION_INVALIDATION_ID") == "OWNER"
               and environment.get("HM_MAX_CONTROL_POINTS") == str(points)
               and environment.get("HM_STITCH_CALIBRATION_FRAME_COUNT") == str(play.frame_count)
               and environment.get("HSTREAM_RINK_LEVELING_FLOW") == "1"
               and environment.get("HSTREAM_PROJECTION_CROP_FLOW") == "1",
               "%s: the variables of a pending calibration: %s" % (name, sorted(environment)))
        for variable in environment:
            kind, _ = window.CALIBRATING_VARIABLES.get(variable, (window.PLAYED, None)) \
                if variable not in window.INHERITED else (window.PLAYED, None)
            expect(kind == window.PLAYED, "%s: the variable %s is played on a line that calibrates" % (name, variable))
    # A game that only plays has none of them.
    plays = window.Play("game", "/c.yaml", telemetry_directory="/out/game")
    played = window.environment(plays, "/games", "/configs", 7)
    expect(not any(word == "--force-reconfigure" or word.startswith("--clean-expected-invalidation-id=")
                   for word in window.words(plays, baseline))
           and not any(name in played for name in (
               "HSTREAM_CALIBRATION_PENDING", "HSTREAM_CALIBRATION_START_STAGE",
               "HSTREAM_CALIBRATION_INVALIDATION_ID", "HM_MAX_CONTROL_POINTS", "HM_STITCH_CALIBRATION_FRAME_COUNT",
               "HSTREAM_RINK_LEVELING_FLOW")),
           "a game that only plays has no word and no variable of a calibration")
    # Which of the window's lines names a line of the window's table: both, exactly where the builder writes
    # the key on the panorama's line.
    for key, both in sorted(lines.items()):
        if key in on_program or key in on_the_panorama:
            expect(both == (key in on_the_panorama),
                   "the window's table's %s is of %s" % (key, "both lines" if key in on_the_panorama
                                                         else "Program's line alone"))
        else:
            # What the builder does not write: a changed detector's engine and the replay's database and run.
            expect(not both, "the window's table's %s, which no built line names, is of Program's line alone" % key)
    expect(on_the_panorama <= on_program | {"pipeline.hmstitcher.calibration-frame-count"},
           "the panorama's line names no key that Program's does not: %s" % sorted(on_the_panorama - on_program))

    print("%d checks, %d failed" % (checked, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    if len(sys.argv) != 5:
        print("usage: WindowCalibrationListTest.py amd_sides/WindowCalibration.h amd_sides/CalibrationLaunch.h "
              "baseline.yaml AmdPipelineOptions.cpp")
        sys.exit(2)
    sys.exit(main(*sys.argv[1:]))
