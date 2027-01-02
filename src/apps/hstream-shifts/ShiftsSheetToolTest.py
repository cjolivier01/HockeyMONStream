#!/usr/bin/env python3
"""Runs the built hstream-shifts where a sheet and the league's rows are concerned.

`sheet` on the made-up game of ShiftsToolTest.py (a minute of archive written by hand, a list imported from a table
whose times lie between two seconds): the file it writes under the game's `shifts/`, byte for byte, its name and
the next, where `--out` may and may not point, what it refuses and each exit status it can give.

`correct --sheet`: a sheet that comes back as it was written, and as a spreadsheet program saves it, gives no
statement; a sheet a person changed is shown as the statements it gives and appends nothing without `--apply`;
with `--apply` the statements are one action, which one `--undo` takes back, after which `list` prints its first
bytes again. A sheet is refused once the corrections or the list it was written for have moved, and a row that
cannot be read is refused by its line, and by its column where one cell is at fault, and changes nothing.

`import --format rows`: a file of shift rows as another repository's tool writes it
(HockeyMONWeb `scripts/parse_stats_inputs.py`, `_write_shift_rows_csv`), typed here from one that function wrote
for made-up players called Skater A to Skater E. What is kept, counted and left out, what the roster says of a
number, and that no name and no key of the file is in anything the game then holds or the command says.

`roster --known-as`: what a scoresheet or an analyst's table calls a player, said, shown and taken away.

Every game, player and number is made up.
"""

import errno
import hashlib
import json
import os
from pathlib import Path
import resource
import signal
import stat
import subprocess
import sys
import tempfile
import traceback
import types

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import ShiftsToolTest as base  # noqa: E402  pylint: disable=wrong-import-position

DONE, FAILED, USAGE, REFUSED, MISSING, TRY_LATER, CONFIGURATION, STOPPED = 0, 1, 64, 65, 69, 75, 78, 130
ARCHIVE = base.ARCHIVE

# The game's list: positions in the archive, which begins five minutes into the game. Five of the bounds lie
# between two seconds, and one number begins with a zero.
TABLE = ("side,number,start,end,confidence\n"
         "home,17,10.5,25.25,0.9\n"
         "home,17,40,45.75,0.4\n"
         "home,07,12.2,30,\n"
         "home,22,20,28.4,0.2\n"
         "away,9,5,50.001,\n"
         "away,u1,31.5,36,\n")
# Its sheet: the list's players in the list's order, a start as the second it lies in, an end as the second that
# holds it.
COLUMNS = "id,side,number,start,end,at,shift,period,state\n"
ROWS = ("1,home,07,12,30,0:00:12,1,,imported\n"
        "2,home,17,10,26,0:00:10,1,,imported\n"
        "3,home,17,40,46,0:00:40,2,,imported\n"
        "4,home,22,20,29,0:00:20,1,,imported\n"
        "5,away,9,5,51,0:00:05,1,,imported\n"
        "6,away,u1,31,36,0:00:31,1,,imported\n")
SHEET_NAME = "game-a-sheet-imported-first-v%d.csv"
WROTE = ("wrote %s: 6 shifts of 5 players in the list imported-first, of a game without corrections\n"
         f"its times are whole seconds of {ARCHIVE}, which begins at 00:05:00.000 of the game (sidecar)\n")
SHEET = "sheet GAME [--shifts NAME | --run N] [--route KIND | --archive FILE] [--out FILE] [--game-id ID]"
NOTHING = "the list imported-first says that already: nothing is written\n"
AS_WRITTEN = ("sheet %s of the list imported-first, positions in " + ARCHIVE +
              ": 6 rows, 6 as written, 0 moved, 0 given away, 0 added; 0 removed\n0 statements\n")


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def rows_hash(rows, start_ms=300000, length_ms=60000):
    """What a sheet's first line states of its rows: the hash of where its archive begins and how long it is, and
    of each row's five cells that are read back."""
    text = f"hstream-shift-sheet-rows-v1\nstart_ms={start_ms}\nlength_ms={length_ms}\n"
    text += "".join(",".join(row.split(",")[:5]) + "\n" for row in rows.splitlines())
    return sha256(text.encode())


def first_line(game, revision=0, rows=ROWS):
    listed = (game / "_hockeymon" / "shifts" / "imported-first.json").read_bytes()
    return (f"hstream-shift-sheet-v1,list=imported-first,list_sha256={sha256(listed)},corrections={revision},"
            f"archive={ARCHIVE},start_ms=300000,length_ms=60000,rows={rows_hash(rows)}\n")


def sheet_game(games, maker):
    return base.video_game(games, maker, TABLE)


ADMISSION = "_hockeymon/.game-operation.lock"


def state(game):
    """Every file of a game with its bytes' hash, but the archive and the empty file a look at the game's owner
    is locked through: what a command that writes nothing leaves."""
    return {str(path.relative_to(game)): sha256(path.read_bytes()) for path in sorted(game.rglob("*"))
            if path.is_file() and path.name != ARCHIVE and str(path.relative_to(game)) != ADMISSION}


