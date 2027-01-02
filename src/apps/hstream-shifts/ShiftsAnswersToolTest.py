#!/usr/bin/env python3
"""Runs the built hstream-shifts for what a program needs of it and a person at a terminal does not
(docs/shift-programs.md).

Why a command refused, as a word: the line `HSTREAM_SHIFTS refused=WORD` on the standard error, directly after
the refusal's sentence, once a process; and for `video` over several players one line a player it goes on
past, with the player, while the exit status stays the first finding's. REACHED_BY names, for every word of the
document's table, the case of the tool's tests that reaches it through a command; the cases here are the ones
the other tests do not have: a game's file system without room for a video, a document that another program
saved between a command's read and its save (answers_shim.so, preloaded, brings both about), and a build that
decodes no picture.

`scan --can-scan`: whether this build can scan at all, asked of the scan's program through the tool and by
itself, with no game, no baseline and no model; and that the answer is the one a scan of a made-up run gives.

`solve` and `roster --suggest` with `--shifts NAME`: a run named by its list, as `list` names a list.

`roster --suggest --json`: the suggestion as one document, held to what the prose says of the same evidence.

`list`: whether a list is old (the member `made_with` of `--json`, the sentences among what to check, and
`--check-evidence`).

The games and their helpers are those of ShiftsToolTest.py and ShiftsSolveToolTest.py. Every game, player and
number is made up.
"""

import errno
import importlib.util
import json
import os
from pathlib import Path
import platform
import re
import resource
import shutil
import subprocess
import sys
import tempfile
import time
import traceback

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import ShiftsSolveToolTest as solving  # noqa: E402  pylint: disable=wrong-import-position
import ShiftsToolTest as base  # noqa: E402  pylint: disable=wrong-import-position

DONE, FAILED, USAGE, REFUSED, MISSING, TRY_LATER, CONFIGURATION, STOPPED = 0, 1, 64, 65, 69, 75, 78, 130

# Brings about the two states a test cannot: see AnswersShim.c.
SHIM = Path(os.environ.get("HSTREAM_ANSWERS_SHIM", "src/apps/hstream-shifts/answers_shim.so")).resolve()

# A refusal's line, whole.
LINE = re.compile(r"HSTREAM_SHIFTS refused=([a-z][a-z0-9-]*)( player=(home|away):[0-9]{1,2})?\n")

# Every word of the document's table, with the case of the tool's tests that reaches it through a command and
# holds its line: the test's target, then the function.
REACHED_BY = {
    "game-start-wanted": "shifts_tool_test: scan_sources; shifts_solve_tool_test: solve_by_files",
    "scan-work-differs": "shifts_tool_test: scan_stopped, scan_publishing, scan_no_pictures",
    "no-work-directory": "shifts_tool_test: scan_again",
    "no-decoder": "shifts_answers_tool_test: can_scan; shifts_tool_test: scan_no_pictures (a build that decodes "
                  "no picture: the Jetson's)",
    "no-model": "shifts_tool_test: scan_readers",
    "no-helper": "shifts_tool_test: scan_program; shifts_answers_tool_test: can_scan",
    "scan-at-work": "shifts_tool_test: scan_publishing",
    "game-owned": "shifts_tool_test: waits_and_owners, video_stops, rosters, corrections",
    "lock-held": "shifts_tool_test: waits_and_owners, video_stops, rosters, corrections",
    "no-evidence": "shifts_solve_tool_test: solve_in_a_game, solve_refusals; shifts_answers_tool_test: "
                   "named_by_its_list",
    "no-roster": "shifts_tool_test: rosters, own_team; shifts_solve_tool_test: solve_refusals",
    "roster-numbers-clash": "shifts_solve_tool_test: solve_by_files, a_side_nobody_typed",
    "nothing-to-cut": "shifts_tool_test: video_choices, through_videos; shifts_answers_tool_test: refusal_lines",
    "player-not-listed": "shifts_tool_test: video_choices, corrections; shifts_answers_tool_test: refusal_lines",
    "no-room": "shifts_answers_tool_test: no_room",
    "changed-since-read": "shifts_answers_tool_test: changed_since_read",
    "too-few-looks": "shifts_tool_test: scan_sources",
    "corrections-other-clock": "shifts_tool_test: corrections",
    "list-changed-since-video": "shifts_tool_test: through_videos",
}


