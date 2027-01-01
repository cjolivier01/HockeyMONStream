#!/usr/bin/env python3
"""The kept records of the main window's launches that calibrate, against the window's list; and the recorder.

    AmdWindowCalibrationRecordTest.py amd_sides/WindowCalibration.h amd_sides/CalibrationLaunch.h baseline.yaml

A record is what a real desktop gave its runner for one state of a calibration it had still to make: the
line, the variables and the game's settings as the launch met them, written down by AmdWindowRecorder.py and
kept in its normal form with the state it is of (amd_cases/window_records/NAME.yaml: `state`, `words`,
`variables`, `settings`). The cases of the window's lines that calibrate launch lines the list's builder makes
(amd_sides/WindowLine.py) on games staged as a record's settings have them. This holds the records, the list
and the builder to each other, and runs no program but the recorder:

  - a record holds nothing of the session it was made in, by the forms this test has for it: no path but one
    that begins with a name in braces (so none from a file system's root or a home, and none that begins at a
    directory's or an account's name), no host's nickname, no identity of a run, a claim or a window, no
    recording's file name, no date, and no name in braces but the normal form's; the game behind `-g`, the
    structural file behind `-c` and every camera's key in the settings are the normal form's names. A time
    of day alone has no form here: a record holds positions in a recording as hours, minutes and seconds;
  - every word of a record's line is a word of the list, and the list's builder makes the record's line from
    the record's state, word for word, over the baseline and the record's settings;
  - every variable of a record is a variable of the list; the builder's environment for the state is the
    record's, value for value, the scoreboard layout's directory among them; and what a record has beyond
    it is what the list says the window gives a launch the builder does not: a managed run's four, the
    failure analysis's binding and the desktop's own claim;
  - a record's settings hold the calibration pending under the owner the line names, from the stage the
    variables name, with the two numbers the variables give;
  - every key a record's line names by its own words is a line of a table of the start-up on that line
    (amd_sides/WindowTables.py), the scoreboard's apart;
  - the recorder writes a launch down as its head says, ends with its status, and its normal form of a
    made-up launch holds none of that launch's own values.

docs/gpu-backend-one-application-plan.md, unit 30i.
"""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

import yaml

import AmdWindowRecorder as recorder

# The list and the tables' reader stand in amd_sides, which the rule names among its imports: a run by hand,
# with the rule's arguments and no more, finds them there too.
sys.path.insert(0, str(Path(__file__).with_name("amd_sides")))
import WindowLine as window  # noqa: E402
import WindowTables as tables  # noqa: E402

checked = 0
failures = []


def expect(condition, what):
    global checked
    checked += 1
    if not condition:
        failures.append(what)
        print("FAILED: " + what)


# The names in braces of the normal form.
NAMES = re.compile(r"\{(GAME|GAMES|CONFIGURATION|OUTPUT|RUN|OWNER|BINDING|CLAIM|PARENT|LAYOUT FRAMES|"
                   r"WINDOW [1-9]|LEFT [1-9]|RIGHT [1-9])\}")
# What a kept record may not hold: a path that begins at a file system's root or at a home (a path of the
# normal form begins with a name in braces), a host's nickname, an identity (the form of the owner's, a run's,
# a claim's token, a binding), a process's or a window's number as a word's value.
FORBIDDEN = [
    (re.compile(r"(?<![}\w.])/[\w.]"), "a path from a file system's root"),
    (re.compile(r"~/"), "a path of a home"),
    (re.compile(r"\.(mp4|mov|mkv|insv|lrv|360)\b", re.IGNORECASE), "a recording's file name"),
    (re.compile(r"\b(19|20)\d\d-\d\d-\d\d\b"), "a date"),
    (re.compile(r"\b(ripper|rocky|monster|stubby|meshy|mini)\b"), "a host"),
    (re.compile(r"\b[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\b"), "an identity"),
    (re.compile(r"\b[0-9a-f]{20,}\b"), "a token"),
    (re.compile(r"(window-id|preview-windows|PARENT_PID)[=:][^{\n]*\b\d{2,}"), "a window's or a process's number"),
]