def sheets(games, maker):
    """`sheet`: the file, its name, where it goes, and what the command says."""
    game = sheet_game(games, maker)
    held, before = state(game), base.tree(game)
    result = games.run("sheet", game)
    written = game / "shifts" / (SHEET_NAME % 1)
    assert (result.returncode, result.stdout, result.stderr) == (DONE, WROTE % written, ""), result
    assert written.read_text() == first_line(game) + COLUMNS + ROWS, written.read_text()
    # It is a file like any this user makes, for a spreadsheet program to open and save.
    mask = os.umask(0)
    os.umask(mask)
    assert stat.S_IMODE(written.stat().st_mode) == 0o666 & ~mask, oct(written.stat().st_mode)
    # The game's root gained its `shifts` directory and no file; nothing of its state changed, and the inventory
    # lists no sheet: a sheet is no document of the game.
    assert sorted(os.listdir(game)) == sorted(["_hockeymon", "notes.txt", "shifts", ARCHIVE,
                                               ARCHIVE + ".hstream-archive.json"]), os.listdir(game)
    assert os.listdir(game / "shifts") == [SHEET_NAME % 1]
    # Of the game's state the look at its owner made the file it is locked through, as a video's does: it is empty.
    assert base.tree(game) == sorted(before + [ADMISSION, "shifts", f"shifts/{written.name}"]), base.tree(game)
    assert (game / ADMISSION).read_bytes() == b""
    assert {name: digest for name, digest in state(game).items() if not name.startswith("shifts/")} == held
    assert not [row for row in base.inventory(game) if "sheet" in row[0]], base.inventory(game)
    # A second sheet is the next version with the same bytes, and a sheet never takes a name that is taken:
    # whatever has a version under that name counts, as for a player's videos.
    result = games.run("sheet", game)
    assert (result.returncode, result.stdout) == (DONE, WROTE % (game / "shifts" / (SHEET_NAME % 2))), result
    assert (game / "shifts" / (SHEET_NAME % 2)).read_bytes() == written.read_bytes()
    (game / "shifts" / "game-a-sheet-imported-first-v7.ods").write_text("a spreadsheet's own file")
    (game / "shifts" / "game-a-sheet-imported-firstly-v30.csv").write_text("of another name")
    result = games.run("sheet", game, "--shifts", "imported-first")
    assert (result.returncode, result.stdout) == (DONE, WROTE % (game / "shifts" / (SHEET_NAME % 8))), result
    # The name is the game directory's own, as a video's is: for a directory named with a slash after it, and
    # for one reached by a point, whose id the command is told and which is asked where it leads.
    result = games.run("sheet", str(game) + "/")
    assert (result.returncode, result.stdout) == (DONE, WROTE % (game / "shifts" / (SHEET_NAME % 9))), result
    result = subprocess.run([str(games.tool), "sheet", ".", "--game-id", "an-id-of-its-own"], cwd=game, text=True,
                            env=games.environment(None), capture_output=True, stdin=subprocess.DEVNULL, timeout=60,
                            check=False)
    assert (result.returncode, result.stdout) == (DONE, WROTE % ("./shifts/" + SHEET_NAME % 10)), result
    assert (game / "shifts" / (SHEET_NAME % 10)).read_bytes() == written.read_bytes()

    # --out: a file anywhere but directly in the game directory and under the game's state. It is not replaced.
    out = games.root / "a-sheet-of-mine.csv"
    result = games.run("sheet", game, "--out", out)
    assert (result.returncode, result.stdout, result.stderr) == (DONE, WROTE % out, ""), result
    assert out.read_bytes() == written.read_bytes()
    result = games.run("sheet", game, "--out", out)
    assert (result.returncode, result.stdout) == (REFUSED, ""), result
    assert result.stderr == f"hstream-shifts sheet: {out} exists, and sheet does not replace a file\n", result.stderr
    # A name alone is a file of the directory the command runs in, which is held to the same two places.
    for where, status in ((games.root, DONE), (game, REFUSED), (game / "_hockeymon", REFUSED), (game / "shifts", DONE)):
        result = subprocess.run([str(games.tool), "sheet", str(game), "--out", "a-name-alone.csv"], cwd=where,
                                env=games.environment(None), text=True, capture_output=True,
                                stdin=subprocess.DEVNULL, timeout=60, check=False)
        assert result.returncode == status, (where, result)
        assert (where / "a-name-alone.csv").exists() == (status == DONE), where
    inside = game / "shifts" / "mine.csv"
    assert games.run("sheet", game, "--out", inside).returncode == DONE and inside.read_bytes() == out.read_bytes()
    (game / "stats").mkdir()
    assert games.run("sheet", game, "--out", game / "stats" / "mine.csv").returncode == DONE
    before = state(game)
    root = (" lies directly in the game directory, where a .csv is taken for one of the game's results: a sheet goes "
            f"under {game}/shifts, which is where it is written without --out, or outside the game\n")
    private = (" lies in the game's private state, which holds what the game keeps: a sheet goes under "
               f"{game}/shifts or outside the game\n")
    for place, said in ((game / "mine.csv", root), (game / "shifts" / ".." / "mine.csv", root),
                        (game / "_hockeymon" / "mine.csv", private),
                        (game / "_hockeymon" / "shifts" / "mine.csv", private),
                        (game / "_hockeymon" / "shifts" / "work" / "mine.csv", private)):
        result = games.run("sheet", game, "--out", place)
        assert (result.returncode, result.stdout) == (REFUSED, ""), (place, result)
        assert result.stderr == f"hstream-shifts sheet: {place}" + said, (place, result.stderr)
    absent = games.root / "no-such-directory" / "mine.csv"
    result = games.run("sheet", game, "--out", absent)
    assert (result.returncode, result.stdout) == (MISSING, ""), result
    assert result.stderr == (f"hstream-shifts sheet: {absent} cannot be written: {absent.parent} is not a "
                             "directory\n"), result.stderr
    # A directory that takes no file: the sheet cannot be written, and what the system said is said.
    closed = games.root / "a-directory-that-takes-no-file"
    closed.mkdir()
    os.chmod(closed, 0o555)
    result = games.run("sheet", game, "--out", closed / "mine.csv")
    os.chmod(closed, 0o755)
    assert (result.returncode, result.stdout) == (FAILED, ""), result
    assert result.stderr.startswith(f"hstream-shifts sheet: cannot write {closed}/mine.csv: ") and (
        result.stderr.endswith(f": {os.strerror(errno.EACCES)}\n")), result.stderr
    assert os.listdir(closed) == []
    assert state(game) == before

    # What is not there: a game, a list, an archive of the kind or of the name.
    for arguments, said in (
            ((games.root / "no-such-game",), f"{games.root}/no-such-game is not a game directory"),
            ((games.new(),), "the game has no shift list"),
            ((game, "--shifts", "imported-other"), "the game has no list imported-other"),
            ((game, "--run", "3"), None),
            ((game, "--route", "stitched"),
             "the run of the list imported-first has no stitched archive in the game directory"),
            ((game, "--archive", "another.mp4"), "another.mp4 is not in the game directory")):
        result = games.run("sheet", *arguments)
        assert (result.returncode, result.stdout) == (MISSING, ""), (arguments, result)
        assert said is None or result.stderr == f"hstream-shifts sheet: {said}\n", (arguments, result.stderr)
    assert state(game) == before

    # Another kind of archive of the list's run, by its kind, and by the order of the baseline's routes: the
    # sheet's times are positions in it, and its first line names it.
    stitched = "game-a-stitched_output-with-audio-3.mp4"
    (game / stitched).write_bytes((game / ARCHIVE).read_bytes())
    of_stitched = WROTE.replace(ARCHIVE, stitched)
    result = games.run("sheet", game, "--route", "stitched", "--out", games.root / "stitched.csv")
    assert (result.returncode, result.stdout) == (DONE, of_stitched % (games.root / "stitched.csv")), result
    assert (games.root / "stitched.csv").read_text() == (
        first_line(game).replace(ARCHIVE, stitched) + COLUMNS + ROWS), (games.root / "stitched.csv").read_text()
    routes = games.config(base.shift_baseline(changed=(("video", "routes"), "[stitched, program_4k]")))
    result = games.run("sheet", game, "--out", games.root / "by-routes.csv", config=routes)
    assert (result.returncode, result.stdout) == (DONE, of_stitched % (games.root / "by-routes.csv")), result
    result = games.run("sheet", game, "--archive", stitched, "--out", games.root / "by-name.csv")
    assert (result.returncode, result.stdout) == (DONE, of_stitched % (games.root / "by-name.csv")), result
    (game / stitched).unlink()
    # An archive whose name is not UTF-8 is an archive a video is cut from, and none a sheet can name: its
    # first line is text a spreadsheet has to keep.
    odd = b"game-a-stitched_\xe9_output-with-audio-3.mp4"
    directory = os.fsencode(game)
    for suffix in (b"", b".hstream-archive.json"):
        copy = Path(os.fsdecode(directory + b"/" + odd + suffix))
        copy.write_bytes((game / (ARCHIVE + suffix.decode())).read_bytes())
    result = subprocess.run([os.fsencode(games.tool), b"sheet", directory, b"--archive", odd, b"--out",
                             os.fsencode(games.root / "of-an-odd-name.csv")], env=games.environment(None),
                            capture_output=True, stdin=subprocess.DEVNULL, timeout=60, check=False)
    assert (result.returncode, result.stdout) == (REFUSED, b""), result
    assert result.stderr.endswith(b"hstream-shifts sheet: a sheet names its archive by the archive's file name, in "
                                  b"UTF-8\n"), result.stderr
    assert not (games.root / "of-an-odd-name.csv").exists()
    for suffix in (b"", b".hstream-archive.json"):
        os.unlink(directory + b"/" + odd + suffix)
    assert state(game) == before

    # What the command prints is how a person learns the sheet's name: where that cannot be written the
    # command fails, and says that the sheet is written. A stop before the sheet is written writes none.
    with open("/dev/full", "wb") as full:
        result = subprocess.run([str(games.tool), "sheet", str(game)], env=games.environment(None), stdout=full,
                                stderr=subprocess.PIPE, stdin=subprocess.DEVNULL, timeout=60, check=False)
    assert result.returncode == FAILED, result
    assert result.stderr.decode() == (f"hstream-shifts sheet: {game}/shifts/{SHEET_NAME % 11} is written; cannot "
                                      "write what it holds to the standard output: "
                                      f"{os.strerror(errno.ENOSPC)}\n"), result.stderr
    assert (game / "shifts" / (SHEET_NAME % 11)).read_bytes() == written.read_bytes()
    result = games.run("sheet", game, "--follow-stdin")
    assert (result.returncode, result.stdout, result.stderr) == (
        STOPPED, "", "hstream-shifts sheet: stopped; no sheet was written\n"), result
    assert not (game / "shifts" / (SHEET_NAME % 12)).exists()
    # A sheet that has its name where the flush of its directory then fails: the command says that the sheet is
    # whole and has its name, and fails. The file is the sheet, and nothing takes it back.
    unflushed = base.slow(types.SimpleNamespace(directory=game / "shifts"), directory_error=errno.EIO)
    unflushed["HM_CONFIG_ROOT"] = games.environment(None)["HM_CONFIG_ROOT"]
    result = subprocess.run([str(games.tool), "sheet", str(game)], env=unflushed, text=True, capture_output=True,
                            stdin=subprocess.DEVNULL, timeout=60, check=False)
    named = game / "shifts" / (SHEET_NAME % 12)
    assert (result.returncode, result.stdout) == (FAILED, ""), result
    assert result.stderr == (
        f"hstream-shifts sheet: {named} holds the whole sheet and has its name, but a step after that failed: "
        "Program output is published but directory flush failed: Input/output error. The file is left as it is\n"), (
            result.stderr)
    assert named.read_bytes() == written.read_bytes()
    # In a game that has no `shifts` yet, a stopped sheet makes none.
    fresh = sheet_game(games, maker)
    before_stop = base.tree(fresh)
    assert games.run("sheet", fresh, "--follow-stdin").returncode == STOPPED
    assert base.tree(fresh) == before_stop, base.tree(fresh)
    # A game that cannot take a directory says what the system said.
    os.chmod(fresh, 0o555)
    result = games.run("sheet", fresh)
    os.chmod(fresh, 0o755)
    assert (result.returncode, result.stdout) == (FAILED, "") and result.stderr == (
        f"hstream-shifts sheet: cannot make {fresh}/shifts: {os.strerror(errno.EACCES)}\n"), result
    # The name is the directory's as the command names it: through a link it is the link's, and for a path that
    # ends in two points it is asked where it leads.
    link = games.root / "a-link-to-the-game"
    link.symlink_to(fresh)
    result = games.run("sheet", link, "--game-id", "game-a")
    assert (result.returncode, result.stdout) == (
        DONE, (WROTE % (link / "shifts" / "a-link-to-the-game-sheet-imported-first-v1.csv"))), result
    result = subprocess.run([str(games.tool), "sheet", "..", "--game-id", "game-a"], cwd=fresh / "shifts", text=True,
                            env=games.environment(None), capture_output=True, stdin=subprocess.DEVNULL, timeout=60,
                            check=False)
    assert (result.returncode, result.stdout) == (DONE, WROTE % ("../shifts/" + SHEET_NAME % 1)), result
    # A directory whose name holds no letter and no digit gives a sheet no name.
    unnamed = fresh.parent / "+++"
    fresh.rename(unnamed)
    result = games.run("sheet", unnamed, "--game-id", "game-a")
    assert (result.returncode, result.stdout) == (REFUSED, "") and result.stderr == (
        "hstream-shifts sheet: the name of the game directory gives a sheet no name: it holds no letter and no "
        "digit; --out names a file\n"), result
    assert games.run("sheet", unnamed, "--game-id", "game-a", "--out", games.root / "of-no-name.csv").returncode == DONE

    # An operation that owns the game keeps `sheet GAME` from writing, and not a sheet that `--out` places, which
    # the case holds for a place outside the game.
    (game / "_hockeymon" / "game-operation.yaml").write_text(base.OWNER)
    result = games.run("sheet", game)
    assert (result.returncode, result.stdout, result.stderr) == (
        TRY_LATER, "", "hstream-shifts sheet:" + base.OWNED), result
    assert games.run("sheet", game, "--out", games.root / "while-owned.csv").returncode == DONE
    (game / "_hockeymon" / "game-operation.yaml").unlink()
    # A `shifts` that is no directory of the game itself is not written into.
    linked = sheet_game(games, maker)
    elsewhere = games.root / "elsewhere"
    elsewhere.mkdir()
    (linked / "shifts").symlink_to(elsewhere)
    result = games.run("sheet", linked)
    assert (result.returncode, result.stdout) == (REFUSED, ""), result
    assert result.stderr == (f"hstream-shifts sheet: {linked}/shifts is a symbolic link or no directory: a sheet is "
                             "written into a directory of the game itself\n"), result.stderr
    assert os.listdir(elsewhere) == []
    # A private state that is a symbolic link is the directory the link names: a sheet goes there neither
    # through the link nor by the directory's own name. Another place is written as for any game.
    apart = sheet_game(games, maker)
    kept = games.root / "a-state-kept-elsewhere"
    (apart / "_hockeymon").rename(kept)
    (apart / "_hockeymon").symlink_to(kept)
    kept_files = sorted(str(path.relative_to(kept)) for path in kept.rglob("*"))
    for place in (apart / "_hockeymon" / "mine.csv", apart / "_hockeymon" / "shifts" / "mine.csv",
                  kept / "mine.csv", kept / "shifts" / "mine.csv"):
        result = games.run("sheet", apart, "--out", place)
        assert (result.returncode, result.stdout) == (REFUSED, ""), (place, result)
        assert result.stderr == (f"hstream-shifts sheet: {place} lies in the game's private state, which holds what "
                                 f"the game keeps: a sheet goes under {apart}/shifts or outside the game\n"), (
                                     place, result.stderr)
    assert sorted(str(path.relative_to(kept)) for path in kept.rglob("*")) == kept_files
    assert games.run("sheet", apart, "--out", games.root / "of-a-state-kept-elsewhere.csv").returncode == DONE

    # What stands of a list has no bound of its own: a list's shifts of one player may overlap, and a cut through
    # a pile of them leaves a piece more of each. 64 players with 128 shifts each over one span, and seven cuts
    # through every pile, stand as 65536 shifts, which is the largest sheet there is: it is written, and read
    # back as it was written. The cuts are one the tool wrote, written again for every player and place.
    pile = base.video_game(games, maker, "side,number,start,end\n" + "".join(
        f"home,{number},0,58\n" * 128 for number in range(1, 65)))
    assert games.run("correct", pile, "--player", "home:1", "--off", "6.000-7.400").returncode == DONE
    cuts = pile / "_hockeymon" / "shifts" / "corrections.json"
    document = json.loads(cuts.read_text())
    (cut,) = document["statements"]
    assert (cut["start_ms"], cut["end_ms"]) == (306000, 307400), cut
    document["statements"] = [dict(cut, number=str(number), start_ms=306000 + 7400 * k, end_ms=307400 + 7400 * k)
                              for number in range(1, 65) for k in range(7)]
    cuts.write_text(json.dumps(document))
    largest = games.root / "the-largest-sheet.csv"
    result = games.run("sheet", pile, "--out", largest)
    assert result.returncode == DONE and result.stdout.startswith(
        f"wrote {largest}: 65536 shifts of 64 players in the list imported-first, "), result
    result = games.run("correct", pile, "--sheet", largest)
    assert (result.returncode, result.stdout, result.stderr) == (
        DONE, (AS_WRITTEN % largest).replace("6 rows, 6", "65536 rows, 65536") + NOTHING,
        "hstream-shifts correct:" + base.TRUST), result
    # One shift more, which a person said beside the piles, and the list gets no sheet: it would not be read
    # back.
    document["statements"].append({name: value for name, value in dict(
        cut, kind="on", start_ms=358500, end_ms=359500).items() if name != "scope"})
    cuts.write_text(json.dumps(document))
    pile_files = base.tree(pile)
    result = games.run("sheet", pile)
    assert (result.returncode, result.stdout) == (REFUSED, ""), result
    assert result.stderr == "hstream-shifts sheet:" + base.TRUST + (
        "hstream-shifts sheet: the list has 65537 shifts that stand in the archive, and a sheet holds 65536 rows at "
        "most\n"), result.stderr
    assert base.tree(pile) == pile_files, base.tree(pile)

    # What a person said already is in the sheet: a dropped shift has no row, and the first line has the
    # corrections' revision.
    assert games.run("correct", game, "--player", "home:17", "--drop", "1").returncode == DONE
    result = games.run("sheet", game, "--out", games.root / "corrected.csv")
    assert result.returncode == DONE and result.stdout.startswith(
        f"wrote {games.root}/corrected.csv: 5 shifts of 5 players in the list imported-first, with the game's "
        "corrections of revision 1\n"), result
    # What the list and the corrections say of their clocks is said with it, as `list` says it.
    assert result.stderr == "hstream-shifts sheet:" + base.TRUST, result.stderr
    rows = ("1,home,07,12,30,0:00:12,1,,imported\n"
            "2,home,17,40,46,0:00:40,2,,imported\n"
            "3,home,22,20,29,0:00:20,1,,imported\n"
            "4,away,9,5,51,0:00:05,1,,imported\n"
            "5,away,u1,31,36,0:00:31,1,,imported\n")
    assert (games.root / "corrected.csv").read_text() == first_line(game, 1, rows) + COLUMNS + rows