def words_of(document):
    """The first column of the document's table of words, in its order."""
    lines = document.read_text().split("\n")
    at = lines.index("## Why a command refused: the words")
    rows = []
    for line in lines[at + 1:]:
        if line.startswith("## "):
            break
        if line.startswith("| "):
            rows.append(line)
    assert len(rows) > 2 and rows[0].startswith("| Word ") and set(rows[1]) <= set("|- "), rows[:2]
    words = [row.split(" | ")[0][2:].strip().strip("`") for row in rows[2:]]
    assert all(re.fullmatch(r"[a-z][a-z0-9-]*", word) for word in words), words
    return words


def every_word_has_a_case(document):
    """The document's words are the ones the cases are named for, both ways."""
    words = words_of(document)
    assert len(set(words)) == len(words), words
    assert set(words) == set(REACHED_BY), (sorted(set(words) - set(REACHED_BY)), sorted(set(REACHED_BY) - set(words)))


def shimmed(games, *words, config=None, **settings):
    """The tool with the shim preloaded and these of its settings."""
    assert SHIM.is_file(), SHIM
    environment = {**games.environment(config), "LD_PRELOAD": str(SHIM),
                   **{name: str(value) for name, value in settings.items()}}
    return subprocess.run([str(games.tool), *map(str, words)], env=environment, text=True, capture_output=True,
                          timeout=60, stdin=subprocess.DEVNULL, check=False)


def refusal_lines(games, maker):
    """The line's form and place, that a process says it once, and `video`'s lines a player."""
    # The list: home:17 with three shifts of which one is uncertain, home:4, home:22 with one that is uncertain,
    # and away:9.
    game = base.video_game(games, maker)
    # One refusal: the sentence, then the line, and nothing after it. The line is whole and is one line.
    result = games.run("list", game, "--player", "home:44")
    assert (result.returncode, result.stdout) == (MISSING, ""), result
    sentence = "hstream-shifts list: the list imported-first holds no player home:44\n"
    assert result.stderr.endswith(sentence + "HSTREAM_SHIFTS refused=player-not-listed\n"), result.stderr
    assert [found.group(0) for found in LINE.finditer(result.stderr)] == [
        "HSTREAM_SHIFTS refused=player-not-listed\n"], result.stderr
    assert base.refusal("player-not-listed") == "HSTREAM_SHIFTS refused=player-not-listed\n"
    # A refusal that has no word says no line: a caller can only show its sentence.
    result = games.run("list", game, "--shifts", "imported-second")
    assert result.returncode == MISSING and "HSTREAM_SHIFTS" not in result.stderr and result.stderr.endswith(
        "hstream-shifts list: the game has no list imported-second\n"), result
    # A command line the tool does not take, a stop and a command that ends well say none either.
    for words, status in ((("list", game, "--player"), USAGE), (("list", game, "--follow-stdin"), STOPPED),
                          (("list", game), DONE)):
        result = games.run(*words)
        assert result.returncode == status and "HSTREAM_SHIFTS refused" not in result.stderr + result.stdout, result

    # `video` over several players goes on past a player it cannot cut: one line a player, with the player, in
    # the players' order and each directly after what is said of him on the standard error. The exit status is
    # the first finding's, whatever comes after it.
    missing = "hstream-shifts video: the list imported-first holds no player home:{}\n"
    for players, status, said in (
            (("home:99", "home:22", "home:98"), MISSING,
             missing.format(99) + base.refusal("player-not-listed", "home:99") +
             base.refusal("nothing-to-cut", "home:22") +
             missing.format(98) + base.refusal("player-not-listed", "home:98")),
            (("home:22", "home:99"), REFUSED,
             base.refusal("nothing-to-cut", "home:22") + missing.format(99) +
             base.refusal("player-not-listed", "home:99")),
            (("home:22",), REFUSED, base.refusal("nothing-to-cut", "home:22"))):
        result = games.run("video", game, *[word for player in players for word in ("--player", player)], "--dry-run")
        assert (result.returncode, result.stderr) == (status, said), (players, result)
        assert all(found.group(2) for found in LINE.finditer(result.stderr)), result.stderr
    # A player of a team who has nothing to cut is no finding: nobody named him, the command ends well and says
    # no line of him.
    result = games.run("video", game, "--team", "home", "--dry-run")
    assert result.returncode == DONE and result.stderr == "" and "home:22 has no shift to cut" in result.stdout, result


