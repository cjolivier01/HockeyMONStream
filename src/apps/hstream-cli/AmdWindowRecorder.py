#!/usr/bin/env python3
"""The desktop's main window's launch, written down: a runner that records and ends, and a record's normal form.

    AmdWindowRecorder.py WORD...             as the desktop's runner: the launch is written down, and it ends
    AmdWindowRecorder.py --normal DIRECTORY  one launch's record in its normal form, on the standard output

The main window plans a calibration itself before it launches its runner: it invalidates what the game holds,
writes the solve's inputs and the pending calibration into the game's settings under an owner it makes, and
gives the runner a line and an environment for that state (HStreamWindow::startPipeline). The cases of the
window's lines that calibrate (AmdWindowCalibrationCases.py) launch such lines without a desktop, from the
list of the window's words (amd_sides/WindowLine.py). A record is what ties the two: the words a real desktop
gave its runner for one state, the variables it gave, and the game's settings as that launch met them.

AS THE RUNNER. A desktop started with HSTREAM_UI_TEST_RUNNER naming a program that starts this file with the
words it is given (amd_window_calibration_recorded_test writes a shell's line for it) launches it in the
runner's place. It writes, under the directory WINDOW_RECORD names, a directory `launch-N` with three files: `words`
(the line, a word a line), `variables` (every variable of the environment whose name begins with HM_ or
HSTREAM_, NAME=VALUE a line) and `settings.yaml` (the settings of the game the line names, as they stand).
Then it ends with status 3: a runner that failed before it began, which the window takes for a calibration
that did not finish. It reads no recording, claims no game and writes nothing into one.

THE NORMAL FORM is a record without what is one session's own, each replaced by a name in braces:
  {GAME}            the game's name            {GAMES}       the games' root
  {CONFIGURATION}   the configuration's root   {OUTPUT}      the output root of a managed run
  {RUN}             a managed run's identity   {OWNER}       the calibration's owner, which the window makes
  {BINDING}         the failure analysis's binding           {CLAIM}  the token of the desktop's own claim
  {PARENT}          the desktop's process      {LAYOUT FRAMES}  the directory of the scoreboard layout's frame
  {WINDOW n}        the n-th window the line names           {LEFT n}, {RIGHT n}  a camera's n-th recording
and without the variables that are the desktop's test's own switches or the recording's (NOT_THE_WINDOWS). It
is a map of three: `words`, `variables` and `settings`. What a record holds of the recordings themselves stays
(the cameras' optics as the window read them): a record is of one pair of cameras.
docs/gpu-backend-one-application-plan.md, unit 30i.
"""

import os
from pathlib import Path
import re
import sys

# The variables written down: the window's are among them.
RECORDED = ("HM_", "HSTREAM_")
# What is no variable of the window's: the switches of the desktop's own test, which starts the window for a
# record, and what a case's harness gives every launch.
NOT_THE_WINDOWS = ("HSTREAM_UI_E2E_", "HSTREAM_UI_TEST_", "HSTREAM_AMD_TEST_", "HSTREAM_USER_CONFIG_SNAPSHOT")
STATUS = 3
# The option whose value is the game's name: the name the play tracker's database knows the game by.
GAMES_NAME_IN_THE_DATABASE = "--options=pipeline.ds-playtracker.private-properties.telemetry-game-id="


def game_of(words):
    """The game a line names."""
    for index, word in enumerate(words):
        if word in ("-g", "--game-id") and index + 1 < len(words):
            return words[index + 1]
        if word.startswith("--game-id="):
            return word.split("=", 1)[1]
    return None


def record(words, environ):
    """One launch, written down under WINDOW_RECORD. Returns the directory."""
    root = Path(environ["WINDOW_RECORD"])
    root.mkdir(parents=True, exist_ok=True)
    directory = root / ("launch-%d" % len([entry for entry in root.iterdir() if entry.name.startswith("launch-")]))
    directory.mkdir()
    (directory / "words").write_text("".join(word + "\n" for word in words))
    (directory / "variables").write_text("".join(
        "%s=%s\n" % (name, value) for name, value in sorted(environ.items()) if name.startswith(RECORDED)))
    game, games = game_of(words), environ.get("HM_GAME_DIR")
    settings = Path(games, game, "_hockeymon", "config.yaml") if game and games else None
    (directory / "settings.yaml").write_text(settings.read_text() if settings and settings.is_file() else "")
    return directory