def sheet_usage(games, maker):
    """What `sheet` does not take, and what it reads of the baseline."""
    game = sheet_game(games, maker)
    usage = base.usage_of(SHEET)
    for arguments, said in (
            ((), "sheet takes a game directory"),
            ((game, game), "sheet takes a game directory"),
            ((game, "--shifts", "imported-first", "--run", "3"),
             "--shifts names a list and --run a run's: one of the two"),
            ((game, "--run", "three"), "--run is a run's number"),
            ((game, "--route", "program_4k", "--archive", ARCHIVE),
             "--route names a kind of archive and --archive a file: one of the two"),
            ((game, "--route", "tracking"), "--route is program_4k, program, program_mobile or stitched"),
            ((game, "--archive", ""), "--archive names a file of the game directory"),
            ((game, "--out", ""), "--out names the file the sheet is written to"),
            ((game, "--out", str(game) + "/"), "--out names the file the sheet is written to"),
            ((game, "--out"), "--out needs a value"),
            ((game, "--out", "a.csv", "--out", "b.csv"), "--out is given twice"),
            ((game, "--player", "home:17"), "unknown option --player"),
            ((game, "--apply"), "unknown option --apply"),
            ((game, "--game-id", ".."), "the game's id cannot be read from its directory: give --game-id")):
        result = games.run("sheet", *arguments)
        assert result.returncode == USAGE and result.stdout == "", (arguments, result)
        assert result.stderr == f"hstream-shifts sheet: {said}\n" + usage, (arguments, result.stderr)
    result = games.run("sheet", "--help")
    assert (result.returncode, result.stdout, result.stderr) == (DONE, usage + base.SHEET_SUMMARY, ""), result
    assert not (game / "shifts").exists()

    # Every value `sheet` uses is the baseline's: the kinds of archive, and how a statement is applied. How long
    # a busy game is asked again is read only where the command chooses the place, without --out.
    out = games.root / "configured.csv"
    for block, key in (("video", "routes"), ("correct", "drop_share"), ("correct", "minimum_piece_seconds"),
                       ("review", "below")):
        config = games.config(base.shift_baseline(without=(block, key)))
        result = games.run("sheet", game, config=config)
        assert result.returncode == CONFIGURATION and result.stdout == "", (key, result)
        assert result.stderr == (f"hstream-shifts sheet: shifts.{block}.{key} is missing (the baseline is "
                                 f"{config}/baseline.yaml)\n"), (key, result.stderr)
    config = games.config(base.shift_baseline().replace("workflow: {poll_interval_ms: 1000}\n", ""))
    result = games.run("sheet", game, config=config)
    assert result.returncode == CONFIGURATION and result.stderr == (
        f"hstream-shifts sheet: workflow.poll_interval_ms of the baseline ({config}/baseline.yaml) must be a whole "
        "number of milliseconds from 1 to 60000\n"), result
    assert games.run("sheet", game, "--out", out, config=config).returncode == DONE
    assert not (game / "shifts").exists()
    # A rule for a statement that is another than the sheet was written under makes other rows of it: the sheet
    # is refused then, and says to write it again.
    assert games.run("correct", game, "--player", "home:17", "--off", "10-24").returncode == DONE
    short = games.config(base.shift_baseline(changed=(("correct", "minimum_piece_seconds"), "0")))
    kept, gone = games.root / "a-piece-kept.csv", games.root / "a-piece-gone.csv"
    assert games.run("sheet", game, "--out", kept, config=short).returncode == DONE
    assert games.run("sheet", game, "--out", gone).returncode == DONE
    assert "2,home,17,24,26," in kept.read_text() and ",home,17,24," not in gone.read_text(), gone.read_text()
    assert games.run("correct", game, "--sheet", kept, config=short).returncode == DONE
    result = games.run("correct", game, "--sheet", kept)
    assert (result.returncode, result.stdout) == (REFUSED, ""), result
    assert result.stderr.splitlines()[-1] == (
        f"hstream-shifts correct: {kept}: the sheet's rows are not the rows this build writes for the list and the "
        "corrections as they stand: write the sheet again with `hstream-shifts sheet`"), result.stderr


def as_a_spreadsheet_saves(text, way):
    """A sheet as a spreadsheet program gives it back untouched. `plain` is what LibreOffice 24.2 made of one
    through its own file formats with its defaults: every row as wide as the widest, so the first line ends in
    a comma, and a number without the zero it began with. `quoted` has every text cell in quotes, `marked` a
    byte order mark and CR LF. `moved` has the column `id` behind the last and a column of the person's own
    before the first: a spreadsheet moves every cell of a column with it, the first line's too, so that line
    begins with an empty cell and ends with the format's name. `above` has a row put before the first line, which
    a spreadsheet saves as a row of empty cells: the sheet's first line is the file's second."""
    lines = text.splitlines()
    rows = [lines[0] + ","] + [lines[1]]
    for line in lines[2:]:
        cells = line.split(",")
        cells[2] = cells[2].lstrip("0") or "0"
        rows.append(",".join(cells))
    if way == "above":
        rows.insert(0, "," * (max(len(row.split(",")) for row in rows) - 1))
    if way == "moved":
        width = max(len(row.split(",")) for row in rows)
        cells = [row.split(",") + [""] * (width - len(row.split(","))) for row in rows]
        rows = [",".join(["notes" if number == 1 else ""] + line[1:] + line[:1]) for number, line in enumerate(cells)]
    if way == "quoted":
        rows = [",".join(cell if cell.isdigit() or not cell else '"' + cell + '"' for cell in row.split(","))
                for row in rows]
    if way == "marked":
        return "﻿" + "\r\n".join(rows) + "\r\n"
    return "\n".join(rows) + "\n"


def changed(text):
    """The sheet as a person changed it: a start moved, an end moved, a shift given to another player, a row
    deleted and a row added."""
    lines = text.splitlines()
    rows = [line.split(",") for line in lines[2:]]
    rows[1][3] = "8"            # the row with the id 2: its start, two seconds earlier
    rows[2][4] = "0:50"         # the row with the id 3: its end, as minutes and seconds
    rows[3][2] = "17"           # the row with the id 4: home:22's shift is home:17's
    del rows[5]                 # the row with the id 6 is gone
    rows.append(["", "home", "7", "41", "55"])
    return "\n".join(lines[:2] + [",".join(row) for row in rows]) + "\n"