def no_room(games, maker):
    """A video that is larger than what the game's file system has free: refused before anything is cut."""
    game = base.video_game(games, maker)
    before = base.tree(game)
    # The file system answers that 1000 bytes are free; a video of this player is some 400 000.
    result = shimmed(games, "video", game, "--player", "home:17", "--player", "home:4", HSTREAM_FREE_BYTES=1000)
    assert result.returncode == REFUSED, result
    said = re.fullmatch(
        rf"hstream-shifts video: the video of home:17 is (\d+) bytes and {re.escape(str(game))} has 1000 free: "
        r"nothing is cut\n" + re.escape(base.refusal("no-room")), result.stderr)
    assert said and int(said.group(1)) > 1000, result.stderr
    # The command ends there: the room is the game's, not a player's, and the second player is not tried. No
    # video stands, staged or published: the game gained its video directory, empty, and private state.
    assert "home:4" not in result.stdout, result.stdout
    assert [name for name in base.tree(game) if name not in before and not name.startswith("_hockeymon")] == [
        "shifts"], base.tree(game)
    # With room the same command cuts both, under the same shim.
    result = shimmed(games, "video", game, "--player", "home:17", "--player", "home:4", HSTREAM_FREE_BYTES=1 << 40)
    assert result.returncode == DONE and result.stderr == "", result
    assert (game / "shifts" / base.video_name(17)).is_file() and (game / "shifts" / base.video_name(4)).is_file()


def changed_since_read(games, maker):
    """A document that another program saved between a command's read of it and its save: the command gives
    up, says so, and leaves what the other program wrote."""
    game = base.video_game(games, maker)
    shifts = game / "_hockeymon" / "shifts"
    assert games.run("correct", game, "--player", "home:17", "--drop", "1").returncode == DONE
    assert games.run("roster", game, "--set", "home=4,17").returncode == DONE
    for name, words, sentence in (
            ("corrections.json", ("correct", game, "--player", "home:4", "--drop", "1"),
             "hstream-shifts correct: Another editor saved these corrections. Reopen before saving.\n"),
            ("roster.json", ("roster", game, "--set", "away=9"),
             "hstream-shifts roster: Another editor saved this roster. Reopen before saving.\n")):
        path = shifts / name
        ours = path.read_text()
        # What the other program saves: the same document with one more line end, which is another document.
        theirs = games.file("saved-by-another-" + name, ours + "\n")
        # The shim puts it in the document's place just before the command's K-th open of the document. Before
        # the first, the command reads what the other program wrote and edits that; between the command's read
        # and its save, it finds another document than it read. Which open the save's look is depends on how
        # often the command reads the document before it: the first K that is refused is it.
        refused = None
        for at in range(1, 6):
            result = shimmed(games, *words, HSTREAM_REPLACED_FILE=path, HSTREAM_REPLACED_WITH=theirs,
                             HSTREAM_REPLACED_AT_OPEN=at)
            if result.returncode == TRY_LATER:
                refused = at
                assert result.stdout == "" and result.stderr.endswith(
                    sentence + base.refusal("changed-since-read")), result
                assert path.read_text() == theirs.read_text(), "what the other program saved stands"
                assert sorted(entry.name for entry in shifts.iterdir() if entry.name.startswith(name)) == [name]
                break
            assert result.returncode == DONE, (at, result)
            path.write_text(ours)
        assert refused is not None and refused > 1, (name, refused)
        path.write_text(ours)
    # Without another program in between, the same words are taken.
    assert shimmed(games, "roster", game, "--set", "away=9").returncode == DONE