# A run of a path's characters that holds a slash.
PATH = re.compile(r"[^\s'\"=:,\[\]]*/[^\s'\",\]]*")
# The maps of a game's settings whose keys are its cameras' recordings.
BY_CAMERA = ("input_cameras", "input_start_times")


def cameras_keys(node):
    """Every key of a map that is keyed by a camera's recording, wherever the settings hold one."""
    if isinstance(node, dict):
        for key, value in node.items():
            if key in BY_CAMERA and isinstance(value, dict):
                yield from (str(camera) for camera in value)
            else:
                yield from cameras_keys(value)
    elif isinstance(node, list):
        for value in node:
            yield from cameras_keys(value)


def merged(under, over):
    result = dict(under)
    for key, value in over.items():
        result[key] = merged(result[key], value) if isinstance(value, dict) and isinstance(result.get(key), dict) \
            else value
    return result


def filled(text):
    """A text of a record with the session's own values given."""
    values = {"GAME": "game", "GAMES": "/games", "CONFIGURATION": "/configuration", "OUTPUT": "/output",
              "RUN": "run", "OWNER": "owner", "BINDING": "binding", "CLAIM": "claim", "PARENT": "7",
              "LAYOUT FRAMES": "/frames"}

    def value(match):
        name = match.group(1)
        if name in values:
            return values[name]
        kind, number = name.split()
        return {"WINDOW": "90", "LEFT": "left-", "RIGHT": "right-"}[kind] + number

    return NAMES.sub(value, text)


def play_of(record):
    """The state a record is of, as the list's builder takes one."""
    words = [filled(word) for word in record["words"]]
    state = {name: filled(value) if isinstance(value, str) else value for name, value in record["state"].items()}
    for word in words:
        if word.startswith("--ui-preview-windows="):
            state["windows"] = {channel: int(number) for channel, number in (
                part.split(":", 1) for part in word.split("=", 1)[1].split(","))}
        if word.startswith("--ui-preview-active="):
            state.setdefault("active", word.split("=", 1)[1])
        if word.startswith("--clean-expected-invalidation-id="):
            state["owner"] = word.split("=", 1)[1]
    structural = words[words.index("-c") + 1]
    return window.Play(words[words.index("-g") + 1], structural, **state), words