STATEMENTS = ("  home:22: the shift found from 00:05:20.000 to 00:05:28.400 is not his\n"
              "  away:u1: the shift found from 00:05:31.500 to 00:05:36.000 is not his\n"
              "  home:17 on the ice from 00:05:08.000 to 00:05:10.500\n"
              "  home:17 on the ice from 00:05:25.250 to 00:05:28.400\n"
              "  home:07 on the ice from 00:05:41.000 to 00:05:55.000\n"
              "  home:17 on the ice from 00:05:45.750 to 00:05:50.000\n")
CHANGED = ("sheet %s of the list imported-first, positions in " + ARCHIVE +
           ": 6 rows, 2 as written, 2 moved, 1 given away, 1 added; 1 removed\n" + STATEMENTS + "6 statements\n")
# What `correct` says is left of each player the changed sheet speaks of, once its statements are saved.
LEFT = ("home:22: 1 shift, on ice 00:00:00.000, video holds 0: 1 dropped\n"
        "away:u1: 1 shift, on ice 00:00:00.000, video holds 0: 1 dropped\n"
        "home:17: 2 shifts, on ice 00:00:30.400\n"
        "home:07: 2 shifts, on ice 00:00:31.800\n")
JOINED = "hstream-shifts correct: lines 4 and 6 overlap or touch: the list shows them as one shift of home:17\n"
TRUSTED = "hstream-shifts correct:" + base.TRUST
# What a sheet says goes through the tool's writer of a result, which says a stop in its own words.
STOPPED_BEFORE = "hstream-shifts correct: stopped before what the sheet says was printed to its end\n"


def round_trip(games, maker):
    """`correct --sheet`: nothing of an untouched sheet, the statements of a changed one, one action, one undo."""
    game = sheet_game(games, maker)
    shifts = game / "_hockeymon" / "shifts"
    corrections = shifts / "corrections.json"
    sheet = games.root / "round-trip.csv"
    assert games.run("sheet", game, "--out", sheet).returncode == DONE
    first_list = games.run("list", game)
    first_player = games.run("list", game, "--player", "home:17")
    assert first_list.returncode == DONE and first_player.returncode == DONE
    held = state(game)

    def correct(*arguments):
        result = games.run("correct", game, *arguments)
        return result.returncode, result.stdout, result.stderr

    # A sheet that comes back as it was written gives no statement, with --apply and without, and nothing is
    # written: the game has no corrections afterwards.
    for more in ((), ("--apply",)):
        assert correct("--sheet", sheet, *more) == (DONE, AS_WRITTEN % sheet + NOTHING, ""), correct("--sheet", sheet)
    # What the command says of it is its result: where that cannot be written, the command fails.
    for more in ((), ("--apply",)):
        with open("/dev/full", "wb") as full:
            result = subprocess.run([str(games.tool), "correct", str(game), "--sheet", str(sheet), *more], stdout=full,
                                    env=games.environment(None), stderr=subprocess.PIPE, stdin=subprocess.DEVNULL,
                                    timeout=60, check=False)
        assert (result.returncode, result.stderr.decode()) == (
            FAILED, "hstream-shifts correct: cannot write what the sheet says to the standard output: "
            f"{os.strerror(errno.ENOSPC)}\n"), (more, result)
    # A run's number names a run's list, which this game has none of, whatever list the sheet is of.
    assert correct("--sheet", sheet, "--run", "3") == (
        MISSING, "", "hstream-shifts correct: the game has no list of run 3\n"), correct("--sheet", sheet, "--run", "3")
    # Nor does the sheet as a spreadsheet program saves it, a row put before its first line and its columns moved
    # among the ways.
    for way in ("plain", "quoted", "marked", "above", "moved"):
        saved = games.root / f"saved-{way}.csv"
        saved.write_text(as_a_spreadsheet_saves(sheet.read_text(), way), newline="")
        assert correct("--sheet", saved, "--apply") == (DONE, AS_WRITTEN % saved + NOTHING, ""), (way, correct(
            "--sheet", saved))
    assert saved.read_text().startswith(",list=imported-first,") and saved.read_text().splitlines()[0].endswith(
        ",,hstream-shift-sheet-v1"), saved.read_text()
    assert (games.root / "saved-above.csv").read_text().startswith(",,,,,,,,\nhstream-shift-sheet-v1,list="), (
        games.root / "saved-above.csv").read_text()
    assert state(game) == held and not corrections.exists()

    # A changed sheet: the statements it gives are said, and nothing is written without --apply.
    edited = games.root / "edited.csv"
    edited.write_text(changed(sheet.read_text()))
    assert correct("--sheet", edited) == (
        DONE, CHANGED % edited + "nothing is written without --apply\n", JOINED), correct("--sheet", edited)
    assert state(game) == held and not corrections.exists()
    # The same through what a spreadsheet saves, with a mark and with its columns moved.
    for way in ("marked", "moved"):
        saved = games.root / f"edited-saved-{way}.csv"
        saved.write_text(as_a_spreadsheet_saves(edited.read_text(), way), newline="")
        assert correct("--sheet", saved) == (
            DONE, CHANGED % saved + "nothing is written without --apply\n", JOINED), (way, correct("--sheet", saved))
    # And behind a row put before the first line, where a line is said by its number in the file: each is one
    # further down.
    saved = games.root / "edited-saved-above.csv"
    saved.write_text(as_a_spreadsheet_saves(edited.read_text(), "above"), newline="")
    assert correct("--sheet", saved) == (
        DONE, CHANGED % saved + "nothing is written without --apply\n",
        JOINED.replace("lines 4 and 6", "lines 5 and 7")), correct("--sheet", saved)
    # What is printed is the result: where it cannot be written the command fails, and a stop is a stop.
    with open("/dev/full", "wb") as full:
        result = subprocess.run([str(games.tool), "correct", str(game), "--sheet", str(edited)], stdout=full,
                                env=games.environment(None), stderr=subprocess.PIPE, stdin=subprocess.DEVNULL,
                                timeout=60, check=False)
    assert (result.returncode, result.stderr.decode()) == (
        FAILED, JOINED + "hstream-shifts correct: cannot write what the sheet says to the standard output: "
        f"{os.strerror(errno.ENOSPC)}\n"), result
    result = games.run("correct", game, "--sheet", edited, "--follow-stdin")
    assert (result.returncode, result.stdout, result.stderr) == (STOPPED, "", JOINED + STOPPED_BEFORE), result
    assert state(game) == held and not corrections.exists()

    # With --apply they are appended as one action, and the list shows what the sheet shows.
    assert correct("--sheet", edited, "--apply") == (DONE, CHANGED % edited + LEFT, JOINED), correct(
        "--sheet", edited, "--apply")
    document = json.loads(corrections.read_text())
    assert document["revision"] == 1 and len(document["statements"]) == 6, document
    assert {statement["action"] for statement in document["statements"]} == {1}, document
    assert [(statement["kind"], statement.get("scope"), statement["side"], statement["number"], statement["start_ms"],
             statement["end_ms"]) for statement in document["statements"]] == [
                 ("off", "shift", "home", "22", 320000, 328400), ("off", "shift", "away", "u1", 331500, 336000),
                 ("on", None, "home", "17", 308000, 310500), ("on", None, "home", "17", 325250, 328400),
                 ("on", None, "home", "07", 341000, 355000), ("on", None, "home", "17", 345750, 350000)], document
    assert ("_hockeymon/shifts/corrections.json", "file", "saved-state", "shifts") in base.inventory(game)
    result = games.run("list", game, "--player", "home:17")
    assert result.returncode == DONE and result.stdout == (
        "home:17 in imported-first: 2 shifts, on ice 00:00:30.400\n"
        "     1  00:00:08.000  00:00:20.400  0.90            edited\n"
        "     2  00:00:40.000  00:00:10.000  0.40            edited\n"
        f"times are positions in {ARCHIVE}\n"), result.stdout
    # The sheet of the list as it is now shows the changed sheet's rows, one shift where two rows overlapped.
    after = games.root / "after.csv"
    assert games.run("sheet", game, "--out", after).returncode == DONE
    assert [",".join(line.split(",")[1:5]) for line in after.read_text().splitlines()[2:]] == [
        "home,07,12,30", "home,07,41,55", "home,17,8,29", "home,17,40,50", "away,9,5,51"], after.read_text()
    assert correct("--sheet", after)[:2] == (DONE, (AS_WRITTEN % after).replace("6 rows, 6", "5 rows, 5") + NOTHING)

    # The sheet was written before those corrections: it is refused now, and so is one written for a list
    # that was made again since.
    moved = (f"hstream-shifts correct: {edited}: the game's corrections changed since the sheet was written, from "
             "revision 0 to 1: write the sheet again with `hstream-shifts sheet`\n")
    for more in ((), ("--apply",)):
        assert correct("--sheet", edited, *more) == (REFUSED, "", TRUSTED + moved), correct("--sheet", edited)
    applied = corrections.read_bytes()

    # One undo takes the whole sheet back, and the list prints its first bytes again.
    code, out, errors = correct("--undo")
    assert (code, errors) == (DONE, TRUSTED) and out.startswith(
        "took back action 1, 6 statements:\n" + STATEMENTS), (code, out, errors)
    assert all(statement.get("void") is True for statement in json.loads(corrections.read_text())["statements"])
    again = games.run("list", game)
    assert again.stdout == first_list.stdout, again.stdout
    assert games.run("list", game, "--player", "home:17").stdout == first_player.stdout
    # And one redo brings it back.
    code, out, errors = correct("--redo")
    assert code == DONE and out.startswith("brought back action 1, 6 statements:\n" + STATEMENTS), (code, out)
    assert json.loads(corrections.read_text())["statements"] == json.loads(applied)["statements"]
    assert correct("--undo")[0] == DONE

    # The list made again: the sheet written for the one before is refused, whatever the corrections are.
    fresh = games.root / "fresh.csv"
    assert games.run("sheet", game, "--out", fresh).returncode == DONE
    assert correct("--sheet", fresh)[0] == DONE
    other = games.file("shifts.csv", TABLE.replace("home,22,20,28.4", "home,22,21,28.4"))
    assert games.run("import", game, "--name", "first", other, "--format", "table", "--clock", "archive", "--archive",
                     ARCHIVE).returncode == DONE
    assert correct("--sheet", fresh) == (
        REFUSED, "", TRUSTED + f"hstream-shifts correct: {fresh}: the list imported-first changed since the sheet was "
        "written: write the sheet again with `hstream-shifts sheet`\n"), correct("--sheet", fresh)
    # A sheet corrects the list it was written for. Where the command names another list, it is refused for it.
    assert games.run("import", game, "--name", "second", other, "--format", "table", "--clock", "archive",
                     "--archive", ARCHIVE).returncode == DONE
    newest = games.root / "newest.csv"
    assert games.run("sheet", game, "--shifts", "imported-first", "--out", newest).returncode == DONE
    assert correct("--sheet", newest)[0] == DONE
    assert correct("--sheet", newest, "--shifts", "imported-second") == (
        REFUSED, "", TRUSTED.replace("imported-first", "imported-second") +
        f"hstream-shifts correct: {newest}: the sheet was written for the list imported-first, and the list to "
        "correct is imported-second\n"), correct("--sheet", newest, "--shifts", "imported-second")