def can_scan(games):
    """`scan --can-scan`: whether this build can scan at all. Returns the answer."""
    tool = games.tool
    program = tool.with_name("hstream-shifts-scan")
    yes = "this build can scan: it decodes an archive's pictures on the CPU\n"
    # Asked with no game, no baseline and no model: a configuration root that holds nothing, a home that holds
    # nothing, and no file named for the reader's model. A proxy that is not there would keep a fetch from
    # ending; nothing is fetched.
    empty = games.root / "can-scan-no-baseline"
    home = games.root / "can-scan-home"
    empty.mkdir()
    home.mkdir()
    environment = {name: value for name, value in games.environment(empty).items()
                   if name not in ("HSTREAM_SHIFT_READER_ONNX", "XDG_CACHE_HOME")}
    environment.update({"HOME": str(home), "https_proxy": "http://127.0.0.1:9", "HTTPS_PROXY": "http://127.0.0.1:9"})

    def ask(first, *words):
        began = time.monotonic()
        result = subprocess.run([str(first), *map(str, words)], env=environment, text=True, capture_output=True,
                                timeout=60, stdin=subprocess.DEVNULL, check=False)
        return result, time.monotonic() - began

    result, took = ask(tool, "scan", "--can-scan")
    if result.returncode == DONE:
        can = True
        assert (result.stdout, result.stderr) == (yes, ""), result
    else:
        # A build whose libavcodec decodes neither codec on the CPU, which is the Jetson's: the refusal a scan
        # of any archive ends with there, in its words, with the decoder's word. An x86-64 host's libavcodec
        # decodes both: an answer of no there is wrong.
        can = False
        assert platform.machine() != "x86_64" and (result.returncode, result.stdout) == (MISSING, ""), result
        sentence, word = result.stderr.splitlines()
        assert sentence.startswith("hstream-shifts scan: this build cannot decode an archive's pictures: ") and (
            sentence.endswith(". A scan reads published files: run it on a desktop that holds the game. import, "
                              "list and cut work here")), sentence
        assert word == base.refusal("no-decoder").rstrip(), word
    # It is fast: no model is loaded, nothing is fetched, no game is read. (It takes some 30 ms; the bound is
    # for a loaded board.)
    assert took < 20, took
    assert os.listdir(home) == [] and os.listdir(empty) == [], (os.listdir(home), os.listdir(empty))
    # The program by itself is the command, and the two switches every command takes change nothing.
    for first, words in ((program, ("--can-scan",)), (tool, ("scan", "--can-scan", "--no-wait")),
                         (tool, ("scan", "--no-wait", "--can-scan"))):
        again, _ = ask(first, *words)
        assert (again.returncode, again.stdout, again.stderr) == (
            result.returncode, result.stdout, result.stderr), (first, words, again)
    # The answer is the command's result: where it cannot be written, the command fails.
    if can:
        with open("/dev/full", "wb") as full:
            failed = subprocess.run([str(tool), "scan", "--can-scan"], stdout=full, stderr=subprocess.PIPE, text=True,
                                    stdin=subprocess.DEVNULL, env=environment, timeout=60, check=False)
        assert (failed.returncode, failed.stderr) == (
            FAILED, "hstream-shifts scan: cannot write the answer to the standard output: "
            f"{os.strerror(errno.ENOSPC)}\n"), failed
    # It goes alone: with a game or another option it is a command line the tool does not take.
    usage = base.usage_of(base.SCAN)
    assert usage.endswith("  hstream-shifts scan --can-scan [--no-wait] [--follow-stdin]\n"), usage
    game = games.new()
    for words in ((game, "--can-scan"), ("--can-scan", game), ("--can-scan", "--run", "3"),
                  ("--can-scan", "--restart"), ("--can-scan", "--can-scan")):
        refused, _ = ask(tool, "scan", *words)
        assert (refused.returncode, refused.stdout) == (USAGE, ""), (words, refused)
        alone_said = "hstream-shifts scan: --can-scan asks whether this build can scan at all: it goes alone\n"
        twice_said = "hstream-shifts scan: --can-scan is given twice\n"
        assert refused.stderr in (alone_said + usage, twice_said + usage), (words, refused.stderr)
    assert sorted(os.listdir(game)) == ["notes.txt"], os.listdir(game)
    # The tool without the program beside it cannot ask: the program is what is missing, by its word.
    alone = games.root / "can-scan-alone"
    alone.mkdir()
    shutil.copy2(tool, alone / tool.name)
    missing, _ = ask(alone / tool.name, "scan", "--can-scan")
    assert (missing.returncode, missing.stdout) == (MISSING, ""), missing
    assert missing.stderr == (f"hstream-shifts scan: {alone}/hstream-shifts-scan is not there: the scan is a program "
                              "of its own, which is built and installed beside hstream-shifts\n" +
                              base.refusal("no-helper")), missing.stderr
    return can


def without_time(text):
    """A list's text without the time of day it was made at."""
    return re.sub(r'"created_utc" : "[0-9TZ:-]+"', '"created_utc" : "<UTC>"', text)