def the_record(path, baseline, both_tables):
    name = path.stem
    text = path.read_text()
    # Nothing of the session it was made in.
    for line_number, line in enumerate(text.splitlines(), 1):
        for form, what in FORBIDDEN:
            expect(not form.search(line), "%s holds %s on line %d: %s" % (name, what, line_number, line.strip()[:120]))
        for braced in re.findall(r"\{[A-Z][A-Z 0-9]*\}", line):
            expect(NAMES.fullmatch(braced), "%s: %s is a name of the normal form" % (name, braced))
        # A path begins with a name in braces: one that begins at a directory's or an account's name is the
        # session's. (The head's comment names files of this repository.)
        if not line.lstrip().startswith("#"):
            for path in PATH.findall(line):
                expect(path.startswith("{"), "%s holds a path that begins with no name in braces on line %d: %s" % (
                    name, line_number, path[:120]))
    record = yaml.safe_load(text)
    # The game and the structural file as the line names them, and every camera's key in the settings.
    raw = record["words"]
    expect(raw[raw.index("-g") + 1] == "{GAME}", "%s: the word behind -g is the game's name in braces: %s" % (
        name, raw[raw.index("-g") + 1]))
    expect(raw[raw.index("-c") + 1] == "{CONFIGURATION}/ds_hockey_app_config.yaml",
           "%s: the word behind -c is the structural file of the configuration in braces: %s" % (
               name, raw[raw.index("-c") + 1]))
    keyed = list(cameras_keys(record["settings"]))
    expect(keyed and all(re.fullmatch(r"\{(LEFT|RIGHT) [1-9]\}", key) for key in keyed),
           "%s: every camera's key in the settings is a recording's name in braces: %s" % (name, keyed))
    # `before`, where a record has it, is what the game held beside its cameras' lists when the desktop opened
    # it: the switches its operator had moved.
    expect(sorted(set(record) - {"before"}) == ["settings", "state", "variables", "words"],
           "%s has the four parts: %s" % (name, sorted(record)))
    settings = record["settings"]
    play, words = play_of(record)
    expect(play.pending and play.control_points, "%s is of a calibration the window has still to make" % name)

    # THE LINE. Every word is the list's, and the builder makes the line from the state.
    stems = [word.literal.split("%1")[0] for word in window.WORDS + window.START_WORDS]
    for index, word in enumerate(words):
        if index and words[index - 1] in ("-g", "-c"):
            continue
        known = any(word.startswith(stem) and (stem.endswith("=") or stem == word or not stem.startswith("--options="))
                    for stem in stems)
        control = (word.startswith("--options=")
                   and word[len("--options="):].split("=")[0] in window.CALIBRATING_CONTROLS)
        expect(known or control, "%s: %s is a word of the window's list" % (name, word[:80]))
    resolved = merged(baseline, yaml.safe_load(filled(yaml.safe_dump(settings))))
    # With the word startPipeline writes behind the line for a managed run that records: the run's directory.
    built = window.words(play, resolved) + window.started_words(
        play, filled("{OUTPUT}/{GAME}/runs/{RUN}"))
    expect(built == words, "%s: the builder makes the record's line: %s" % (
        name, [pair for pair in zip(built + [None] * len(words), words + [None] * len(built))
               if pair[0] != pair[1]][:4]))

    # THE VARIABLES.
    variables = {key: filled(str(value)) for key, value in record["variables"].items()}
    names = ({variable.name for variable in window.VARIABLES} | {entry[1] for entry in window.OTHER_VARIABLES}
             | set(window.INHERITED))
    # The failure analysis's binding stands in the list under the name its source gives it.
    names = {"HSTREAM_FAILURE_BINDING" if entry == "hm::stitching::failure::kBindingEnvironment" else entry
             for entry in names}
    for variable in variables:
        expect(variable in names, "%s: the variable %s is the list's" % (name, variable))
    made = window.environment(play, "/games", "/configuration", 7, layout_frames="/frames")
    for variable, value in made.items():
        if variable in window.INHERITED:
            continue
        expect(variables.get(variable) == value,
               "%s: the builder gives %s as the record has it: %r, %r" % (
                   name, variable, value, variables.get(variable)))
    beyond = sorted(set(variables) - set(made))
    managed = ["HM_OUTPUT_WORK_DIR", "HSTREAM_ARCHIVE_RUN_ID", "HSTREAM_JOB_MANIFEST", "HSTREAM_RUNTIME_CACHE_DIR"]
    desktops = ["HSTREAM_FAILURE_BINDING", "HSTREAM_GAME_OPERATION_GAME", "HSTREAM_GAME_OPERATION_TOKEN"]
    expect(beyond == sorted((managed if play.managed() else []) + desktops),
           "%s: what the record has beyond the builder's is a managed run's and the desktop's own: %s" % (name, beyond))
    expect(variables.get("HSTREAM_CALIBRATION_INVALIDATION_ID") == play.owner == "owner"
           and variables.get("HSTREAM_CALIBRATION_PENDING") == "1"
           and variables.get("HSTREAM_CALIBRATION_START_STAGE") == play.pending,
           "%s: the variables name the owner and the stage of a pending calibration" % name)

    # THE GAME as the launch meets it.
    state = ((settings.get("hstream_ui") or {}).get("stitching_calibration") or {})
    expect(state.get("status") == "pending" and state.get("invalidation_id") == "{OWNER}"
           and state.get("stale_from") == play.pending
           and str(state.get("control_points")) == variables.get("HM_MAX_CONTROL_POINTS") == str(play.control_points)
           and str(state.get("frame_count")) == variables.get("HM_STITCH_CALIBRATION_FRAME_COUNT")
           == str(play.frame_count),
           "%s: the game's calibration is pending under the line's owner, with the variables' numbers: %s" % (
               name, state))
    videos = (settings.get("game") or {}).get("videos") or {}
    expect(videos.get("left") and videos.get("right")
           and all(NAMES.fullmatch(str(chapter)) for side in ("left", "right") for chapter in videos[side]),
           "%s: the game's recordings are named by their place: %s" % (name, videos))

    # THE TABLES hold every key the line names by its own words, the scoreboard's apart.
    named = window.launch_keys(words)
    boards = [key for key in named if key.startswith("rink.scoreboard.")]
    refused = tables.outside(both_tables, [key for key in named if key not in boards], not play.calibration_mode)
    expect(refused is None, "%s: the tables hold every key the line names: %s is outside them" % (name, refused))
    return record