def sheet_refusals(games, maker):
    """What `correct --sheet` refuses: a command line, a file that is no sheet, a row that cannot be read."""
    game = sheet_game(games, maker)
    sheet = games.root / "refusals.csv"
    assert games.run("sheet", game, "--out", sheet).returncode == DONE
    held = state(game)
    usage = base.usage_of(base.CORRECT)
    alone = "--sheet names every player and time itself: it goes without "
    for arguments, said in (
            ((game,), "correct takes one of --confirm, --drop, --give, --on, --off and --same-as, or --undo, or "
             "--redo, or --sheet FILE"),
            ((game, "--apply"), "--apply goes with --sheet FILE: it appends the statements the sheet gives"),
            ((game, "--undo", "--apply"), "--apply goes with --sheet FILE: it appends the statements the sheet gives"),
            ((game, "--player", "home:17", "--drop", "1", "--apply"),
             "--apply goes with --sheet FILE: it appends the statements the sheet gives"),
            ((game, "--sheet", ""), "--sheet names the sheet a person changed"),
            ((game, "--sheet"), "--sheet needs a value"),
            ((game, "--sheet", sheet, "--sheet", sheet), "--sheet is given twice"),
            ((game, "--sheet", sheet, "--apply", "--apply"), "--apply is given twice"),
            ((game, "--sheet", sheet, "--player", "home:17"), alone + "--player"),
            ((game, "--sheet", sheet, "--video", "a.mp4"), alone + "--video"),
            ((game, "--sheet", sheet, "--drop", "1"), alone + "--drop"),
            ((game, "--sheet", sheet, "--confirm", "1"), alone + "--confirm"),
            ((game, "--sheet", sheet, "--give", "1"), alone + "--give"),
            ((game, "--sheet", sheet, "--off", "10-20"), alone + "--off"),
            ((game, "--sheet", sheet, "--same-as", "home:4"), alone + "--same-as"),
            ((game, "--sheet", sheet, "--on", "10-20"), alone + "--on"),
            ((game, "--sheet", sheet, "--clock", "game"), alone + "--clock"),
            ((game, "--sheet", sheet, "--to", "home:4"), alone + "--to"),
            ((game, "--sheet", sheet, "--undo"), alone + "--undo"),
            ((game, "--sheet", sheet, "--redo"), alone + "--redo"),
            ((game, "--sheet", sheet, "--shifts", "imported-first", "--run", "3"),
             "--shifts names a list and --run a run's: one of the two")):
        result = games.run("correct", *arguments)
        assert result.returncode == USAGE and result.stdout == "", (arguments, result)
        assert result.stderr == f"hstream-shifts correct: {said}\n" + usage, (arguments, result.stderr)
    # A sheet handed to a game that has none of its list: the list is asked for before the shift lock is taken,
    # which makes a game's private state, so a game without it is left as it was.
    bare = games.new("game-bare")
    result = games.run("correct", bare, "--sheet", sheet)
    assert (result.returncode, result.stdout, result.stderr) == (
        MISSING, "", "hstream-shifts correct: the game has no list imported-first\n"), result
    assert base.tree(bare) == ["notes.txt"], base.tree(bare)

    def refused(text, said, status=REFUSED, name="given-back.csv"):
        path = games.root / name
        path.write_bytes(text if isinstance(text, bytes) else text.encode())
        for more in ((), ("--apply",)):
            result = games.run("correct", game, "--sheet", path, *more)
            assert (result.returncode, result.stdout) == (status, ""), (said, result)
            assert result.stderr == f"hstream-shifts correct: {path}{said}\n", (said, result.stderr)

    text = sheet.read_text()
    lines = text.splitlines()
    # A file that is no sheet, by what it is.
    refused(text.replace(",", ";"), ": is separated by semicolons: save the sheet as comma-separated values")
    refused(text.replace(",", "\t"), ": is separated by tabs: save the sheet as comma-separated values")
    refused(b"\xff\xfe" + text.encode("utf-16-le"),
            ": is not UTF-8 text, and UTF-16 by its look: save the sheet as comma-separated values in UTF-8")
    refused(TABLE, ": is no sheet of shifts: no cell of its first line is hstream-shift-sheet-v1")
    refused("", ": is no sheet of shifts: no cell of its first line is hstream-shift-sheet-v1")
    # The same of a sheet whose columns a spreadsheet moved, where the first line begins with another cell, and
    # of one with a row put before its first line, which is a row of the file's separators.
    for way in ("moved", "above"):
        saved = as_a_spreadsheet_saves(text, way)
        refused(saved.replace(",", ";"), ": is separated by semicolons: save the sheet as comma-separated values")
        refused(saved.replace(",", "\t"), ": is separated by tabs: save the sheet as comma-separated values")
    refused(lines[0] + "\n", ": holds no line that names its columns: a sheet's second line does")
    refused(text.replace(",start,", ",begin,"),
            ": line 2 names no column start: a sheet's second line names id, side, number, start and end")
    refused("x" * (4 << 20) + "x", " is larger than a sheet of shifts (4194304 bytes at most)")
    result = games.run("correct", game, "--sheet", games.root / "no-such-sheet.csv")
    assert (result.returncode, result.stdout) == (MISSING, ""), result
    assert result.stderr == f"hstream-shifts correct: {games.root}/no-such-sheet.csv is not there\n", result.stderr
    result = games.run("correct", game, "--sheet", games.root)
    assert result.returncode == REFUSED and result.stdout == "", result

    # A row that cannot be read, by its line, and by its column where one cell is at fault: nothing is appended
    # for the rows that can.
    def row(number, column, cell, more=()):
        rows = [line.split(",") for line in lines[2:]]
        rows[number - 1][COLUMNS.strip().split(",").index(column)] = cell
        return "\n".join(lines[:2] + [",".join(cells) for cells in rows] + list(more)) + "\n"

    no_time = "is not a time in whole seconds: seconds, M:SS or H:MM:SS, such as 754, 12:34 or 0:12:34"
    added = (",home,22,52,58",)
    refused(row(2, "start", "soon", added), ": line 4, column start: " + no_time)
    refused(row(2, "end", "25.5", added), ": line 4, column end: " + no_time)
    refused(row(3, "side", "guests", added), ": line 5, column side: is not home or away")
    refused(row(3, "number", "117", added),
            ": line 5, column number: is not a player's number: one or two digits, or u1 to u9")
    refused(row(3, "number", "99", added),
            ": line 5, column number: is a number neither the game's roster nor the list has on that side")
    refused(row(3, "id", "2", added),
            ": line 5, column id: is the row that line 4 is already: a row that was added has none")
    refused(row(3, "id", "9", added), ": line 5, column id: is no row the sheet was written with: it was written "
            "with 6; a row that was added has none")
    refused(row(2, "end", "10", added), ": line 4 ends at or before its start")
    refused(row(2, "end", "1:10", added),
            ": line 4, column end: lies past the archive's end, which is at 60 seconds")
    refused(text + ",home,22,52,soon\n", ": line 9, column end: " + no_time)
    assert state(game) == held and not (game / "_hockeymon" / "shifts" / "corrections.json").exists()

    # A sheet that is read and cannot be said as corrections in the rounds the command makes: two rows over ten
    # shifts of one player that overlap in a pile, four of them dropped before. The command gives the sheet up
    # and fails, with --apply and without, and the corrections are as they were.
    pile = base.video_game(games, maker, "side,number,start,end\n" + "".join(
        f"home,7,{start},{end}\n" for start, end in (
            ("22.244", "31.061"), ("24.368", "27.496"), ("25.185", "29.438"), ("25.793", "28.840"),
            ("26.237", "27.839"), ("27.649", "29.033"), ("28.379", "29.962"), ("29.033", "31.267"),
            ("29.481", "32.061"), ("29.604", "38.557"))))
    result = games.run("correct", pile, "--player", "home:7", "--drop", "2")
    assert result.returncode == DONE and result.stdout.endswith(
        "home:7: 9 shifts, on ice 00:00:10.908, video holds 5: 4 dropped\n"), result
    corrections = pile / "_hockeymon" / "shifts" / "corrections.json"
    before = corrections.read_bytes()
    of_pile = games.root / "of-a-pile-of-shifts.csv"
    assert games.run("sheet", pile, "--out", of_pile).returncode == DONE
    given_up = games.root / "given-up.csv"
    given_up.write_text("\n".join(of_pile.read_text().splitlines()[:2] + [",home,7,27,37", ",home,7,19,26"]) + "\n")
    for more in ((), ("--apply",)):
        result = games.run("correct", pile, "--sheet", given_up, *more)
        assert (result.returncode, result.stdout) == (FAILED, ""), (more, result)
        assert result.stderr == TRUSTED + (f"hstream-shifts correct: {given_up}: the sheet's rows cannot be said as "
                                           "corrections that make the list show them\n"), (more, result.stderr)
    assert corrections.read_bytes() == before

    # A number no row of the sheet has is one the roster has, where the game has a roster.
    given = games.root / "given-to-a-roster-number.csv"
    given.write_text(row(3, "number", "71"))
    result = games.run("correct", game, "--sheet", given)
    assert result.returncode == REFUSED and result.stderr.endswith(
        ": line 5, column number: is a number neither the game's roster nor the list has on that side\n"), result
    assert games.run("roster", game, "--set", "home=07,17,22,71").returncode == DONE
    result = games.run("correct", game, "--sheet", given)
    assert result.returncode == DONE and (
        "  home:17: the shift found from 00:05:40.000 to 00:05:45.750 is not his\n"
        "  home:71 on the ice from 00:05:40.000 to 00:05:45.750\n2 statements\n") in result.stdout, result
    # A roster that cannot be read is said, and nothing of the sheet is: its numbers are held to the roster.
    roster = game / "_hockeymon" / "shifts" / "roster.json"
    kept = roster.read_bytes()
    for text, status, said in (
            ("not json", FAILED, "is not JSON: byte 1: a value is expected here"),
            ('{"schema": "hstream-shift-roster-v9"}', REFUSED, "is not a game's roster this build reads: its schema "
             "is hstream-shift-roster-v9, and this build reads hstream-shift-roster-v1")):
        roster.write_text(text)
        result = games.run("correct", game, "--sheet", sheet)
        assert (result.returncode, result.stdout, result.stderr) == (
            status, "", f"hstream-shifts correct: {roster}: {said}\n"), result
    roster.write_bytes(kept)
    # A time that shows hours and minutes and no seconds is read as it stands, and said.
    doubtful = games.root / "an-hour.csv"
    doubtful.write_text(row(1, "start", "00:00:00").replace(",51,", ",0:01:00,"))
    result = games.run("correct", game, "--sheet", doubtful)
    assert result.returncode == DONE and result.stderr == (
        "hstream-shifts correct: line 3, column start: shows hours and minutes without seconds and is read as 0 "
        "seconds. A spreadsheet writes minutes and seconds that way where it takes them for a time of day: if that is "
        "what was typed, the time is 0 seconds\n"
        "hstream-shifts correct: line 7, column end: shows hours and minutes without seconds and is read as 60 "
        "seconds. A spreadsheet writes minutes and seconds that way where it takes them for a time of day: if that is "
        "what was typed, the time is 1 second\n"), result