def named_by_its_list(made):
    """`solve` and `roster --suggest` with --shifts NAME: the run whose list has the name, as `list` names a
    list."""
    games = made.games
    game = made.new_game()
    shifts = game / "_hockeymon" / "shifts"
    # A run's list is named shifts-N or shifts--LABEL-N, and its evidence has the same name: the name says
    # which evidence is solved, whether the list is there yet or not.
    result = games.run("solve", game, "--shifts", "shifts-3")
    solving.solved_lines(result, "shifts-3.evidence", shifts / "shifts-3.json")
    by_name = (shifts / "shifts-3.json").read_text()
    # It is the solve the run's number asks for: the list's bytes are the same but for the time of day.
    (shifts / "shifts-3.json").unlink()
    assert games.run("solve", game, "--run", "3").returncode == DONE
    assert without_time((shifts / "shifts-3.json").read_text()) == without_time(by_name)
    assert by_name != without_time(by_name), "a list states when it was made"

    # Two runs' evidence, of which two have one number: a name says which where a number cannot.
    shutil.copyfile(made.evidence, shifts / "shifts-5.evidence")
    shutil.copyfile(made.evidence, shifts / "shifts--night-5.evidence")
    result = games.run("solve", game)
    assert result.returncode == REFUSED and "has the evidence of more than one run" in result.stderr, result
    result = games.run("solve", game, "--run", "5")
    assert result.returncode == REFUSED and "more than one run of the number 5" in result.stderr, result
    result = games.run("solve", game, "--shifts", "shifts--night-5")
    solving.solved_lines(result, "shifts--night-5.evidence", shifts / "shifts--night-5.json")
    assert not (shifts / "shifts-5.json").exists()
    suggested = games.run("roster", game, "--suggest", "--shifts", "shifts--night-5")
    assert suggested.returncode == DONE and suggested.stderr == "" and suggested.stdout.startswith(
        "the numbers shifts--night-5.evidence shows again and again, on each of two sweater colours:\n"), suggested
    # The same text as the run's number gives where a number says which.
    by_number = games.run("roster", game, "--suggest", "--run", "3")
    by_name = games.run("roster", game, "--suggest", "--shifts", "shifts-3")
    assert by_number.returncode == DONE and (by_name.returncode, by_name.stdout, by_name.stderr) == (
        DONE, by_number.stdout, ""), by_name

    # What is refused, for both commands alike. A name that is no list's name is refused as `list` refuses it,
    # in the same words and with the same status.
    for name in ("three", "shifts-", "imported-", "shifts-3.json", "../shifts-3", "shifts-0"):
        listed = games.run("list", game, "--shifts", name)
        assert listed.returncode in (REFUSED, MISSING) and listed.stdout == "", (name, listed)
        said = listed.stderr[len("hstream-shifts list: "):]
        for command, words in (("solve", ("solve", game)), ("roster", ("roster", game, "--suggest"))):
            result = games.run(*words, "--shifts", name)
            if listed.returncode == REFUSED:
                assert (result.returncode, result.stdout, result.stderr) == (
                    REFUSED, "", f"hstream-shifts {command}: " + said), (name, command, result, listed.stderr)
            else:
                # A name that could be a list's and is no run's evidence here: no evidence, by its word.
                assert (result.returncode, result.stdout) == (MISSING, ""), (name, command, result)
                assert result.stderr == (
                    f"hstream-shifts {command}: {game} has no evidence {name}.evidence: `hstream-shifts scan` reads "
                    "a run's numbers into one\n" + base.refusal("no-evidence")), (name, command, result.stderr)
    # A run's name whose evidence the game does not hold, and the name of an import, which has no evidence.
    (shifts / "imported-first.evidence").write_text("no evidence of a run")
    for name in ("shifts-9", "shifts--night-9", "imported-first"):
        for command, words in (("solve", ("solve", game)), ("roster", ("roster", game, "--suggest"))):
            result = games.run(*words, "--shifts", name)
            assert (result.returncode, result.stdout) == (MISSING, ""), (name, command, result)
            assert result.stderr == (
                f"hstream-shifts {command}: {game} has no evidence {name}.evidence: `hstream-shifts scan` reads a "
                "run's numbers into one\n" + base.refusal("no-evidence")), (name, command, result.stderr)
    # One of the two, a name or a number; and the name goes with a game, as the number does.
    usage = base.usage_of(base.ROSTER)
    result = games.run("roster", game, "--suggest", "--shifts", "shifts-3", "--run", "3")
    assert (result.returncode, result.stdout, result.stderr) == (
        USAGE, "", "hstream-shifts roster: --shifts names a list and --run a run's: one of the two\n" + usage), result
    result = games.run("roster", game, "--shifts", "shifts-3")
    assert (result.returncode, result.stdout, result.stderr) == (
        USAGE, "", "hstream-shifts roster: --shifts goes with --suggest: it names the list of the run whose evidence "
        "is read\n" + usage), result