def the_recorder(scratch):
    """The recorder as a runner, on a launch made up here, and that launch's normal form."""
    games, configuration, output = scratch / "games", scratch / "configuration", scratch / "output"
    owner, run, token = "0f0e0d0c-1a2b-4c3d-8e9f-a1b2c3d4e5f6", "4242-99aa88bb-cc77", "ab" * 24
    state = games / "evening" / "_hockeymon"
    state.mkdir(parents=True)
    (state / "config.yaml").write_text(yaml.safe_dump(dict(
        game=dict(videos=dict(left=["L1.MP4", "L2.MP4"], right=["R1.MP4"])),
        stitching=dict(input_cameras={"L1.MP4": dict(camera_config="auto"), "R1.MP4": dict(camera_config="auto")}),
        hstream_ui=dict(stitching_calibration=dict(status="pending", invalidation_id=owner)))))
    # The windows' numbers are short ones that stand inside other words too, as a desktop without a display
    # gives them.
    words = ["--output-label=", "-g", "evening", "--clean-expected-invalidation-id=" + owner, "-c",
             str(configuration / "ds_hockey_app_config.yaml"), "--enable-sinks=RENDER",
             "--options=pipeline.streammux.batched-push-timeout=2147483647,pipeline.hmstitcher.show=0",
             "--ui-preview-windows=stitched:47,program:21", "--ui-preview-active=program",
             "--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=%s/evening" % output,
             "--options=pipeline.ds-playtracker.private-properties.telemetry-game-id=evening"]
    environment = dict(
        PATH=os.environ.get("PATH", "/usr/bin:/bin"), WINDOW_RECORD=str(scratch / "records"), HM_GAME_DIR=str(games),
        HM_CONFIG_ROOT=str(configuration), HM_OUTPUT_WORK_DIR=str(output), HSTREAM_ARCHIVE_RUN_ID=run,
        HSTREAM_JOB_MANIFEST="%s/evening/runs/%s/run.yaml" % (output, run), HSTREAM_CALIBRATION_INVALIDATION_ID=owner,
        HSTREAM_GAME_OPERATION_GAME=str(games / "evening"), HSTREAM_GAME_OPERATION_TOKEN=token,
        HSTREAM_UI_PARENT_PID="31337", HSTREAM_UI_E2E_GAME_ID="evening", HSTREAM_UI_TEST_RUNNER="/a/runner",
        HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR=str(scratch / "tmp" / "hstream-scoreboard-x"), OTHER="kept out")
    program = Path(recorder.__file__)
    for count in (0, 1):
        ended = subprocess.run([sys.executable, "-B", str(program), *words], env=environment, capture_output=True,
                               text=True)
        expect(ended.returncode == recorder.STATUS and "launch-%d" % count in ended.stdout,
               "the recorder ends with its status and says which launch it wrote: %s %r" % (
                   ended.returncode, ended.stdout))
    kept = scratch / "records" / "launch-1"
    expect((kept / "words").read_text().splitlines() == words, "the recorder writes the line, a word a line")
    written = (kept / "variables").read_text().splitlines()
    expect(written == sorted(written) and "OTHER=kept out" not in written and "HM_GAME_DIR=%s" % games in written
           and all(line.startswith(("HM_", "HSTREAM_")) for line in written),
           "the recorder writes the HM_ and HSTREAM_ variables, sorted: %s" % written[:3])
    expect((kept / "settings.yaml").read_text() == (state / "config.yaml").read_text(),
           "the recorder writes the game's settings as they stand")
    expect(sorted(entry.name for entry in state.iterdir()) == ["config.yaml"], "and writes nothing into the game")
    ended = subprocess.run([sys.executable, "-B", str(program), "-g", "evening"],
                           env=dict(PATH=environment["PATH"]), capture_output=True, text=True)
    expect(ended.returncode == 2 and "WINDOW_RECORD" in ended.stderr, "a recorder told no place ends with 2")
    ended = subprocess.run([sys.executable, "-B", str(program), "--normal", str(kept)], capture_output=True, text=True)
    expect(ended.returncode == 0, "the normal form is printed: %s" % ended.stderr[-300:])
    text = ended.stdout
    for own in (str(scratch), owner, run, token, "31337", "stitched:47", "program:21", "evening", "L1.MP4",
                "R1.MP4", "HSTREAM_UI_E2E", "HSTREAM_UI_TEST"):
        expect(own not in text, "the normal form holds nothing of the launch's own: %s" % own)
    for form, what in FORBIDDEN:
        expect(not form.search(text), "the normal form of a made-up launch holds %s" % what)
    normal = yaml.safe_load(text)
    expect(normal["words"] == [
        "--output-label=", "-g", "{GAME}", "--clean-expected-invalidation-id={OWNER}", "-c",
        "{CONFIGURATION}/ds_hockey_app_config.yaml", "--enable-sinks=RENDER",
        "--options=pipeline.streammux.batched-push-timeout=2147483647,pipeline.hmstitcher.show=0",
        "--ui-preview-windows=stitched:{WINDOW 1},program:{WINDOW 2}", "--ui-preview-active=program",
        "--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir={OUTPUT}/{GAME}",
        "--options=pipeline.ds-playtracker.private-properties.telemetry-game-id={GAME}"],
        "the normal form's words: %s" % normal["words"])
    expect(normal["variables"] == {
        "HM_CONFIG_ROOT": "{CONFIGURATION}", "HM_GAME_DIR": "{GAMES}", "HM_OUTPUT_WORK_DIR": "{OUTPUT}",
        "HSTREAM_ARCHIVE_RUN_ID": "{RUN}", "HSTREAM_CALIBRATION_INVALIDATION_ID": "{OWNER}",
        "HSTREAM_GAME_OPERATION_GAME": "{GAMES}/{GAME}", "HSTREAM_GAME_OPERATION_TOKEN": "{CLAIM}",
        "HSTREAM_JOB_MANIFEST": "{OUTPUT}/{GAME}/runs/{RUN}/run.yaml",
        "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR": "{LAYOUT FRAMES}", "HSTREAM_UI_PARENT_PID": "{PARENT}"},
        "the normal form's variables: %s" % normal["variables"])
    expect(normal["settings"] == dict(
        game=dict(videos=dict(left=["{LEFT 1}", "{LEFT 2}"], right=["{RIGHT 1}"])),
        stitching=dict(input_cameras={"{LEFT 1}": dict(camera_config="auto"), "{RIGHT 1}": dict(camera_config="auto")}),
        hstream_ui=dict(stitching_calibration=dict(status="pending", invalidation_id="{OWNER}"))),
        "the normal form's settings: %s" % normal["settings"])


def main(windows_header, closed_header, baseline_file):
    baseline = yaml.safe_load(open(baseline_file))
    both_tables = tables.read(windows_header, closed_header)
    kept = sorted((Path(__file__).resolve().parent / "amd_cases" / "window_records").glob("*.yaml"))
    expect(kept, "the records are found")
    states = {}
    for path in kept:
        record = the_record(path, baseline, both_tables)
        states[path.stem] = record["state"]
    # The records are of different states.
    expect(len({yaml.safe_dump(state, sort_keys=True) for state in states.values()}) == len(states),
           "each record is of a state of its own")
    with tempfile.TemporaryDirectory(prefix="window-record-") as scratch:
        the_recorder(Path(scratch))
    print("%d records, %d checks, %d failed" % (len(kept), checked, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    if len(sys.argv) != 4:
        print("usage: AmdWindowCalibrationRecordTest.py amd_sides/WindowCalibration.h amd_sides/CalibrationLaunch.h "
              "baseline.yaml")
        sys.exit(2)
    sys.exit(main(*sys.argv[1:]))