def printed(games, maker):
    """What `sheet` and `correct --sheet` print is their result: it is written whole or the command fails, and a
    stop is seen while the output takes nothing, by a signal and by a line of a followed input."""
    game = sheet_game(games, maker)
    sheet = games.root / "printed.csv"
    assert games.run("sheet", game, "--out", sheet).returncode == DONE
    edited = games.root / "printed-edited.csv"
    edited.write_text(changed(sheet.read_text()))
    said = (CHANGED % edited + "nothing is written without --apply\n").encode()
    stopped = JOINED + STOPPED_BEFORE
    words = ("correct", str(game), "--sheet", str(edited))

    def start(words, *more, **options):
        options.setdefault("stdin", subprocess.DEVNULL)
        return subprocess.Popen([str(games.tool), *words, *more], env=games.environment(None),
                                stderr=subprocess.PIPE, **options)

    def ended(process):
        try:
            status = process.wait(timeout=30)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
            raise AssertionError("a command that should have ended did not") from None
        errors = process.stderr.read().decode()
        process.stderr.close()
        return status, errors

    def held(read_end):
        pieces = b""
        while True:
            piece = os.read(read_end, 1 << 16)
            if not piece:
                break
            pieces += piece
        os.close(read_end)
        return pieces

    def waits(process):
        base.wait_until(lambda: base.handles(process.pid, signal.SIGTERM) and base.sleeps(process.pid),
                        "the command to wait for its output")

    # A reader that is gone: the tool takes no signal for it, and says what the write said.
    read_end, write_end = os.pipe()
    os.close(read_end)
    process = start(words, stdout=write_end)
    os.close(write_end)
    assert ended(process) == (FAILED, JOINED + "hstream-shifts correct: cannot write what the sheet says to the "
                              f"standard output: {os.strerror(errno.EPIPE)}\n")
    # An input that is open and not followed says nothing to the command, and nothing is asked of it.
    input_read, input_write = os.pipe()
    process = start(words, stdin=input_read, stdout=subprocess.PIPE)
    os.close(input_read)
    assert process.stdout.read() == said
    process.stdout.close()
    assert ended(process) == (DONE, JOINED)
    os.close(input_write)
    # A signal while the output takes no more: the command is asleep there, and stops.
    for number in (signal.SIGINT, signal.SIGTERM):
        read_end, write_end = base.full_pipe()
        process = start(words, stdout=write_end)
        os.close(write_end)
        waits(process)
        process.send_signal(number)
        assert ended(process) == (STOPPED, stopped), number
        assert held(read_end).strip(b"x") == b"", number
    # A line `q` of a followed input in that state, where no signal wakes the command.
    read_end, write_end = base.full_pipe()
    input_read, input_write = os.pipe()
    process = start(words, "--follow-stdin", stdin=input_read, stdout=write_end)
    os.close(write_end)
    os.close(input_read)
    waits(process)
    os.write(input_write, b"q\n")
    assert ended(process) == (STOPPED, stopped)
    os.close(input_write)
    assert held(read_end).strip(b"x") == b""
    # A reader that reads late hears all of it: the command waited, and nothing stopped it. It waits without
    # the game's shift lock, which it gave back when it had nothing to write: a command that takes that lock
    # meanwhile, and would end with 75 under --no-wait where it is held, takes it and gives its own answer.
    read_end, write_end = base.full_pipe()
    process = start(words, stdout=write_end)
    os.close(write_end)
    waits(process)
    other = games.run("correct", game, "--undo", "--no-wait")
    assert (other.returncode, other.stdout, other.stderr) == (
        MISSING, "", "hstream-shifts correct: the game's corrections hold no statement that is applied: there is "
        "nothing to undo\n"), other
    assert held(read_end).lstrip(b"x") == said
    assert ended(process) == (DONE, JOINED)
    assert not (game / "_hockeymon" / "shifts" / "corrections.json").exists()

    # `sheet` prints once its sheet is written: stopped there, it says that the sheet is.
    out = games.root / "printed-while-stopped.csv"
    read_end, write_end = base.full_pipe()
    input_read, input_write = os.pipe()
    process = start(("sheet", str(game), "--out", str(out)), "--follow-stdin", stdin=input_read, stdout=write_end)
    os.close(write_end)
    os.close(input_read)
    waits(process)
    os.write(input_write, b"quit\n")
    assert ended(process) == (STOPPED, f"hstream-shifts sheet: stopped after the sheet was written: {out}\n")
    os.close(input_write)
    assert held(read_end).strip(b"x") == b"" and out.read_bytes() == sheet.read_bytes()
    out = games.root / "printed-late.csv"
    read_end, write_end = base.full_pipe()
    process = start(("sheet", str(game), "--out", str(out)), stdout=write_end)
    os.close(write_end)
    waits(process)
    assert held(read_end).lstrip(b"x") == (WROTE % out).encode()
    assert ended(process) == (DONE, "")


def saved_after_the_name(games, maker):
    """A sheet whose statements are saved where the flush of the shift directory then fails: the command says
    what every save says there, goes on as after a save, and fails. The sheet is applied, once."""
    game = sheet_game(games, maker)
    corrections = game / "_hockeymon" / "shifts" / "corrections.json"
    sheet = games.root / "unflushed.csv"
    assert games.run("sheet", game, "--out", sheet).returncode == DONE
    edited = games.root / "unflushed-edited.csv"
    edited.write_text(changed(sheet.read_text()))
    result = base.unflushed(games, game, "correct", game, "--sheet", edited, "--apply")
    assert (result.returncode, result.stdout) == (FAILED, CHANGED % edited + LEFT), result
    assert result.stderr == JOINED + f"hstream-shifts correct: {base.left_unflushed(corrections)}\n", result.stderr
    document = json.loads(corrections.read_text())
    assert document["revision"] == 1 and len(document["statements"]) == 6, document
    assert {statement["action"] for statement in document["statements"]} == {1}, document
    assert ("_hockeymon/shifts/corrections.json", "file", "saved-state", "shifts") in base.inventory(game)
    # The statements are in the game: the sheet that gave them is one of the corrections before, and one undo
    # takes all of it back.
    result = games.run("correct", game, "--sheet", edited, "--apply")
    assert (result.returncode, result.stdout) == (REFUSED, ""), result
    assert result.stderr == TRUSTED + (
        f"hstream-shifts correct: {edited}: the game's corrections changed since the sheet was written, from "
        "revision 0 to 1: write the sheet again with `hstream-shifts sheet`\n"), result.stderr
    result = games.run("correct", game, "--undo")
    assert result.returncode == DONE and result.stdout.startswith(
        "took back action 1, 6 statements:\n" + STATEMENTS), result
    assert all(statement.get("void") is True for statement in json.loads(corrections.read_text())["statements"])


def full_corrections(games, maker):
    """Corrections that cannot hold a sheet's statements. Without --apply the command says what --apply would
    do, so it refuses what --apply refuses before it writes, in the save's words; neither writes."""
    game = sheet_game(games, maker)
    corrections = game / "_hockeymon" / "shifts" / "corrections.json"
    # A game with corrections: a word said and taken back. A member this build does not know, which a save
    # keeps, then fills the document to the megabyte it may have, written without a space: the tool reads it,
    # and as the tool prints it, a member a line, it is too large to save.
    assert games.run("correct", game, "--player", "home:17", "--drop", "1").returncode == DONE
    assert games.run("correct", game, "--undo").returncode == DONE
    document = json.loads(corrections.read_text())
    document["kept"] = ""
    document["kept"] = "k" * ((1 << 20) - len(json.dumps(document, separators=(",", ":"))))
    corrections.write_text(json.dumps(document, separators=(",", ":")))
    assert corrections.stat().st_size == 1 << 20
    sheet = games.root / "full.csv"
    assert games.run("sheet", game, "--out", sheet).returncode == DONE
    # As it was written the sheet says nothing: nothing would be saved, so nothing is refused, with --apply
    # and without.
    for more in ((), ("--apply",)):
        result = games.run("correct", game, "--sheet", sheet, *more)
        assert (result.returncode, result.stdout, result.stderr) == (
            DONE, (AS_WRITTEN % sheet) + NOTHING, TRUSTED), (more, result)
    edited = games.root / "full-edited.csv"
    edited.write_text(changed(sheet.read_text()))
    before = corrections.read_bytes()
    full = ("hstream-shifts correct: the corrections to save: is larger than a game's corrections (1048576 bytes at "
            "most)\n")
    for more in ((), ("--apply",)):
        result = games.run("correct", game, "--sheet", edited, *more)
        assert (result.returncode, result.stdout) == (REFUSED, ""), (more, result)
        assert result.stderr == TRUSTED + JOINED + full, (more, result.stderr)
    assert corrections.read_bytes() == before