def suggestion_document(made):
    """`roster --suggest --json`: the suggestion as one document, which says what the prose says."""
    games = made.games
    usage = base.usage_of(base.ROSTER)
    # Ten minutes of the game, and a roster that lists home alone: the evidence shows away's numbers on the
    # other sweaters.
    game = made.new_game(away=None, evidence=made.long, archive=False)
    before = base.tree(game)
    result = games.run("roster", game, "--suggest", "--json")
    assert result.returncode == DONE and result.stderr == "", result
    document = json.loads(result.stdout)
    assert list(document) == ["version", "evidence", "found", "first_is", "sides", "texts", "numbers_read"], (
        list(document))
    assert (document["version"], document["evidence"], document["found"], document["first_is"]) == (
        1, "shifts-3.evidence", True, "home"), document
    # A side's text is what `roster --set SIDE=` takes, its numbers in their order. The side's rows are the
    # same numbers, the most sighted first: each a number's value with how often it was sighted and in how many
    # minutes of the game.
    assert document["texts"] == [solving.HOME, solving.AWAY], document["texts"]
    for side, text in zip(document["sides"], document["texts"]):
        assert ",".join(str(number) for number in sorted(row["number"] for row in side)) == text, (side, text)
        assert [row["sightings"] for row in side] == sorted((row["sightings"] for row in side), reverse=True), side
        assert all(list(row) == ["number", "sightings", "minutes"] for row in side), side
        assert all(isinstance(row[name], int) and row[name] > 0 for row in side for name in row), side
    # What the prose says of the same evidence: the same two texts, and the numbers read with their looks.
    prose = games.run("roster", game, "--suggest")
    assert prose.returncode == DONE, prose
    lines = prose.stdout.splitlines()
    assert lines[1] == "  on the sweaters of home, which the roster lists: " + document["texts"][0], lines
    assert lines[2] == "  on the other sweaters: " + document["texts"][1], lines
    assert f"  hstream-shifts roster {game} --set away={document['texts'][1]}" in lines, lines
    read = re.fullmatch(r"numbers read, with the looks that read each \((\d+) numbers?\): (.+)", lines[-1])
    assert read, lines[-1]
    assert [f"{row['text']}:{row['looks']}" for row in document["numbers_read"]] == read.group(2).split(" "), (
        document["numbers_read"], lines[-1])
    assert all(list(row) == ["text", "looks"] for row in document["numbers_read"]), document["numbers_read"]
    # A suggestion writes nothing, in either form.
    assert base.tree(game) == before, base.tree(game)
    # The document is what a roster is typed from: typed, a solve takes it.
    assert games.run("roster", game, "--set", "away=" + document["texts"][1]).returncode == DONE
    assert games.run("solve", game).returncode == DONE

    # Without a roster nothing says which side is which: `first_is` is empty, and both sides are suggested.
    game = made.new_game(home=None, away=None, evidence=made.long, archive=False)
    result = games.run("roster", game, "--suggest", "--json", "--run", "3")
    assert result.returncode == DONE and result.stderr == "", result
    document = json.loads(result.stdout)
    assert document["first_is"] == "" and sorted(document["texts"]) == sorted([solving.HOME, solving.AWAY]), document
    assert base.tree(game / "_hockeymon" / "shifts") == ["shifts-3.evidence"], "a suggestion writes nothing"
    # More numbers than the prose's summary names: the document holds every one.
    many = made.new_game(home=None, away=None, evidence=made.many, archive=False)
    document = json.loads(games.run("roster", many, "--suggest", "--json").stdout)
    summary = games.run("roster", many, "--suggest").stdout.splitlines()[-1]
    named = re.fullmatch(r"numbers read, with the looks that read each \((\d+) numbers, the (\d+) read most\): "
                         r"(.+)", summary)
    assert named and len(document["numbers_read"]) == int(named.group(1)) > int(named.group(2)) == len(
        named.group(3).split(" ")), (summary, len(document["numbers_read"]))
    assert [f"{row['text']}:{row['looks']}" for row in document["numbers_read"]][:int(named.group(2))] == (
        named.group(3).split(" ")), summary
    # Four minutes of the game show no number often enough: the two sides are there and hold nothing.
    short = made.new_game(away=None)
    document = json.loads(games.run("roster", short, "--suggest", "--json").stdout)
    assert (document["found"], document["sides"], document["texts"]) == (True, [[], []], ["", ""]), document

    # The document is the command's result: it fails where it cannot be written whole, it is stopped before it
    # is printed, and a refusal prints no part of it.
    with open("/dev/full", "wb") as full:
        failed = subprocess.run([str(games.tool), "roster", str(game), "--suggest", "--json"], stdout=full, text=True,
                                stderr=subprocess.PIPE, stdin=subprocess.DEVNULL, env=games.environment(None),
                                timeout=60, check=False)
    assert (failed.returncode, failed.stderr) == (
        FAILED, "hstream-shifts roster: cannot write the suggestion to the standard output: "
        f"{os.strerror(errno.ENOSPC)}\n"), failed
    result = games.run("roster", game, "--suggest", "--json", "--follow-stdin")
    assert (result.returncode, result.stdout, result.stderr) == (
        STOPPED, "", "hstream-shifts roster: stopped before the suggestion was printed to its end\n"), result
    bare = games.new()
    result = games.run("roster", bare, "--suggest", "--json")
    assert (result.returncode, result.stdout) == (MISSING, ""), result
    assert result.stderr == (f"hstream-shifts roster: {bare} has no evidence: `hstream-shifts scan` reads a run's "
                             "numbers into one\n" + base.refusal("no-evidence")), result.stderr
    clash = made.new_game(home="7,07,11", evidence=made.long, archive=False)
    result = games.run("roster", clash, "--suggest", "--json")
    assert (result.returncode, result.stdout) == (REFUSED, "") and result.stderr.endswith(
        "Mark one of them as not dressed, or take it out\n" + base.refusal("roster-numbers-clash")), result
    # --json is the suggestion's form: without --suggest it is a command line the tool does not take.
    for words in (("--json",), ("--show", "--json"), ("--set", "home=4", "--json")):
        result = games.run("roster", game, *words)
        assert (result.returncode, result.stdout, result.stderr) == (
            USAGE, "", "hstream-shifts roster: --json goes with --suggest: it prints the suggestion as a document for "
            "a program\n" + usage), (words, result)