def normal(directory):
    """The record of one launch in its normal form: a map of its words, its variables and its game's settings."""
    import yaml
    directory = Path(directory)
    words = (directory / "words").read_text().splitlines()
    variables = dict(line.split("=", 1) for line in (directory / "variables").read_text().splitlines() if "=" in line)
    variables = {name: value for name, value in variables.items()
                 if name.startswith(RECORDED) and not name.startswith(NOT_THE_WINDOWS)}
    settings = (directory / "settings.yaml").read_text()
    game = game_of(words)

    # What is the session's own, each with its name: a value is replaced wherever it stands, the longest first,
    # so that a path under a root keeps what follows the root.
    own = {}

    def named(value, name):
        if value:
            own[value] = name

    owner = [word.split("=", 1)[1] for word in words if word.startswith("--clean-expected-invalidation-id=")]
    named(variables.get("HSTREAM_CALIBRATION_INVALIDATION_ID") or (owner[0] if owner else None), "{OWNER}")
    named(variables.get("HM_GAME_DIR"), "{GAMES}")
    named(variables.get("HM_CONFIG_ROOT"), "{CONFIGURATION}")
    named(variables.get("HM_OUTPUT_WORK_DIR"), "{OUTPUT}")
    named(variables.get("HSTREAM_ARCHIVE_RUN_ID"), "{RUN}")
    named(variables.get("HSTREAM_FAILURE_BINDING"), "{BINDING}")
    named(variables.get("HSTREAM_GAME_OPERATION_TOKEN"), "{CLAIM}")
    named(variables.get("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR"), "{LAYOUT FRAMES}")

    def said(text):
        for value in sorted(own, key=len, reverse=True):
            text = text.replace(value, own[value])
        if game:
            # The game's name where a path names the game.
            text = re.sub(r"(\{(?:GAMES|OUTPUT)\}/)%s(?=/|$)" % re.escape(game), r"\1{GAME}", text)
        return text

    # The windows the line names, in the line's order: a window's number is a short one, and is replaced in
    # the words that name windows alone. And the game's name where a word's value is the name.
    windows = {}

    def window(number):
        return windows.setdefault(number, "{WINDOW %d}" % (len(windows) + 1))

    told = []
    for index, word in enumerate(words):
        head, _, value = word.partition("=")
        if game and word == game and index and words[index - 1] in ("-g", "--game-id"):
            told.append("{GAME}")
        elif head in ("--ui-preview-windows", "--source-render-window-ids", "--render-window-id") and value:
            parts = [part.rpartition(":") for part in value.split(",")]
            told.append(head + "=" + ",".join(channel + colon + window(number) for channel, colon, number in parts))
        elif game and word in ("--game-id=" + game, GAMES_NAME_IN_THE_DATABASE + game):
            told.append(word[:-len(game)] + "{GAME}")
        else:
            told.append(said(word))
    if "HSTREAM_UI_PARENT_PID" in variables:
        variables["HSTREAM_UI_PARENT_PID"] = "{PARENT}"
    variables = {name: said(value) for name, value in sorted(variables.items())}

    # The game's settings, with each camera's recordings by their place in its list: every text of them, a
    # key's or a value's, is said as the words are.
    document = yaml.safe_load(settings) or {}
    videos = ((document.get("game") or {}).get("videos") or {}) if isinstance(document, dict) else {}
    chapters = {}
    for side in ("left", "right"):
        for index, name in enumerate(videos.get(side) or []):
            chapters[str(name)] = "{%s %d}" % (side.upper(), index + 1)

    def text(value):
        return chapters.get(value) or said(value)

    def renamed(node):
        if isinstance(node, dict):
            return {text(key) if isinstance(key, str) else key: renamed(value) for key, value in node.items()}
        if isinstance(node, list):
            return [renamed(value) for value in node]
        return text(node) if isinstance(node, str) else node

    return dict(words=told, variables=variables, settings=renamed(document))


def main(arguments):
    if arguments[:1] == ["--normal"] and len(arguments) == 2:
        import yaml
        sys.stdout.write(yaml.safe_dump(normal(arguments[1]), sort_keys=False, default_flow_style=False, width=110))
        return 0
    if "WINDOW_RECORD" not in os.environ:
        print("AmdWindowRecorder.py: WINDOW_RECORD names no directory for the record", file=sys.stderr)
        return 2
    directory = record(arguments, os.environ)
    print("AmdWindowRecorder.py: launch of %d words written down as %s" % (len(arguments), directory.name), flush=True)
    return STATUS


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