def one_row(games, maker):
    """A list of one shift: what is counted is said of one as of one."""
    game = base.video_game(games, maker, "side,number,start,end\nhome,17,10.5,25.25\n")
    sheet = games.root / "one-row.csv"
    result = games.run("sheet", game, "--out", sheet)
    assert (result.returncode, result.stdout, result.stderr) == (
        DONE, f"wrote {sheet}: 1 shift of 1 player in the list imported-first, of a game without corrections\n"
        f"its times are whole seconds of {ARCHIVE}, which begins at 00:05:00.000 of the game (sidecar)\n", ""), result
    sheet.write_text(sheet.read_text().replace("1,home,17,10,26,", "1,home,17,10,30,"))
    result = games.run("correct", game, "--sheet", sheet)
    assert (result.returncode, result.stdout, result.stderr) == (
        DONE, f"sheet {sheet} of the list imported-first, positions in {ARCHIVE}: 1 row, 0 as written, 1 moved, 0 "
        "given away, 0 added; 0 removed\n  home:17 on the ice from 00:05:25.250 to 00:05:30.000\n1 statement\n"
        "nothing is written without --apply\n", ""), result
    # A shift that lies outside the archive has no row, and the command says how many there are.
    late = base.video_game(games, maker, "side,number,start,end\nhome,17,10,25\nhome,17,70,80\nhome,4,90,95\n")
    result = games.run("sheet", late, "--out", games.root / "outside.csv")
    assert (result.returncode, result.stderr) == (DONE, "") and result.stdout == (
        f"wrote {games.root}/outside.csv: 1 shift of 1 player in the list imported-first, of a game without "
        f"corrections\nits times are whole seconds of {ARCHIVE}, which begins at 00:05:00.000 of the game (sidecar)\n"
        "2 shifts lie outside that archive and have no row\n"), result.stdout
    one = base.video_game(games, maker, "side,number,start,end\nhome,17,10,25\nhome,17,70,80\n")
    result = games.run("sheet", one, "--out", games.root / "one-outside.csv")
    assert result.returncode == DONE and result.stdout.endswith(
        "1 shift lies outside that archive and has no row\n"), result.stdout


# A file of shift rows, byte for byte as `_write_shift_rows_csv` of HockeyMONWeb's scripts/parse_stats_inputs.py
# wrote it for five made-up players: its header, CR LF, a jersey without a zero before it, whole seconds, and
# two rows whose sheet had no video times.
ROWS_HEADER = "Jersey #,Player,Period,Game Seconds,Game Seconds End,Video Seconds,Video Seconds End,Source,Import Key"
WRITTEN = (ROWS_HEADER + "\r\n"
           "17,Skater A,1,690,645,512,571,shift_spreadsheet,d9cac27a9c6a1e7d7ddaad1f2d59ba99aa169d57\r\n"
           "17,Skater A,1,900,850,100,161,shift_spreadsheet,871a0afd741672009374c809f0736a11bbe4e12c\r\n"
           "52,Skater C,1,800,750,220,275,shift_spreadsheet,e7927d3eb7bc804a9ee255b17e5d48c171df00c2\r\n"
           "7,Skater B,1,850,800,165,220,shift_spreadsheet,c4bfb12a07ce1a6752abc952f4c05f7453ace422\r\n"
           "9,Skater D,1,750,690,275,340,shift_spreadsheet,63e88619f654f43faf58ed3c447ae3fac277faa1\r\n"
           "17,Skater A,2,900,860,1200,1260,shift_spreadsheet,e810564cc989761825a9c74ec5c90e2e8a3d0d69\r\n"
           "31,Skater E,2,600,550,,,shift_spreadsheet,4d3ccb85e4634ab54005181f1476994c3ca01eff\r\n"
           "7,Skater B,2,720,665,1325,1380,shift_spreadsheet,64f0e5c8e7c512f85144a847dab048ae05caf722\r\n"
           "9,Skater D,3,540,495,,,shift_spreadsheet,c5e225440d09bf995b4dbe8dbbc87fe091bfc17f\r\n")
WRITTEN_SHA256 = "e42830f6093d41394f26bcac773d58988969578ce9bdc6c38d2472e8736ccafd"
KEPT_OUT = (b"Skater", b"skater", b"d9cac27a", b"871a0afd", b"e7927d3e", b"c4bfb12a", b"63e88619", b"e810564c",
            b"4d3ccb85", b"64f0e5c8", b"c5e22544", b"shift_spreadsheet", b"Import Key")


def rows(games, maker):
    """`import --format rows`: the league's shift rows as a list of clips."""
    game = sheet_game(games, maker)
    assert sha256(WRITTEN.encode()) == WRITTEN_SHA256
    source = games.root / "shift_rows.csv"
    source.write_text(WRITTEN, newline="")
    shifts = game / "_hockeymon" / "shifts"
    command = ("import", game, source, "--format", "rows", "--side", "home", "--clock", "archive", "--archive", ARCHIVE)
    began = f"its times were positions in {ARCHIVE}, which begins at 00:05:00.000 of the game (sidecar)\n"
    counted = "of the file's 9 rows, 7 are shifts of the list and 2 have no video times and are left out\n"
    said = []
    result = games.run(*command, "--name", "rows")
    said.append(result)
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert result.stdout == (f"imported 7 shifts of 4 players as imported-rows: {shifts}/imported-rows.json\n" +
                             began + counted), result.stdout
    document = json.loads((shifts / "imported-rows.json").read_text())
    assert document["source"] == {
        "kind": "imported", "format": "rows", "sha256": WRITTEN_SHA256,
        "archive": {"name": ARCHIVE, "route": "program_4k", "size": (game / ARCHIVE).stat().st_size,
                    "start_time_ms": 300000}}, document["source"]
    assert document["bounds"] == "clip", document["bounds"]
    # Without a roster a jersey is the number worn. The archive's start is added to each video second.
    assert base.shifts_of(document) == [
        ("home", "7", [(465000, 520000), (1625000, 1680000)]),
        ("home", "9", [(575000, 640000)]),
        ("home", "17", [(400000, 461000), (812000, 871000), (1500000, 1560000)]),
        ("home", "52", [(520000, 575000)])], base.shifts_of(document)
    result = games.run("list", game, "--shifts", "imported-rows")
    said.append(result)
    assert result.returncode == DONE and result.stdout.startswith(
        "imported-rows: game game-a, imported from a file of shift rows, made "), result.stdout
    assert "an interval is a clip, cut as it stands\n" in result.stdout, result.stdout

    # The roster says which of its players a scoresheet lists under another number: the sheet's 52 wears 22,
    # and its 7 wears 07.
    assert games.run("roster", game, "--set", "home=07,9,17,22,31", "--known-as", "scoresheet", "home:22=52",
                     "--known-as", "scoresheet", "home:07=7").returncode == DONE
    result = games.run(*command, "--name", "with-roster")
    said.append(result)
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert result.stdout == (
        f"imported 7 shifts of 4 players as imported-with-roster: {shifts}/imported-with-roster.json\n" + began +
        counted +
        "the file's 52 is home:22, by what the roster says a scoresheet lists him as\n"
        "the file's 7 is home:07, by what the roster says a scoresheet lists him as\n"), result.stdout
    assert base.shifts_of(json.loads((shifts / "imported-with-roster.json").read_text())) == [
        ("home", "07", [(465000, 520000), (1625000, 1680000)]),
        ("home", "9", [(575000, 640000)]),
        ("home", "17", [(400000, 461000), (812000, 871000), (1500000, 1560000)]),
        ("home", "22", [(520000, 575000)])]
    # A roster that cannot be read is the import's refusal: what a number is known as is not guessed.
    roster = shifts / "roster.json"
    kept = roster.read_bytes()
    roster.write_text('{"schema": "hstream-shift-roster-v9"}')
    result = games.run(*command, "--name", "no-roster")
    assert (result.returncode, result.stdout) == (REFUSED, "") and result.stderr == (
        f"hstream-shifts import: {roster}: is not a game's roster this build reads: its schema is "
        "hstream-shift-roster-v9, and this build reads hstream-shift-roster-v1\n"), result
    assert not (shifts / "imported-no-roster.json").exists()
    # The roster is asked for a file of rows, and for no other format.
    assert games.run("import", game, "--name", "beside-a-roster", games.table, "--format", "table", "--clock",
                     "game").returncode == DONE
    roster.write_bytes(kept)
    # A file of one row, which has its video times: one is counted as one.
    single = games.file("rows.csv", WRITTEN.splitlines(keepends=True)[0] + WRITTEN.splitlines(keepends=True)[3])
    result = games.run("import", game, "--name", "single", single, *command[3:])
    said.append(result)
    assert (result.returncode, result.stderr) == (DONE, "") and result.stdout == (
        f"imported 1 shift of 1 player as imported-single: {shifts}/imported-single.json\n" + began +
        "of the file's 1 row, 1 is a shift of the list\n"
        "the file's 52 is home:22, by what the roster says a scoresheet lists him as\n"), result.stdout
    # One of two rows without its video times.
    lines = WRITTEN.splitlines(keepends=True)
    result = games.run("import", game, "--name", "pair", games.file("rows.csv", lines[0] + lines[1] + lines[7]),
                       *command[3:])
    said.append(result)
    assert result.returncode == DONE and result.stdout.splitlines()[2] == (
        "of the file's 2 rows, 1 is a shift of the list and 1 has no video times and is left out"), result.stdout
    # The other side's rows are the other side's, and the roster's home side says nothing of them.
    result = games.run(*command[:6], "away", *command[7:], "--name", "away", "--bounds", "stay")
    said.append(result)
    assert result.returncode == DONE and "the file's" not in result.stdout.replace(counted, ""), result
    away = json.loads((shifts / "imported-away.json").read_text())
    assert [player["side"] + ":" + player["number"] for player in away["players"]] == [
        "away:7", "away:9", "away:17", "away:52"] and away["bounds"] == "stay", away

    # What `import` does not take of it.
    usage = base.usage_of(base.IMPORT)
    plain = ("import", game, "--name", "no", source)
    together = "--format rows and --side SIDE go together: the rows are one side's, and the file does not say whose"
    for arguments, words in (
            (("--format", "rows", "--clock", "archive", "--archive", ARCHIVE), together),
            (("--format", "table", "--side", "home", "--clock", "game"), together),
            (("--format", "rows", "--side", "guests", "--clock", "archive", "--archive", ARCHIVE),
             "--side is home or away"),
            (("--format", "rows", "--side", "home", "--clock", "game"),
             "--format rows takes --clock archive: the file's video seconds are positions in an archive"),
            (("--format", "rows", "--side", "home", "--side", "away", "--clock", "game"), "--side is given twice"),
            (("--format", "rows", "--side", "home", "--clock", "archive", "--archive", ARCHIVE, "--player", "home:17"),
             "--player goes with --format times: the other formats name their players themselves"),
            (("--format", "rows", "--side", "home", "--clock", "archive", "--archive", ARCHIVE, "--teams", "A=home"),
             "--teams goes with --format list")):
        result = games.run(*plain, *arguments)
        assert result.returncode == USAGE and result.stdout == "", (arguments, result)
        assert result.stderr == f"hstream-shifts import: {words}\n" + usage, (arguments, result.stderr)

    # What it refuses of a file, by the line: nothing of a row is repeated.
    def refused(text, words):
        path = games.file("rows.csv", text)
        result = games.run("import", game, "--name", "refused", path, *command[3:])
        said.append(result)
        assert (result.returncode, result.stdout) == (REFUSED, ""), (words, result)
        assert result.stderr == f"hstream-shifts import: {path}: {words}\n", (words, result.stderr)

    columns = ": a file of shift rows has the columns " + ROWS_HEADER
    refused(WRITTEN.replace("Video Seconds End,", ""), "line 1 names no column `Video Seconds End`" + columns)
    refused(WRITTEN.replace("Jersey #", "Jersey"), "line 1 names no column `Jersey #`" + columns)
    refused(WRITTEN.replace(",512,571,", ",512,,"), "line 2 has one of its two video times and not the other")
    refused(WRITTEN.replace(",512,571,", ",soon,571,"),
            "line 2: the video start is not a time: seconds or [[H:]MM:]SS[.mmm]")
    refused(WRITTEN.replace(",100,161,", ",161,100,"), "line 3 ends at or before its start")
    refused(WRITTEN.replace("52,Skater C", "152,Skater C"), "line 4: the jersey is not a number of one or two digits")
    refused(WRITTEN.replace(",512,571,", ",,,").replace(",100,161,", ",,,").replace(",220,275,", ",,,").replace(
        ",165,220,", ",,,").replace(",275,340,", ",,,").replace(",1200,1260,", ",,,").replace(",1325,1380,", ",,,"),
            "holds no row with its two video times: of its 9 rows none has a place in an archive")
    refused("", "holds no header: a file of shift rows names its columns in its first line")
    assert not (shifts / "imported-refused.json").exists() and not (shifts / "imported-no.json").exists()
    # The columns in another order, and a file a spreadsheet saved again with a mark and LF, are the same rows.
    moved = "\n".join(",".join([cells[8], cells[6], cells[1], cells[5], cells[0]])
                      for cells in (line.split(",") for line in WRITTEN.splitlines())) + "\n"
    result = games.run("import", game, "--name", "moved", games.file("rows.csv", "﻿" + moved), *command[3:])
    said.append(result)
    assert result.returncode == DONE and counted in result.stdout, result
    assert base.shifts_of(json.loads((shifts / "imported-moved.json").read_text())) == base.shifts_of(
        json.loads((shifts / "imported-with-roster.json").read_text()))

    # Neither a name nor a key of the file is in anything the game holds, or in anything a command said.
    for path in sorted(game.rglob("*")):
        if path.is_file() and path.name != ARCHIVE:
            data = path.read_bytes()
            assert not [word for word in KEPT_OUT if word in data], path
    for result in said:
        data = (result.stdout + result.stderr).encode()
        assert not [word for word in KEPT_OUT if word in data and word != b"Import Key"], result
    # (`Import Key` is a column's name, which the refusal of a header repeats with the other eight.)