def whether_a_list_is_old(made):
    """`list`: of another solver, of other settings, of another scanner, and, asked for, of other evidence."""
    games = made.games
    game = made.new_game()
    shifts = game / "_hockeymon" / "shifts"
    assert games.run("solve", game).returncode == DONE
    listed = shifts / "shifts-3.json"

    def made_with(*more, config=None):
        result = games.run("list", game, "--json", *more, config=config)
        assert result.returncode == DONE and result.stderr == "", result
        document = json.loads(result.stdout)
        assert list(document)[-1] == "made_with" and list(document["made_with"]) == [
            "solver", "settings", "scanner", "evidence"], list(document)
        return " ".join(document["made_with"].values())

    def checks(*more, config=None):
        """The sentences `list` says among what to check."""
        result = games.run("list", game, *more, config=config)
        assert result.returncode == DONE and result.stderr == "", result
        lines = result.stdout.splitlines()
        return [line[2:] for line in lines[lines.index(
            next(line for line in lines if line.startswith("to check (")))+1:]] if any(
                line.startswith("to check (") for line in lines) else []

    another_solver = "this list was solved by another version of the solver than this one: solved now, it may differ"
    other_settings = "the solver's settings changed since this list was solved with them"
    another_scanner = ("this list's evidence was read by another version of the scan than this one: scanned now, it "
                       "may differ")
    other_evidence = "the game's evidence is not the one this list was solved from: it was scanned anew since"
    sentences = (another_solver, other_settings, another_scanner, other_evidence)

    def said(*more, config=None):
        return [line for line in checks(*more, config=config) if line in sentences]

    # A list that was solved now, by this build, with this baseline, from the evidence the game holds: it is
    # not old, and nothing is said of it. The three that cost nothing are answered always; the evidence is
    # read only where the command asks.
    plain = games.run("list", game).stdout
    assert made_with() == "same same same not-asked" and said() == [], (made_with(), said())
    assert made_with("--check-evidence") == "same same same same" and said("--check-evidence") == []
    assert games.run("list", game, "--check-evidence").stdout == plain

    # Other settings: a key of the baseline's solver section has another value now.
    changed = made.baseline((("shifts", "solver", "paths", "min_shift_s"), "4"))
    assert made_with(config=changed) == "same other same not-asked", made_with(config=changed)
    assert said(config=changed) == [other_settings], checks(config=changed)
    # A baseline whose solver section does not read says nothing of the settings: `list` shows the list, as it
    # did before it asked, and `solve` is the command that refuses such a baseline.
    for broken in (games.config(base.shift_baseline()),
                   made.baseline((("shifts", "solver", "paths", "min_shift_s"), "soon"))):
        assert made_with(config=broken) == "same unknown same not-asked", made_with(config=broken)
        assert said(config=broken) == []
    assert games.run("solve", game, config=made.baseline(
        (("shifts", "solver", "paths", "min_shift_s"), "soon"))).returncode == CONFIGURATION

    # Other evidence: the run was scanned anew, and the game's evidence has other bytes than the list records.
    kept = (shifts / "shifts-3.evidence").read_bytes()
    shutil.copyfile(made.long, shifts / "shifts-3.evidence")
    assert made_with() == "same same same not-asked" and said() == []
    assert made_with("--check-evidence") == "same same same other"
    assert said("--check-evidence") == [other_evidence], checks("--check-evidence")
    # The evidence is gone: there is nothing to hold the list to, which is not "old".
    (shifts / "shifts-3.evidence").unlink()
    assert made_with("--check-evidence") == "same same same unknown" and said("--check-evidence") == []
    (shifts / "shifts-3.evidence").write_bytes(kept)
    assert made_with("--check-evidence") == "same same same same"

    # Another solver and another scanner: what the list records of its making is not this build's.
    document = json.loads(listed.read_text())
    assert document["source"]["generator"]["revision"] == "solve-1" and document["source"]["generator"][
        "scanner"] == 1, document["source"]["generator"]
    document["source"]["generator"]["revision"] = "solve-0"
    listed.write_text(json.dumps(document))
    assert made_with() == "other same same not-asked" and said() == [another_solver], (made_with(), checks())
    document["source"]["generator"]["revision"] = "solve-1"
    document["source"]["generator"]["scanner"] = 2
    listed.write_text(json.dumps(document))
    assert made_with() == "same same other not-asked" and said() == [another_scanner], (made_with(), checks())
    # All at once, in this order among what to check.
    document["source"]["generator"]["revision"] = "solve-0"
    listed.write_text(json.dumps(document))
    shutil.copyfile(made.long, shifts / "shifts-3.evidence")
    assert made_with("--check-evidence", config=changed) == "other other other other"
    assert said("--check-evidence", config=changed) == list(sentences), checks("--check-evidence", config=changed)
    # A list that records too little answers unknown, which is not "old": one without what made it, and an
    # import, which no solver made.
    del document["source"]["generator"]
    listed.write_text(json.dumps(document))
    assert made_with("--check-evidence") == "unknown unknown unknown other" and said() == []
    del document["source"]["evidence"]
    listed.write_text(json.dumps(document))
    assert made_with("--check-evidence") == "unknown unknown unknown unknown" and said("--check-evidence") == []
    assert games.run("import", game, "--name", "first", games.table, "--format", "table", "--clock",
                     "game").returncode == DONE
    result = games.run("list", game, "--json", "--shifts", "imported-first", "--check-evidence")
    assert result.returncode == DONE and json.loads(result.stdout)["made_with"] == {
        "solver": "unknown", "settings": "unknown", "scanner": "unknown", "evidence": "unknown"}, result

    # The evidence is held against the whole list: --check-evidence goes with neither a player nor a review.
    usage = base.usage_of(base.LIST)
    for words in (("--player", "home:11"), ("--review", "3"), ("--format", "times", "--player", "home:11")):
        result = games.run("list", game, "--check-evidence", *words)
        assert (result.returncode, result.stdout, result.stderr) == (
            USAGE, "", "hstream-shifts list: --check-evidence holds the whole list to the game's evidence: it goes "
            "with neither --player nor --review\n" + usage), (words, result)


