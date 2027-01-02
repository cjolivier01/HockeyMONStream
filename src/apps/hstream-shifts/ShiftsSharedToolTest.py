#!/usr/bin/env python3
"""Runs the built hstream-shifts in two places where a command asks the shift library for what it shares with
other programs.

`video --own`: the own team is the roster's dressed skaters of the side the roster calls the owner's, in the
roster's order. What the command refuses of a roster, in its three sentences; what it would cut and what it cuts
for the team; and that a player the list holds and the roster does not dress gets no video. ShiftsToolTest.py
starts `video --own` past its words as well: its case `own_team`, which shifts_correct_tool_test runs.

`roster` on a game whose admission is busy: it asks again for the baseline's poll interval, gives up with that
interval in its sentence and leaves the roster as it was; let go inside the interval, it goes on. No other test
of the tool starts `roster` on a busy admission.

The games and their helpers are those of ShiftsToolTest.py. Every game, player and number is made up.
"""

import fcntl
import os
from pathlib import Path
import resource
import sys
import tempfile
import time
import traceback

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import ShiftsToolTest as base  # noqa: E402  pylint: disable=wrong-import-position

DONE, FAILED, USAGE, REFUSED, MISSING, TRY_LATER, CONFIGURATION, STOPPED = 0, 1, 64, 65, 69, 75, 78, 130


def own_team(games, maker):
    """`video --own`: whose videos are cut, and what is refused of a roster."""
    # The list: home:17 with three shifts of which one is uncertain, home:4, home:22 and away:9 with one each.
    game = base.video_game(games, maker)
    shifts = game / "shifts"

    def video(*more):
        result = games.run("video", game, "--own", *more)
        said, progress = base.said_and_progress(result.stdout)
        return result.returncode, said, result.stderr, [player for player, _, _ in progress]

    def roster(*words):
        return games.run("roster", game, *words).returncode

    # A game without a roster: nobody says who the own team is.
    assert video() == (
        MISSING, base.INTRODUCED,
        "hstream-shifts video: the game has no roster, which says whose videos --own cuts: `hstream-shifts roster "
        "GAME --set SIDE=LIST --own SIDE` types one\n", []), video()
    # A roster that names no side as the owner's.
    assert roster("--set", "home=17,4,22") == DONE
    assert video() == (
        MISSING, base.INTRODUCED,
        "hstream-shifts video: the game's roster does not say which side is the owner's: `hstream-shifts roster "
        "GAME --own SIDE` does\n", []), video()
    # An own side of which nobody is dressed but a goalie.
    assert roster("--set", "home=x17,g31", "--own", "home") == DONE
    assert video() == (
        MISSING, base.INTRODUCED,
        "hstream-shifts video: the game's roster lists no dressed skater of its own side, home\n", []), video()
    assert not shifts.exists(), "a refused video leaves no video directory"

    # The own team: the roster's dressed skaters of its own side, in the roster's order. home:22 has a shift in
    # the list and is not dressed, the goalie has no video, and the other side is not the owner's.
    assert roster("--set", "home=17,4,x22,g31", "--set", "away=9", "--own", "home") == DONE
    status, said, errors, _ = video("--dry-run")
    assert status == DONE and errors == "", (status, errors)
    would = [line.split(": would write ")[0] for line in said.splitlines() if ": would write " in line]
    assert would == ["home:17", "home:4"], said
    assert "home:22" not in said and "away:9" not in said and "home:31" not in said, said
    assert not shifts.exists(), "a dry run writes nothing"
    status, said, errors, copied = video()
    assert status == DONE and errors == "", (status, errors)
    assert copied == ["home:17", "home:4"], copied
    assert said == (
        base.INTRODUCED + "home:17: 2 of 3 shifts: 1 left out as uncertain\n"
        f"home:17: wrote {shifts / base.video_name(17)}: 00:00:30.000 of video in 2 ranges, 405260 bytes"
        + base.EARLY + "\nhome:4: 1 of 1 shift\n"
        f"home:4: wrote {shifts / base.video_name(4)}: 00:00:26.000 of video in 1 range, 351073 bytes"
        + base.EARLY + "\n2 videos written, 0 current, 0 players with nothing to cut\n"), said
    sidecar = ".hstream-shift-video.json"
    assert sorted(os.listdir(shifts)) == sorted(
        [base.video_name(17), base.video_name(17) + sidecar, base.video_name(4), base.video_name(4) + sidecar])
    # Asked again, each is current.
    status, said, errors, copied = video()
    assert (status, errors, copied) == (DONE, "", []) and said.endswith(
        "0 videos written, 2 current, 0 players with nothing to cut\n"), said

    # The other side as the owner's: its one dressed skater.
    assert roster("--own", "away") == DONE
    status, said, errors, copied = video()
    assert (status, errors, copied) == (DONE, "", ["away:9"]), (status, errors, copied)
    assert said == (
        base.INTRODUCED + "away:9: 1 of 1 shift\n"
        f"away:9: wrote {shifts / 'game-a-shifts-away-9-program_4k-3-v1.mp4'}: 00:00:53.000 of video in 1 range, "
        "714695 bytes" + base.EARLY + "\n"), said


def roster_and_a_busy_admission(games):
    """`roster` where something holds the game's admission, as a save of its settings does for a moment."""
    game = games.new()
    path = game / "_hockeymon" / "shifts" / "roster.json"
    assert games.run("roster", game, "--set", "home=4,17").returncode == DONE
    before = path.read_text()
    # The holder makes the admission's file where the game has none yet, as the first claim of a game does.
    admission = os.open(game / "_hockeymon" / ".game-operation.lock", os.O_RDWR | os.O_CREAT, 0o600)
    fcntl.flock(admission, fcntl.LOCK_EX)
    # It asks again for the baseline's poll interval, then gives up and says for how long it asked.
    began = time.monotonic()
    quick = games.config("workflow: {poll_interval_ms: 300}\n")
    result = games.run("roster", game, "--set", "away=9,12", config=quick)
    took = time.monotonic() - began
    assert result.returncode == TRY_LATER and result.stdout == "", result
    assert result.stderr == ("hstream-shifts roster: the game's admission stayed busy for 300 ms: something is "
                             "changing the game's settings. Try again\n"), result.stderr
    assert 0.3 <= took < 30, took
    assert path.read_text() == before, "a roster edit that gave up writes nothing"
    # Let go inside that time, the edit goes on.
    waiting = games.start("roster", game, "--set", "away=9,12",
                          config=games.config("workflow: {poll_interval_ms: 30000}\n"))
    time.sleep(0.5)
    assert waiting.poll() is None, "a roster edit must ask a busy admission again"
    os.close(admission)
    out, errors = waiting.communicate(timeout=60)
    assert waiting.returncode == DONE and errors == "", (waiting.returncode, errors)
    assert out == f"saved the roster as revision 2: {path}\n", out


def main(tool, maker, baseline, schema):
    # A tool that went wrong could write without end: no file here is larger than a few megabytes.
    resource.setrlimit(resource.RLIMIT_FSIZE, (1 << 26, 1 << 26))
    with tempfile.TemporaryDirectory(dir=os.environ.get("TEST_TMPDIR")) as directory:
        games = base.Games(tool, Path(directory), baseline, schema)
        own_team(games, maker)
        roster_and_a_busy_admission(games)


if __name__ == "__main__":
    # A failed expectation ends the test with a status, not the interpreter with an exception.
    try:
        main(*(Path(argument).resolve() for argument in sys.argv[1:5]))
    except Exception:  # pylint: disable=broad-except
        traceback.print_exc()
        sys.exit(1)