def known_as(games):
    """`roster --known-as`: the number another source lists a player under."""
    game = games.new()
    path = game / "_hockeymon" / "shifts" / "roster.json"

    def roster(*arguments):
        result = games.run("roster", game, *arguments)
        return result.returncode, result.stdout, result.stderr

    def players(side):
        return json.loads(path.read_text())["teams"][side]["players"]

    # A game without a roster has no player to speak of, and gains no roster for the asking.
    assert roster("--known-as", "scoresheet", "home:22=52") == (
        MISSING, "", "hstream-shifts roster: the roster's home side holds no number 22\n")
    # The entry is tried before the shift lock is taken, which makes the game's private state: a game without
    # it is left as it was.
    assert not path.exists() and base.tree(game) == ["notes.txt"], base.tree(game)
    assert roster("--set", "home=4,17,22,g31", "--set", "away=9,12", "--own", "home")[0] == DONE

    # Said with a side that is typed in the same command, and alone.
    assert roster("--known-as", "scoresheet", "home:22=52") == (
        DONE, f"saved the roster as revision 2: {path}\n", "")
    assert players("home") == [{"number": "4"}, {"number": "17"}, {"number": "22", "known_as": {"scoresheet": "52"}},
                               {"number": "31", "role": "goalie"}], players("home")
    assert roster("--set", "home=4,17,22,g31,07", "--known-as", "analyst", "home:31=1", "--known-as", "scoresheet",
                  "home:07=7", "--known-as", "analyst", "away:9=09", "--show") == (
        DONE,
        f"saved the roster as revision 3: {path}\n"
        "roster revision 3, own side home\n"
        "home: 4,17,22,g31,07\n"
        "away: 9,12\n"
        "home, known as: 22 is 52 on the scoresheet, 31 is 1 in the analyst's table, 07 is 7 on the scoresheet\n"
        "away, known as: 9 is 09 in the analyst's table\n", "")
    # Said again it changes nothing, and nothing is written.
    before = path.read_bytes()
    assert roster("--known-as", "scoresheet", "home:22=52") == (
        DONE, "the roster says that already: nothing is written\n", "")
    assert path.read_bytes() == before
    # Another number for a player who has one; a second source beside the first.
    assert roster("--known-as", "scoresheet", "home:22=25", "--known-as", "analyst", "home:22=2")[0] == DONE
    assert players("home")[2] == {"number": "22", "known_as": {"scoresheet": "25", "analyst": "2"}}
    # Taken away: with nothing after the =, or with the number he wears.
    assert roster("--known-as", "scoresheet", "home:22=")[0] == DONE
    assert players("home")[2] == {"number": "22", "known_as": {"analyst": "2"}}
    assert roster("--known-as", "analyst", "home:22=22")[0] == DONE
    assert players("home")[2] == {"number": "22"}
    assert roster("--known-as", "analyst", "home:22=") == (
        DONE, "the roster says that already: nothing is written\n", "")
    # A side typed again keeps what a source calls a player whose number stays.
    assert roster("--set", "home=07,4,g31")[0] == DONE
    assert players("home") == [{"number": "07", "known_as": {"scoresheet": "7"}}, {"number": "4"},
                               {"number": "31", "role": "goalie", "known_as": {"analyst": "1"}}], players("home")

    # What is refused, and leaves the roster as it is.
    before = path.read_bytes()
    assert roster("--known-as", "scoresheet", "home:17=9") == (
        MISSING, "", "hstream-shifts roster: the roster's home side holds no number 17\n")
    assert roster("--known-as", "scoresheet", "home:4=7") == (
        REFUSED, "", "hstream-shifts roster: the roster knows home:07 by 7 there already, and home:4 cannot be known "
        "by the same number\n")
    assert roster("--known-as", "analyst", "home:4=7")[0] == DONE
    assert roster("--known-as", "analyst", "home:4=")[0] == DONE
    usage = base.usage_of(base.ROSTER)
    how = ("--known-as is SOURCE SIDE:NUMBER=OTHER, such as scoresheet home:22=52: SOURCE is scoresheet or analyst, "
           "OTHER the one or two digits that source lists the player under, and nothing after the = takes the entry "
           "away")
    before = path.read_bytes()
    for arguments, said in (
            (("--known-as",), how), (("--known-as", "scoresheet"), how),
            (("--known-as", "league", "home:4=7"), how), (("--known-as", "scoresheet", "home:4"), how),
            (("--known-as", "scoresheet", "4=7"), how), (("--known-as", "scoresheet", "guests:4=7"), how),
            (("--known-as", "scoresheet", "home:4=u1"), how), (("--known-as", "scoresheet", "home:4=123"), how),
            (("--known-as", "scoresheet", "home:4=SOMEBODY"), how),
            (("--known-as", "scoresheet", "home:4=-1"), how), (("--known-as", "scoresheet", "home:4=1."), how),
            (("--known-as", "scoresheet", "home:4= 1"), how), (("--known-as", "scoresheet", "home:4=+1"), how),
            (("--known-as", "scoresheet", "home:4=7", "--known-as", "analyst"), how),
            (("--", "--known-as", "scoresheet", "home:4=7"), "roster takes a game directory"),
            (("--suggest", "--known-as", "scoresheet", "home:4=7"),
             "--suggest prints the numbers a scan read and writes nothing: it goes with --run N alone")):
        result = games.run("roster", game, *arguments)
        assert result.returncode == USAGE and result.stdout == "", (arguments, result)
        assert result.stderr == f"hstream-shifts roster: {said}\n" + usage, (arguments, result.stderr)
    assert path.read_bytes() == before


def main(tool, maker, baseline, schema):
    # A tool that went wrong could write without end: no file here is larger than a few megabytes.
    resource.setrlimit(resource.RLIMIT_FSIZE, (1 << 26, 1 << 26))
    with tempfile.TemporaryDirectory(dir=os.environ.get("TEST_TMPDIR")) as directory:
        games = base.Games(tool, Path(directory), baseline, schema)
        sheets(games, maker)
        sheet_usage(games, maker)
        round_trip(games, maker)
        printed(games, maker)
        one_row(games, maker)
        sheet_refusals(games, maker)
        saved_after_the_name(games, maker)
        full_corrections(games, maker)
        rows(games, maker)
        known_as(games)


if __name__ == "__main__":
    # A failed expectation ends the test with a status, not the interpreter with an exception.
    try:
        main(*(Path(argument).resolve() for argument in sys.argv[1:5]))
    except Exception:  # pylint: disable=broad-except
        traceback.print_exc()
        sys.exit(1)