def a_scan_answers_the_same(games, maker, table, can):
    """What `scan --can-scan` said is what a scan of a run does: a build that says yes decodes the run's
    pictures as far as it is asked to, and one that says no refuses every archive for the decoder."""
    scans = base.Scans(games, maker, table)
    # The tool test's own case of a run whose archive holds no pictures: it says whether this build decodes
    # pictures at all, and holds what a scan says and leaves either way.
    decodes = bool(base.scan_no_pictures(scans))
    assert decodes == can, f"`scan --can-scan` answered {can} and a scan {'decodes' if decodes else 'refuses'}"


def main(tool, maker, baseline, schema, table, cases_script, document):
    # A tool that went wrong could write without end: no file here is larger than a few megabytes.
    resource.setrlimit(resource.RLIMIT_FSIZE, (1 << 26, 1 << 26))
    every_word_has_a_case(document)
    spec = importlib.util.spec_from_file_location("solver_cases", cases_script)
    cases = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(cases)
    with tempfile.TemporaryDirectory(dir=os.environ.get("TEST_TMPDIR")) as directory:
        games = base.Games(tool, Path(directory), baseline, schema)
        refusal_lines(games, maker)
        no_room(games, maker)
        changed_since_read(games, maker)
        can = can_scan(games)
        if not can:
            print("this build decodes no picture in software: `scan --can-scan` answered no, with the decoder's word")
        a_scan_answers_the_same(games, maker, table, can)
        made = solving.Solves(games, maker, cases)
        named_by_its_list(made)
        suggestion_document(made)
        whether_a_list_is_old(made)


if __name__ == "__main__":
    # A failed expectation ends the test with a status, not the interpreter with an exception.
    try:
        main(*(Path(argument).resolve() for argument in sys.argv[1:8]))
    except Exception:  # pylint: disable=broad-except
        traceback.print_exc()
        sys.exit(1)
