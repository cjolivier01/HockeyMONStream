#!/usr/bin/env python3
"""Runs the built hstream-shifts where it finds shifts: `solve`, `detect` and `roster --suggest`.

On evidence written here, so on every host: the solver's made-up games (//src/libs/shifts:solver_cases_script)
as evidence files, of which the cases share one, `same_twice`: two teams of ten skaters, two lines each, four
minutes. With it an archive written by hand under the name its evidence states, and a roster typed with
`roster`. What `solve` takes and refuses with each exit status it can give, the list it writes with explicit
files and into a game, what the inventory then names, a solve stopped before it writes, a side nobody typed,
and then the way a person goes on: `list`, `list --review`, `correct`, `video`. A list's warnings name no
command, and the tool says under them how a command answers two; what `roster --suggest` prints is a result,
which fails where it cannot be written; evidence whose names no list can state is refused where it is opened;
and a solve whose list has its name where the flush of the shift directory fails says so, lists it and fails.

`detect` scans in the program the tool starts for a scan, hstream-shifts-scan, and solves in the tool's own
process. On every host, with a copy of the tool in a directory of its own: without the program `detect` ends
by the program's name with the status of something missing, and `solve` and `roster --suggest` work as they
do beside it; with a script of the program's name that stands in for it, what the scan is handed, a scan
that ends well and is followed by the solve, a scan's status that ends the detection, the scan as the tool's
child in the tool's process group, a stop sent to the tool alone, which is the scan's and the detection's,
a stop that finds the scan through, a stop that reaches the tool before it starts the scan, a tool that is
killed, and the standard input under --follow-stdin.

On the scan's made-up run (ShiftsToolTest.py: a telemetry database from the shipped schema, an archive this
host's ffmpeg encodes, a graph that stands in for the reader): `detect` on a game without a roster, which
scans, prints what the evidence suggests and ends with the status of something missing; `roster --suggest`;
the roster typed; `detect` again, which finds the scan done and solves; then `list`, `correct` and `video` on
the detected list; and a detection stopped while the real program scans. These cases say SKIPPED where the
host cannot scan, as the scan's own do; on a build that decodes no picture `detect` is held to the scan's
refusal there. And on every build, with the real program: `detect` of a game whose name is not UTF-8 ends
where its scan starts, with the scan's refusal, and leaves nothing.

Every game, player and number is made up.
"""

import errno
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import resource
import shutil
import signal
import sqlite3
import struct
import subprocess
import sys
import tempfile
import traceback
import types

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import ShiftsToolTest as base  # noqa: E402  pylint: disable=wrong-import-position

DONE, FAILED, USAGE, REFUSED, MISSING, TRY_LATER, CONFIGURATION, STOPPED = 0, 1, 64, 65, 69, 75, 78, 130

# The tables of an evidence file of version 1, as src/libs/shifts/ShiftEvidence.cpp makes them.
EVIDENCE_TABLES = """
CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID;
CREATE TABLE instants (k INTEGER PRIMARY KEY, frame INTEGER NOT NULL, sample_id INTEGER NOT NULL,
  pts_ns INTEGER NOT NULL, archive_pts_ns INTEGER NOT NULL, camera_left REAL, camera_top REAL,
  camera_width REAL, camera_height REAL, angle_deg REAL NOT NULL, looks INTEGER NOT NULL);
CREATE TABLE looks (k INTEGER NOT NULL, ordinal INTEGER NOT NULL, track_id INTEGER NOT NULL,
  class_id INTEGER NOT NULL, left REAL NOT NULL, top REAL NOT NULL, width REAL NOT NULL, height REAL NOT NULL,
  score REAL NOT NULL, source_height REAL NOT NULL, in_source INTEGER NOT NULL, inside_box REAL NOT NULL,
  velocity_x REAL, velocity_y REAL, velocity_dt REAL NOT NULL, speed_heights REAL, colour BLOB NOT NULL,
  PRIMARY KEY (k, ordinal)) WITHOUT ROWID;
CREATE TABLE reads (k INTEGER NOT NULL, ordinal INTEGER NOT NULL, reader TEXT NOT NULL, band TEXT NOT NULL,
  inside REAL NOT NULL, overlay INTEGER NOT NULL, text TEXT NOT NULL, confidence REAL NOT NULL,
  logit1 REAL, logit2 REAL, PRIMARY KEY (k, ordinal, reader, band)) WITHOUT ROWID;
CREATE TABLE tracks10 (sample_id INTEGER NOT NULL, ordinal INTEGER NOT NULL, pts_ns INTEGER NOT NULL,
  track_id INTEGER NOT NULL, class_id INTEGER NOT NULL, left REAL NOT NULL, top REAL NOT NULL,
  width REAL NOT NULL, height REAL NOT NULL, score REAL NOT NULL, PRIMARY KEY (sample_id, ordinal)) WITHOUT ROWID;
CREATE TABLE play (start_ns INTEGER PRIMARY KEY, end_ns INTEGER NOT NULL) WITHOUT ROWID;
CREATE TABLE periods (number INTEGER PRIMARY KEY, start_ns INTEGER NOT NULL, end_ns INTEGER NOT NULL) WITHOUT ROWID;
"""

RUN = "0f000000-0000-4000-8000-00000000000b"
ARCHIVE = "game-a-program_4k_output-with-audio-3.mp4"
DATABASE = "game-a_telemetry-3.db"
# The game time of the run's first sample: five minutes into the recording.
ORIGIN_MS = 300000
# The made-up game's first instant, which is the archive's first picture, lies a quarter of a second into the
# run's clock: the run's second s is this long after the origin.
FIRST_SAMPLE_MS = 250
HOME = "11,12,13,14,15,16,17,18,19,21"
AWAY = "31,32,33,34,35,36,37,38,39,41"
SOLVE = ("solve GAME [--run N] [--from TIME] [--to TIME]\n"
         "  hstream-shifts solve --evidence FILE --roster FILE --out FILE [--game-start TIME] [--from TIME] "
         "[--to TIME]")
DETECT = "detect GAME [--run N] [--work-dir DIR] [--game-id ID]"


def write_evidence(path, game, archive=None, origin=True, complete=True, frames_apart=15, periods=None, **more):
    """One of the solver's made-up games as an evidence file: every box 60 by 150 pixels of a canvas of 4000 by
    1000 that the Program camera shows whole, a read row where the stock reader read something, and one period
    from the first puck drop to the last whistle, or the `periods` given, each a (start_ns, end_ns)."""
    if path.exists():
        path.unlink()
    database = sqlite3.connect(path)
    assert database.execute("PRAGMA journal_mode=DELETE").fetchone()[0] == "delete"
    database.execute("PRAGMA application_id=%d" % 0x48534556)
    database.execute("PRAGMA user_version=1")
    database.executescript(EVIDENCE_TABLES)
    counts = {}
    for look in game["looks"]:
        counts[look[0]] = counts.get(look[0], 0) + 1
    database.executemany("INSERT INTO instants VALUES (?,?,?,?,?,0,0,4000,1000,0,?)",
                         [(k, frames_apart * k, frames_apart * k + 1, ns, ns, counts.get(k, 0))
                          for k, ns in enumerate(game["instants"])])
    reads = []
    for k, ordinal, track, left, top, colour, band, torso, _ in game["looks"]:
        database.execute("INSERT INTO looks VALUES (?,?,?,0,?,?,60,150,0.9,150,1,1,NULL,NULL,0,NULL,?)",
                         (k, ordinal, track, left / 4, top / 4, struct.pack("<69f", *(c / 1000 for c in colour))))
        for name, (text, confidence) in (("band", band), ("torso", torso)):
            if text:
                reads.append((k, ordinal, "stock", name, 1.0, 0, text, confidence / 1024, None, None))
    database.executemany("INSERT INTO reads VALUES (?,?,?,?,?,?,?,?,?,?)", reads)
    database.executemany("INSERT INTO tracks10 VALUES (?,?,?,?,0,?,?,60,150,0.9)",
                         [(sample, ordinal, ns, track, left / 4, top / 4)
                          for sample, ordinal, ns, track, left, top in game["tracks"]])
    database.executemany("INSERT INTO play VALUES (?,?)", game["play"])
    if periods is not None:
        database.executemany("INSERT INTO periods VALUES (?,?,?)",
                             [(number + 1, start, end) for number, (start, end) in enumerate(periods)])
    elif game["play"]:
        database.execute("INSERT INTO periods VALUES (1,?,?)", (game["play"][0][0], game["play"][-1][1]))
    bound = {
        "run.id": RUN, "game.id": "game-a", "database.name": DATABASE, "run.samples": "12400",
        "run.frame_period_ns": "16683333", "canvas.width": "4000", "canvas.height": "1000",
        "reader.stock": "made-up", "band.torso": "made-up", "band.band": "made-up",
        "scanner.version": "scan-1", "play.model": "play-v1",
        "offset.left_ns": "18227309", "offset.right_ns": "0",
    }
    if origin:
        bound["origin.ns"] = str(ORIGIN_MS * 1000000)
        bound["origin.source"] = "launch.start-time-ns"
    if archive is not None:
        bound.update({"archive.name": archive.name, "archive.size": str(archive.stat().st_size),
                      "archive.frames": "6300", "archive.route": "program_4k", "archive.pairing": "name",
                      "archive.width": "2000", "archive.height": "500"})
    bound.update(more)
    rows = dict(bound)
    rows["binding"] = "".join(key + "\n" for key in sorted(bound))
    rows["tracks"] = "1"
    if complete:
        rows["complete"] = "1"
    database.executemany("INSERT INTO meta VALUES (?,?)", sorted(rows.items()))
    database.commit()
    database.close()
    return path


def progress(text):
    """The progress lines of a solve's output as (done, total), and its other lines."""
    steps, others = [], []
    for line in text.splitlines():
        step = re.fullmatch(r"HSTREAM_SHIFTS stage=solve done=(\d+) total=(\d+)", line)
        if step:
            steps.append((int(step.group(1)), int(step.group(2))))
        else:
            others.append(line)
    return steps, others


class Solves:
    """What the solve cases share: the made-up game, its evidence, an archive under the name the evidence
    states, and the games the tool is run on."""

    def __init__(self, games, maker, cases):
        self.games = games
        self.maker = maker
        self.cases = cases
        self.root = games.root / "solves"
        self.root.mkdir()
        self.game = cases.make_game(**cases.GAMES["same_twice"])
        # Three and a half minutes of pictures, 30 a second, a key picture every third of a second.
        self.archive = self.root / ARCHIVE
        subprocess.run([str(maker), "h264", str(self.archive), "6300", "index-first"], check=True, timeout=60)
        self.evidence = write_evidence(self.root / "shifts-3.evidence", self.game, self.archive)
        # The same teams over ten minutes, for what needs a number to show again and again.
        self.long = write_evidence(self.root / "long.evidence", cases.make_game(seed=6, minutes=10))
        # The same ten minutes with 45 more numbers read once each: more numbers than a summary names.
        many = cases.make_game(seed=6, minutes=10)
        for i in range(45):
            k, ordinal, track, left, top, colour, band, _, last = many["looks"][7 * i]
            many["looks"][7 * i] = (k, ordinal, track, left, top, colour, band, (str(50 + i), 1000), last)
        self.many = write_evidence(self.root / "many.evidence", many)
        self.shipped = (games.shipped / "baseline.yaml").read_text()

    def roster(self, home=HOME, away=AWAY, own="home"):
        """A roster's file, typed with the tool into a game of its own."""
        game = self.games.new()
        sides = [word for side, players in (("home", home), ("away", away)) if players is not None
                 for word in ("--set", f"{side}={players}")]
        result = self.games.run("roster", game, *sides, *(["--own", own] if own else []))
        assert result.returncode == DONE, result
        return game / "_hockeymon" / "shifts" / "roster.json"

    def new_game(self, home=HOME, away=AWAY, evidence=None, name="shifts-3.evidence", archive=True):
        """A game that holds the run's archive, its evidence and a roster."""
        game = self.games.new()
        if archive:
            os.link(self.archive, game / ARCHIVE)
        if home is not None or away is not None:
            sides = [word for side, players in (("home", home), ("away", away)) if players is not None
                     for word in ("--set", f"{side}={players}")]
            result = self.games.run("roster", game, *sides, "--own", "home")
            assert result.returncode == DONE, result
        shifts = game / "_hockeymon" / "shifts"
        shifts.mkdir(parents=True, exist_ok=True)
        if name:
            shutil.copyfile(evidence or self.evidence, shifts / name)
        return game

    def baseline(self, *changes):
        """A configuration root whose baseline is the shipped one with keys changed or taken out."""
        text = self.shipped
        for path, value in changes:
            text = base.changed(text, path, value)
        return self.games.config(text)


def solved_lines(result, evidence, where, skaters=20, shifts=30, inferred=0, candidates=4, revision=1):
    """Holds what a solve that ended well said, and gives its lines after the first. A count that is None is
    whatever the solve counted."""
    assert result.returncode == DONE and result.stderr == "", result
    steps, lines = progress(result.stdout)
    # A line before each of the solver's four steps, and one when the last is through.
    assert steps == [(0, 4), (1, 4), (2, 4), (3, 4), (4, 4)], steps

    def counted(value, one):
        # One of a thing is said as one; a count that is None is whatever the solve counted.
        return rf"(?:1 {one}|\d+ {one}s)" if value is None else f"{value} {one}" + ("" if value == 1 else "s")

    assert re.fullmatch(
        re.escape(f"solved {evidence} with the roster of revision {revision}: ") + counted(skaters, "skater") + ", " +
        counted(shifts, "shift") + " of which " + (r"\d+" if inferred is None else str(inferred)) +
        " without a read, " + counted(candidates, "candidate") + ": " + re.escape(str(where)), lines[0]), lines[0]
    took = re.fullmatch(r"reading the evidence took \d+\.\d s, the solve \d+\.\d s; peak memory (\d+\.\d) MB",
                        lines[-1])
    # The process holds megabytes: a peak of nothing is a count nobody took.
    assert took and 5 < float(took.group(1)) < 4000, lines[-1]
    return lines[1:-1]


def check_list(document, evidence_name, evidence_file, roster_file):
    """What every list a solve of the made-up game wrote has to hold."""
    assert document["schema"] == "hstream-shifts-v1" and document["game_id"] == "game-a", document["schema"]
    assert document["bounds"] == "stay" and document["play_source"] == "telemetry", document["bounds"]
    assert re.fullmatch(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ", document["created_utc"]), document["created_utc"]
    source = document["source"]
    assert (source["kind"], source["database"], source["run_id"], source["sample_count"]) == (
        "detected", DATABASE, RUN, 12400), source
    assert source["evidence"] == {
        "name": evidence_name, "sha256": hashlib.sha256(evidence_file.read_bytes()).hexdigest(),
        "looks": len(sqlite3.connect(evidence_file).execute("SELECT 1 FROM looks").fetchall())}, source["evidence"]
    generator = source["generator"]
    assert (generator["revision"], generator["solver"], generator["scanner"], generator["play_model"]) == (
        "solve-1", "solver-v1", 1, "play-v1"), generator
    assert re.fullmatch("[0-9a-f]{64}", generator["parameters_sha256"]), generator
    # The roster's hash: the numbers with their roles and whether they are dressed, home before away.
    roster = json.loads(roster_file.read_text())
    lines = "hstream-shift-roster-numbers-v1\n"
    for side in ("home", "away"):
        for player in sorted(roster["teams"].get(side, {}).get("players", []), key=lambda player: player["number"]):
            lines += "%s %s %s %s\n" % (side, player["number"], player.get("role", "skater"),
                                        "dressed" if player.get("dressed", True) else "not-dressed")
    assert generator["roster_sha256"] == hashlib.sha256(lines.encode()).hexdigest(), generator
    assert document["clock"]["origin_ns"] == ORIGIN_MS * 1000000, document["clock"]
    assert document["clock"]["frame_rate"] == [60000, 1001], document["clock"]
    assert (document["clock"]["left_offset_ns"], document["clock"]["right_offset_ns"]) == (18227309, 0)
    # The play and the period of the made-up game, in game time.
    at = lambda second: ORIGIN_MS + second * 1000 - FIRST_SAMPLE_MS  # noqa: E731
    assert document["play"] == [[at(10), at(60)], [at(80), at(130)], [at(150), at(200)]], document["play"]
    assert document["periods"] == [{"number": 1, "start_ms": at(10), "end_ms": at(200)}], document["periods"]
    for player in document["players"]:
        before = None
        for shift in player["shifts"]:
            # Whole seconds of the run's clock, in game time; a shift does not begin before the run does.
            assert shift["start_ms"] == ORIGIN_MS or (shift["start_ms"] - at(0)) % 1000 == 0, shift
            assert (shift["end_ms"] - at(0)) % 1000 == 0 and shift["end_ms"] - shift["start_ms"] >= 4750, shift
            assert before is None or before < shift["start_ms"], shift
            before = shift["end_ms"]
            assert 0 <= shift["confidence"] <= 1 and shift["inferred"] == (shift["reads"] == 0), shift
            assert round(shift["confidence"], 3) == shift["confidence"], shift
            if "best_look" in shift:
                look = shift["best_look"]
                assert shift["start_ms"] <= look["time_ms"] < shift["end_ms"] and look["text"] == player["number"]
                assert look["box"][2:] == [60, 150] and look["archive_box"][2:] == [30, 75], look


def numbers(document, side):
    return [player["number"] for player in document["players"] if player["side"] == side]


def shifts_in(document):
    return sum(len(player["shifts"]) for player in document["players"])


def solve_usage(made):
    usage = base.usage_of(SOLVE)
    takes = "solve takes a game directory, or --evidence FILE --roster FILE --out FILE"
    together = "--evidence FILE, --roster FILE and --out FILE go together: a solve without a game takes all three"
    one = ("a solve takes a game directory, with --run N where it has more than one run's evidence, or the three "
           "files and no game")
    game = made.new_game()
    roster = game / "_hockeymon" / "shifts" / "roster.json"
    files = ("--evidence", made.evidence, "--roster", roster, "--out", made.root / "never.json")
    for words, said in (
            ((), takes), ((game, game), takes),
            (("--evidence", made.evidence), together), (("--out", "x.json", "--roster", roster), together),
            (("--roster", roster), together), (("--out", "x.json"), together),
            (("--evidence", made.evidence, "--out", "x.json"), together),
            (("--evidence", made.evidence, "--roster", roster), together),
            ((game, *files), one), ((*files, "--run", "3"), one),
            (("--evidence", "", "--roster", roster, "--out", "x.json"),
             "--evidence, --roster and --out each name a file"),
            (("--evidence", made.evidence, "--roster", "", "--out", "x.json"),
             "--evidence, --roster and --out each name a file"),
            (("--evidence", made.evidence, "--roster", roster, "--out", ""),
             "--evidence, --roster and --out each name a file"),
            ((game, "--run", "three"), "--run is a run's number"),
            ((game, "--game-start", "5:00"),
             "--game-start goes with --evidence: the evidence a scan left in a game states where its run begins"),
            ((*files, "--game-start", "soon"), "--game-start is a game time: [[H:]MM:]SS[.mmm]"),
            ((game, "--from", "25:00:00"), "--from is a game time: [[H:]MM:]SS[.mmm]"),
            ((game, "--to", "x"), "--to is a game time: [[H:]MM:]SS[.mmm]"),
            ((game, "--from", "10:00", "--to", "10:00"), "--to is a game time after --from"),
            ((game, "--shifts", "x"), "unknown option --shifts"),
            ((game, "--run", "3", "--run", "4"), "--run is given twice")):
        result = made.games.run("solve", *words)
        assert (result.returncode, result.stdout) == (USAGE, ""), (words, result)
        assert result.stderr == f"hstream-shifts solve: {said}\n" + usage, (words, result.stderr)
    assert not (made.root / "never.json").exists() and base.tree(game / "_hockeymon" / "shifts") == [
        ".lock", "roster.json", "shifts-3.evidence", "work"], base.tree(game / "_hockeymon")
    result = made.games.run("solve", "--help")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert result.stdout == usage + ("Finds each player's shifts from a run's evidence and the game's roster, and "
                                     "writes them as the run's list.\n"), result.stdout
    usage = f"Usage: hstream-shifts {DETECT} [--no-wait] [--follow-stdin]\n"
    for words, said in (((), "detect takes a game directory"), ((game, game), "detect takes a game directory"),
                        ((game, "--run", "x"), "--run is a run's number"),
                        ((game, "--restart"), "unknown option --restart")):
        result = made.games.run("detect", *words)
        assert (result.returncode, result.stdout) == (USAGE, ""), (words, result)
        assert result.stderr == f"hstream-shifts detect: {said}\n" + usage, (words, result.stderr)
    result = made.games.run("detect", "-h")
    assert (result.returncode, result.stderr) == (DONE, ""), result
    assert result.stdout == usage + ("Scans a finished run and solves it; for a game without a roster it prints the "
                                     "numbers to type one from.\n"), result.stdout


def solve_by_files(made):
    """A solve without a game: an evidence file, a roster's file and where the list goes."""
    roster = made.roster()
    out = made.root / "explicit.json"
    result = made.games.run("solve", "--evidence", made.evidence, "--roster", roster, "--out", out)
    lines = solved_lines(result, "shifts-3.evidence", out)
    home = re.fullmatch(r"home: 10 skaters, (\d+) shifts; fewer than five named in 0\.0% of the play", lines[0])
    away = re.fullmatch(r"away: 10 skaters, (\d+) shifts; fewer than five named in 0\.0% of the play", lines[1])
    assert home and away and int(home.group(1)) + int(away.group(1)) == 30 and len(lines) == 2, lines
    document = json.loads(out.read_text())
    check_list(document, "shifts-3.evidence", made.evidence, roster)
    assert numbers(document, "home") == HOME.split(",") and numbers(document, "away") == AWAY.split(","), document
    assert shifts_in(document) == 30 and sum(len(p.get("candidates", [])) for p in document["players"]) == 4
    assert all("best_look" in shift for player in document["players"] for shift in player["shifts"]), "a look a shift"
    assert document["source"]["archive"] == {
        "name": ARCHIVE, "route": "program_4k", "pairing": "name", "frames": 6300,
        "size": made.archive.stat().st_size, "start_time_ms": ORIGIN_MS, "width": 2000, "height": 500}
    assert set(document["teams"]) == {"home", "away"} and "warnings" not in document, document.get("warnings")
    for side in ("home", "away"):
        team = document["teams"][side]
        assert team["matched_numbers"] == 10 and len(team["sweater_rgb"]) == 3, team
        assert team["decided_by"].startswith("the colour of the sweaters, learnt in this game"), team
    # Nothing is left beside the list, and the same solve again writes the same list but for when it was made.
    assert sorted(path.name for path in made.root.iterdir() if path.name.startswith("explicit")) == ["explicit.json"]
    again = made.games.run("solve", "--evidence", made.evidence, "--roster", roster, "--out", out)
    assert again.returncode == DONE, again
    second = json.loads(out.read_text())
    second["created_utc"] = document["created_utc"]
    assert second == document, "the same solve twice"
    # The most memory a solve says it held is what the kernel counted for the process, in megabytes of a
    # million bytes: the count the kernel gives when the process has ended is no lower and hardly higher.
    process = made.games.start("solve", "--evidence", made.evidence, "--roster", roster, "--out", out)
    said, errors = process.stdout.read(), process.stderr.read()
    _, status, usage = os.wait4(process.pid, 0)
    process.returncode = os.waitstatus_to_exitcode(status)
    process.stdout.close()
    process.stderr.close()
    assert (process.returncode, errors) == (DONE, ""), (process.returncode, errors)
    peak = re.search(r"; peak memory (\d+\.\d) MB$", said.splitlines()[-1])
    counted = usage.ru_maxrss * 1024 / 1e6
    assert peak and counted - 1.0 <= float(peak.group(1)) <= counted + 0.06, (said.splitlines()[-1], counted)

    # What is missing ends with the status of something missing, and what cannot be read is refused.
    gone = made.root / "no-such-file"
    result = made.games.run("solve", "--evidence", gone, "--roster", roster, "--out", made.root / "x.json")
    assert (result.returncode, result.stdout) == (MISSING, "") and result.stderr.startswith(
        f"hstream-shifts solve: {gone} is not there"), result
    result = made.games.run("solve", "--evidence", made.evidence, "--roster", gone, "--out", made.root / "x.json")
    assert (result.returncode, result.stdout, result.stderr) == (
        MISSING, "", f"hstream-shifts solve: {gone} is not there: --roster names a roster's file\n"), result
    result = made.games.run("solve", "--evidence", roster, "--roster", roster, "--out", made.root / "x.json")
    assert (result.returncode, result.stdout) == (REFUSED, ""), result
    assert "is not a shift evidence file" in result.stderr, result
    unfinished = write_evidence(made.root / "unfinished.evidence", made.game, made.archive, complete=False)
    result = made.games.run("solve", "--evidence", unfinished, "--roster", roster, "--out", made.root / "x.json")
    assert (result.returncode, result.stdout) == (REFUSED, "") and result.stderr.endswith(
        "unfinished.evidence is not complete: the scan that wrote it did not finish\n"), result
    result = made.games.run(
        "solve", "--evidence", made.evidence, "--roster", made.evidence, "--out", made.root / "x.json")
    assert (result.returncode, result.stdout, result.stderr) == (
        REFUSED, "", f"hstream-shifts solve: {made.evidence} is larger than a game's roster (65536 bytes at most)\n"), (
            result)
    scribble = made.root / "scribble.json"
    scribble.write_text("no roster")
    result = made.games.run("solve", "--evidence", made.evidence, "--roster", scribble, "--out", made.root / "x.json")
    assert (result.returncode, result.stdout) == (FAILED, "") and result.stderr.startswith(
        f"hstream-shifts solve: {scribble}: is not JSON: "), result
    # An evidence file that may not be read: the failure is the file's own, said once.
    if os.geteuid() != 0:
        locked = made.root / "locked.evidence"
        shutil.copyfile(made.evidence, locked)
        locked.chmod(0)
        result = made.games.run("solve", "--evidence", locked, "--roster", roster, "--out", made.root / "x.json")
        locked.chmod(0o600)
        assert (result.returncode, result.stdout, result.stderr) == (
            FAILED, "", f"hstream-shifts solve: {locked}: Permission denied\n"), result
    # An evidence file that changes while a solve reads it, as a scan that publishes it anew changes it: the
    # list would name one file's hash and hold another's shifts, so the solve ends and says to solve again.
    # First a file whose time of change moves on all the while, by a part of a second and then by whole
    # seconds, then one that is replaced all the while by a copy of itself with its own times, which is
    # another file of the same size and time.
    moving = made.root / "moving.evidence"
    changed = f"hstream-shifts solve: {moving} changed while it was read: a scan published it anew. Solve again\n"

    def touched(stop, step=1000):
        when = 10 ** 18
        while not stop.is_set():
            when += step
            os.utime(moving, ns=(when, when))

    def touched_by_seconds(stop):
        touched(stop, 10 ** 9)

    def replaced(stop):
        copy = made.root / "moving.copy"
        while not stop.is_set():
            shutil.copy2(moving, copy)
            os.replace(copy, moving)

    for changing in (touched, touched_by_seconds, replaced):
        shutil.copyfile(made.evidence, moving)
        stop = base.threading.Event()
        changer = base.threading.Thread(target=changing, args=(stop,))
        changer.start()
        try:
            # A solve that reads between two changes finds nothing changed and solves: one that meets a
            # change comes within a few tries.
            results = []
            while len(results) < 40 and (not results or results[-1].returncode == DONE):
                results.append(made.games.run(
                    "solve", "--evidence", moving, "--roster", roster, "--out", made.root / "moved.json"))
        finally:
            stop.set()
            changer.join()
        assert all((result.returncode, result.stderr) == (DONE, "") for result in results[:-1]), (
            changing.__name__, results)
        assert (results[-1].returncode, results[-1].stdout, results[-1].stderr) == (TRY_LATER, "", changed), (
            changing.__name__, results[-1])
    # A roster that lists nobody, and one the solver cannot take.
    nobody = made.roster(home=None, away=None)
    result = made.games.run("solve", "--evidence", made.evidence, "--roster", nobody, "--out", made.root / "x.json")
    assert (result.returncode, result.stdout, result.stderr) == (
        MISSING, "", "hstream-shifts solve: The roster lists no player of either side: `hstream-shifts roster GAME "
        "--set SIDE=LIST` types a side, and `roster GAME --suggest` prints the numbers the evidence shows\n"), result
    twice = made.roster(home="7,07,11")
    result = made.games.run("solve", "--evidence", made.evidence, "--roster", twice, "--out", made.root / "x.json")
    assert (result.returncode, result.stdout, result.stderr) == (
        REFUSED, "", "hstream-shifts solve: The roster lists home:7 and home:07 as dressed: a read cannot tell the "
        "two apart, so they are one number to the solver. Mark one of them as not dressed, or take it out\n"), result
    # A directory that is not there to write into.
    result = made.games.run("solve", "--evidence", made.evidence, "--roster", roster, "--out", gone / "x.json")
    assert result.returncode == FAILED and result.stderr.startswith(
        f"hstream-shifts solve: {gone / 'x.json'} cannot be made: "), result
    assert not (made.root / "x.json").exists() and not gone.exists()
    # A list that cannot be put in its place, and one the file system does not take whole: the failure is
    # said, and nothing half written is left beside the place.
    held = made.root / "held"
    (held / "x.json").mkdir(parents=True)
    result = made.games.run("solve", "--evidence", made.evidence, "--roster", roster, "--out", held / "x.json")
    assert (result.returncode, result.stderr) == (
        FAILED, f"hstream-shifts solve: {held / 'x.json'} cannot be put in its place: Is a directory\n"), result
    assert os.listdir(held) == ["x.json"] and os.listdir(held / "x.json") == [], os.listdir(held)

    def small_files():
        # A file may grow to a thousand bytes, and the signal that says so is not taken.
        base.signal.signal(base.signal.SIGXFSZ, base.signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (1000, 1000))

    result = made.games.run("solve", "--evidence", made.evidence, "--roster", roster, "--out", held / "y.json",
                            preexec_fn=small_files)
    assert (result.returncode, result.stderr) == (
        FAILED, f"hstream-shifts solve: {held / 'y.json'} cannot be written: File too large\n"), result
    assert os.listdir(held) == ["x.json"], os.listdir(held)

    # An evidence that does not state where its run begins needs a person's word for it.
    unplaced = write_evidence(made.root / "unplaced.evidence", made.game, made.archive, origin=False)
    result = made.games.run("solve", "--evidence", unplaced, "--roster", roster, "--out", made.root / "x.json")
    assert (result.returncode, result.stdout, result.stderr) == (
        REFUSED, "", "hstream-shifts solve: The evidence does not state the game time at which its run begins: say "
        "it with --game-start TIME\n"), result
    placed = made.root / "placed.json"
    result = made.games.run(
        "solve", "--evidence", unplaced, "--roster", roster, "--out", placed, "--game-start", "5:00")
    assert result.returncode == DONE, result
    document_placed = json.loads(placed.read_text())
    assert document_placed["clock"]["origin_source"] == "person" and document_placed["play"] == document["play"]
    assert base.shifts_of(document_placed) == base.shifts_of(document), "the same shifts with a person's start"
    # A run that begins the game: a start of 0 is a start.
    result = made.games.run("solve", "--evidence", unplaced, "--roster", roster, "--out", placed, "--game-start", "0")
    assert result.returncode == DONE, result
    from_zero = json.loads(placed.read_text())
    assert from_zero["clock"] == {**document_placed["clock"], "origin_ns": 0}, from_zero["clock"]
    assert from_zero["play"][0] == [document["play"][0][0] - ORIGIN_MS, document["play"][0][1] - ORIGIN_MS]
    result = made.games.run("solve", "--evidence", made.evidence, "--roster", roster, "--out", made.root / "x.json",
                            "--game-start", "4:00")
    assert result.returncode == REFUSED and result.stderr.startswith(
        "hstream-shifts solve: The evidence states that its run begins at 300000000000 ns of the game "
        "(launch.start-time-ns), and the start that was given is 240000000000 ns"), result

    # One game time alone: from it on, or up to it. A time before the run holds nothing of it.
    result = made.games.run("solve", "--evidence", made.evidence, "--roster", roster, "--out", placed,
                            "--from", "5:10")
    assert result.returncode == DONE, result
    later = json.loads(placed.read_text())
    assert all(shift["start_ms"] >= 310000 for player in later["players"] for shift in player["shifts"])
    assert later["play"][0][0] >= 310000 and later["play"][-1] == document["play"][-1], later["play"]
    # A day is the latest game time there is, and it is one: up to it is the whole run.
    result = made.games.run("solve", "--evidence", made.evidence, "--roster", roster, "--out", placed,
                            "--to", "24:00:00")
    assert result.returncode == DONE and result.stderr == "", result
    assert base.shifts_of(json.loads(placed.read_text())) == base.shifts_of(document), "up to a day of the game"
    result = made.games.run("solve", "--evidence", made.evidence, "--roster", roster, "--out", placed,
                            "--to", "24:00:00.001")
    assert (result.returncode, result.stdout) == (USAGE, "") and result.stderr.startswith(
        "hstream-shifts solve: --to is a game time: [[H:]MM:]SS[.mmm]\n"), result
    result = made.games.run("solve", "--evidence", made.evidence, "--roster", roster, "--out", placed, "--to", "0")
    assert (result.returncode, result.stdout) == (REFUSED, ""), result
    assert re.fullmatch(r"hstream-shifts solve: The evidence holds nothing between the two game times: its run lies "
                        r"from 00:05:00\.000 to 00:\d\d:\d\d\.\d\d\d of the game\n", result.stderr), result.stderr

    # Between two game times: what lies outside is left out, and the list says so.
    part = made.root / "part.json"
    result = made.games.run("solve", "--evidence", made.evidence, "--roster", roster, "--out", part,
                            "--from", "6:10", "--to", "7:45")
    assert result.returncode == DONE and result.stderr == "", result
    assert ("warning: solved between two game times a person gave: what the evidence holds outside them was left "
            "out") in result.stdout.splitlines(), result.stdout
    cut = json.loads(part.read_text())
    # The run's seconds 70.25 to 165.25: the second stretch of play whole, and the third up to the end. The
    # period goes on beyond both game times and is cut at each.
    assert cut["play"] == [[300000 + 80000 - 250, 300000 + 130000 - 250], [300000 + 150000 - 250, 465000]], cut["play"]
    assert cut["periods"] == [{"number": 1, "start_ms": 370000, "end_ms": 465000}], cut["periods"]
    assert 0 < shifts_in(cut) < 30 and cut["warnings"] == [
        "solved between two game times a person gave: what the evidence holds outside them was left out"], (
            cut["warnings"])
    assert all(370000 <= shift["start_ms"] < shift["end_ms"] <= 465000
               for player in cut["players"] for shift in player["shifts"]), base.shifts_of(cut)
    assert any(shift["start_ms"] == 370000 for player in cut["players"] for shift in player["shifts"])

    # A run whose origin is a frame's time, as a launch states the time of its first pair: no bound of the play
    # is a whole millisecond of game time then, and the list states each to the nearest. A solve from a whistle
    # as the list states it, and one up to a puck drop, is a solve like another: the piece of play shorter than
    # a millisecond that such a game time cuts off, and the period that piece is all of, are left out of the
    # list, and the solver is not given them. The origins are 10,250 and 10,270 frames of 1001/60000 s, a sixth
    # of a millisecond above a millisecond and a sixth below one. Two periods here, the first stretch of play
    # and the other two: the whistle ends the first and the puck drop begins the second, so nothing else of the
    # evidence lies at either cut, and each solve is the solve of the run's twin, the same evidence at the whole
    # millisecond its game times round to, where the same game time cuts at the whistle, or the puck drop,
    # itself.
    def game_time(ms):
        return "%d:%02d:%02d.%03d" % (ms // 3600000, ms // 60000 % 60, ms // 1000 % 60, ms % 1000)

    def solved(listed):
        """What of a list does not depend on its evidence file's name and bytes, or on its origin."""
        return {member: listed.get(member) for member in ("players", "unnamed", "play", "periods", "teams",
                                                          "warnings")}

    stretches = made.game["play"]
    two_periods = [(stretches[0][0], stretches[0][1]), (stretches[1][0], stretches[-1][1])]
    for origin in (171004166666, 171337833333):
        rounded = (origin + 500000) // 1000000 * 1000000
        framed, twin = (
            write_evidence(made.root / f"{name}-{origin}.evidence", made.game, made.archive, periods=two_periods, **{
                "origin.ns": str(begins), "origin.source": "launch.first-sample-time-ns"})
            for name, begins in (("framed", origin), ("twin", rounded)))
        out, twin_out = made.root / f"framed-{origin}.json", made.root / f"twin-{origin}.json"
        result = made.games.run("solve", "--evidence", framed, "--roster", roster, "--out", out)
        assert result.returncode == DONE and result.stderr == "", result
        whole = json.loads(out.read_text())
        assert len(whole["play"]) == 3 and len(whole["periods"]) == 2 and whole["clock"]["origin_ns"] == origin, (
            whole["play"], whole["periods"])
        result = made.games.run("solve", "--evidence", twin, "--roster", roster, "--out", twin_out)
        assert result.returncode == DONE and result.stderr == "", result
        whole_twin = json.loads(twin_out.read_text())
        assert whole_twin["clock"]["origin_ns"] == rounded != origin and solved(whole_twin) == solved(whole), (
            origin, "the twin's whole list")
        first_whistle, second_drop = whole["play"][0][1], whole["play"][1][0]
        assert (first_whistle, second_drop) == (whole["periods"][0]["end_ms"], whole["periods"][1]["start_ms"])
        for option, at, play, period in (("--from", first_whistle, whole["play"][1:], whole["periods"][1]),
                                         ("--to", second_drop, whole["play"][:1], whole["periods"][0])):
            result = made.games.run("solve", "--evidence", framed, "--roster", roster, "--out", out,
                                    option, game_time(at))
            assert (result.returncode, result.stderr) == (DONE, ""), (origin, option, result)
            listed = json.loads(out.read_text())
            assert listed["play"] == play and 0 < shifts_in(listed) < 30, (origin, option, listed["play"])
            # The period on this side of the game time, whole, and nothing of the other.
            assert listed["periods"] == [period], (origin, option, listed["periods"])
            result = made.games.run("solve", "--evidence", twin, "--roster", roster, "--out", twin_out,
                                    option, game_time(at))
            assert (result.returncode, result.stderr) == (DONE, ""), (origin, option, result)
            assert solved(json.loads(twin_out.read_text())) == solved(listed), (
                origin, option, "the solve of the twin", base.shifts_of(listed))

    # A period that goes on beyond the game time is cut there, and the piece is then play inside a period: given
    # it, decoder L would take it for a stretch of that period. The made-up game's one period, from the first
    # puck drop to the last whistle, at the origin a sixth of a millisecond below a millisecond: a solve up to a
    # puck drop as the list states it cuts the period a sixth of a millisecond after that puck drop on the run's
    # clock and leaves as much of the stretch the puck drop begins, and the twin's cut lies at the puck drop
    # itself. Nothing of the evidence lies after either cut, so with the piece out the solve is the solve of the
    # twin. Up to the second puck drop and up to the third.
    origin = 171337833333
    rounded = (origin + 500000) // 1000000 * 1000000
    framed, twin = (
        write_evidence(made.root / f"{name}-one-period.evidence", made.game, made.archive, **{
            "origin.ns": str(begins), "origin.source": "launch.first-sample-time-ns"})
        for name, begins in (("framed", origin), ("twin", rounded)))
    out, twin_out = made.root / "framed-one-period.json", made.root / "twin-one-period.json"
    result = made.games.run("solve", "--evidence", framed, "--roster", roster, "--out", out)
    assert result.returncode == DONE and result.stderr == "", result
    whole = json.loads(out.read_text())
    first_drop, last_whistle = whole["play"][0][0], whole["play"][-1][1]
    assert len(whole["play"]) == 3 and whole["periods"] == [
        {"number": 1, "start_ms": first_drop, "end_ms": last_whistle}], (whole["play"], whole["periods"])
    for drop in (1, 2):
        at = whole["play"][drop][0]
        # What each cut holds of the stretch the puck drop begins, on the run's clock: the twin's nothing.
        assert [at * 1000000 - begins + FIRST_SAMPLE_MS * 1000000 - stretches[drop][0]
                for begins in (origin, rounded)] == [166667, 0], (drop, at)
        result = made.games.run("solve", "--evidence", framed, "--roster", roster, "--out", out,
                                "--to", game_time(at))
        assert (result.returncode, result.stderr) == (DONE, ""), (drop, result)
        listed = json.loads(out.read_text())
        assert listed["play"] == whole["play"][:drop] and 0 < shifts_in(listed) < 30, (drop, listed["play"])
        # The period up to the game time, which is the puck drop as the list states it.
        assert listed["periods"] == [{"number": 1, "start_ms": first_drop, "end_ms": at}], (drop, listed["periods"])
        result = made.games.run("solve", "--evidence", twin, "--roster", roster, "--out", twin_out,
                                "--to", game_time(at))
        assert (result.returncode, result.stderr) == (DONE, ""), (drop, result)
        assert solved(json.loads(twin_out.read_text())) == solved(listed), (
            drop, "the solve of the twin of one period", base.shifts_of(listed))
    return document


def solve_in_a_game(made, by_files):
    """`solve GAME`: the game's evidence and its roster into the run's list, and then what a person does."""
    game = made.new_game()
    shifts = game / "_hockeymon" / "shifts"
    listed = shifts / "shifts-3.json"
    root_before = sorted(os.listdir(game))
    result = made.games.run("solve", game)
    lines = solved_lines(result, "shifts-3.evidence", listed)
    assert len(lines) == 2 and lines[0].startswith("home: 10 skaters, ") and lines[1].startswith("away: 10 skaters, ")
    # The game gained its list and nothing else, and the inventory names it with the producer `shifts`.
    assert sorted(os.listdir(game)) == root_before, os.listdir(game)
    assert base.tree(shifts) == [".lock", "roster.json", "shifts-3.evidence", "shifts-3.json", "work"], (
        base.tree(shifts))
    assert base.inventory(game) == [
        ("_hockeymon/shifts", "directory", "saved-state", "shifts"),
        ("_hockeymon/shifts/.lock", "file", "recovery", "shifts"),
        ("_hockeymon/shifts/roster.json", "file", "saved-state", "shifts"),
        ("_hockeymon/shifts/shifts-3.evidence", "file", "saved-state", "shifts"),
        ("_hockeymon/shifts/shifts-3.json", "file", "saved-state", "shifts"),
        ("_hockeymon/shifts/work", "directory", "temporary", "shifts")], base.inventory(game)
    document = json.loads(listed.read_text())
    check_list(document, "shifts-3.evidence", shifts / "shifts-3.evidence", shifts / "roster.json")
    # The same shifts as the solve by files gave: the same evidence and the same numbers.
    assert base.shifts_of(document) == base.shifts_of(by_files), "a game's solve and a solve by files"
    assert document["source"]["generator"]["parameters_sha256"] == by_files["source"]["generator"]["parameters_sha256"]

    # --run names the run; a run the game has no evidence of is missing.
    result = made.games.run("solve", game, "--run", "3")
    assert result.returncode == DONE and result.stderr == "", result
    result = made.games.run("solve", game, "--run", "4")
    assert (result.returncode, result.stdout, result.stderr) == (
        MISSING, "", f"hstream-shifts solve: {game} has no evidence of run 4: `hstream-shifts scan` reads a run's "
        "numbers into one\n"), result

    # What a person does next. `list` reads the detected list like any other.
    result = made.games.run("list", game)
    assert result.returncode == DONE and result.stderr == "", result
    said = result.stdout
    assert said.startswith(f"shifts-3: game game-a, detected in run {RUN} of {DATABASE}, made "), said
    assert f"the archive {ARCHIVE} begins at 00:05:00.000 of the game (launch.start-time-ns)\n" in said, said
    assert re.search(r"^home: sweaters #[0-9a-f]{6}, told apart by the colour of the sweaters, learnt in this game "
                     r"from the looks that read a number only one side's roster lists$", said, re.M), said
    assert len(re.findall(r"^  \d\d +\d shifts?, ", said, re.M)) == 20, said
    assert "periods estimated from the play (telemetry): 1 from 00:05:09.750 to 00:08:19.750\n" in said, said
    result = made.games.run("list", game, "--player", "home:11")
    assert result.returncode == DONE and result.stderr == "", result
    first = [shift for player in document["players"] if (player["side"], player["number"]) == ("home", "11")
             for shift in player["shifts"]]
    assert result.stdout.startswith("home:11 in shifts-3: %d shifts, " % len(first)), result.stdout
    assert len(re.findall(r"^ +\d+  period 1  ", result.stdout, re.M)) == len(first), result.stdout
    result = made.games.run("list", game, "--review", "5")
    assert result.returncode == DONE and result.stderr == "", result
    assert re.match(r"shifts-3: \d of \d+ shifts? for review, the least sure first\n", result.stdout), result.stdout
    assert "4 of 4 candidates, the surest first" in result.stdout, result.stdout
    result = made.games.run("list", game, "--json")
    summary = json.loads(result.stdout)
    assert (summary["list"], summary["source"], len(summary["players"])) == ("shifts-3", "detected", 20), summary

    # `correct` takes a word about a detected shift, and `list` then shows it.
    result = made.games.run("correct", game, "--player", "home:11", "--drop", "1")
    assert result.returncode == DONE, result
    assert result.stdout.startswith("shift 1 of home:11 in the list shifts-3: "), result.stdout
    result = made.games.run("list", game, "--player", "home:11")
    assert result.returncode == DONE and re.search(r"^ +1  .*dropped", result.stdout, re.M), result.stdout
    assert made.games.run("correct", game, "--undo").returncode == DONE

    # `video` cuts the player's shifts out of the run's archive, which the list names.
    result = made.games.run("video", game, "--player", "home:11")
    assert result.returncode == DONE, result
    videos = sorted(path.name for path in (game / "shifts").iterdir())
    assert videos == ["game-a-shifts-home-11-program_4k-3-v1.mp4",
                      "game-a-shifts-home-11-program_4k-3-v1.mp4.hstream-shift-video.json"], videos
    sidecar = json.loads((game / "shifts" / videos[1]).read_text())
    assert sidecar["list"] == {"name": "shifts-3.json",
                               "sha256": hashlib.sha256(listed.read_bytes()).hexdigest()}, sidecar["list"]
    assert len(sidecar["clips"]) == len(first) and sidecar["archive"]["name"] == ARCHIVE, sidecar["clips"]
    # A solve again replaces the list, and the video is then cut from the same shifts: nothing to do.
    result = made.games.run("solve", game)
    assert result.returncode == DONE, result
    assert base.shifts_of(json.loads(listed.read_text())) == base.shifts_of(document)
    assert sorted(os.listdir(game)) == sorted(root_before + ["shifts"]), os.listdir(game)
    return game


def solve_after_the_name(made):
    """A solve of a game whose list has its name, where the step after that fails: the flush of the shift
    directory, which is what makes the name last through a power cut. The list stands and the command says so,
    in the line `import` says of its list, lists it in the game's inventory and fails."""
    plain = made.new_game()
    assert made.games.run("solve", plain).returncode == DONE
    written = json.loads((plain / "_hockeymon" / "shifts" / "shifts-3.json").read_text())

    game = made.new_game()
    shifts = game / "_hockeymon" / "shifts"
    listed = shifts / "shifts-3.json"
    result = base.unflushed(made.games, game, "solve", game)
    assert (result.returncode, result.stderr) == (
        FAILED, f"hstream-shifts solve: {base.left_unflushed(listed)}\n"), result
    # The solve's steps were said; its summary, which is of a solve that ended well, is not.
    steps, lines = progress(result.stdout)
    assert steps == [(0, 4), (1, 4), (2, 4), (3, 4), (4, 4)] and lines == [], result.stdout
    document = json.loads(listed.read_text())
    assert {**document, "created_utc": ""} == {**written, "created_utc": ""}, "the list that stands is the solve's"
    assert base.tree(game) == base.tree(plain) and base.inventory(game) == base.inventory(plain), base.tree(game)
    assert ("_hockeymon/shifts/shifts-3.json", "file", "saved-state", "shifts") in base.inventory(game), (
        base.inventory(game))
    # `list` reads it, and the same solve again replaces it and ends well.
    assert made.games.run("list", game).returncode == DONE
    solved_lines(made.games.run("solve", game), "shifts-3.evidence", listed)
    # Where the inventory cannot be refreshed either, both are said, in one line: the list is there all the same.
    game = made.new_game()
    listed = game / "_hockeymon" / "shifts" / "shifts-3.json"
    # A directory in the place of the inventory's lock, which the roster's save left as a file.
    (game / "_hockeymon" / ".manifest.lock").unlink()
    (game / "_hockeymon" / ".manifest.lock").mkdir()
    result = base.unflushed(made.games, game, "solve", game)
    assert result.returncode == FAILED and result.stderr.startswith(
        f"hstream-shifts solve: {base.left_unflushed(listed)}. And the game's inventory could not be refreshed: "), (
            result)
    assert result.stderr.count("\n") == 1 and base.shifts_of(json.loads(listed.read_text())) == base.shifts_of(
        written), result


def solve_refusals(made):
    """What keeps a solve of a game from writing, each with its status; nothing is written."""
    # Evidence an earlier scan made of a run whose names are no text: a list could not state them, so the solve
    # refuses where it opens the evidence, in the words a scan of such a run is refused in, before it solves.
    for key, value, rule in (("archive.name", b"game-\xe9-program_4k_output-with-audio-3.mp4",
                              "source.archive.name must be UTF-8"),
                             ("game.id", b"game-\xe9", "game_id must be UTF-8")):
        named = made.root / f"named-{key}.evidence"
        shutil.copyfile(made.evidence, named)
        evidence = sqlite3.connect(named)
        evidence.execute("UPDATE meta SET value = CAST(? AS TEXT) WHERE key = ?", (value, key))
        assert evidence.total_changes == 1, key
        evidence.commit()
        evidence.close()
        out = made.root / "named.json"
        said = f"hstream-shifts solve: a shift list cannot state this run: {rule}\n"
        result = made.games.run("solve", "--evidence", named, "--roster", made.roster(), "--out", out)
        assert (result.returncode, result.stdout, result.stderr) == (REFUSED, "", said), (key, result)
        assert not out.exists(), key
        game = made.new_game(evidence=named)
        result = made.games.run("solve", game)
        assert (result.returncode, result.stdout, result.stderr) == (REFUSED, "", said), (key, result)
        assert base.tree(game / "_hockeymon" / "shifts") == [".lock", "roster.json", "shifts-3.evidence", "work"], key
    # No evidence; no roster; a roster of nobody.
    game = made.new_game(name=None)
    result = made.games.run("solve", game)
    assert (result.returncode, result.stdout, result.stderr) == (
        MISSING, "", f"hstream-shifts solve: {game} has no evidence: `hstream-shifts scan` reads a run's numbers "
        "into one\n"), result
    game = made.new_game(home=None, away=None)
    result = made.games.run("solve", game)
    assert (result.returncode, result.stdout, result.stderr) == (
        MISSING, "", "hstream-shifts solve: the game has no roster: `hstream-shifts roster GAME --set SIDE=LIST` "
        "types a side of one, and `roster GAME --suggest` prints the numbers the evidence shows\n"), result
    assert base.tree(game / "_hockeymon" / "shifts") == ["shifts-3.evidence"], base.tree(game / "_hockeymon")
    result = made.games.run("solve", made.root / "no-game")
    assert (result.returncode, result.stderr) == (
        MISSING, f"hstream-shifts solve: {made.root / 'no-game'} is not a game directory\n"), result
    # A game directory that holds nothing at all, and one whose state holds no shift directory.
    bare = made.games.new()
    for directory in (bare, bare / "_hockeymon"):
        directory.mkdir(exist_ok=True)
        result = made.games.run("solve", bare)
        assert (result.returncode, result.stdout, result.stderr) == (
            MISSING, "", f"hstream-shifts solve: {bare} has no evidence: `hstream-shifts scan` reads a run's numbers "
            "into one\n"), result
        result = made.games.run("solve", bare, "--run", "4")
        assert (result.returncode, result.stderr) == (
            MISSING, f"hstream-shifts solve: {bare} has no evidence of run 4: `hstream-shifts scan` reads a run's "
            "numbers into one\n"), result
    # Files beside the evidence that are none: another ending of the same length, a name that is no run's,
    # an import's name, the run's own list.
    game = made.new_game()
    shifts = game / "_hockeymon" / "shifts"
    for name in ("shifts-4.xvidence", "notes.evidence", "imported-first.evidence", "shifts-9.json", ".evidence",
                 "evidence", "shifts-6.evidence.old"):
        (shifts / name).write_text("no evidence of a run")
    result = made.games.run("solve", game)
    assert result.returncode == DONE and (shifts / "shifts-3.json").exists(), result
    assert not (shifts / "shifts-4.json").exists() and not (shifts / "shifts-6.json").exists()
    # The evidence of two runs: a number says which.
    game = made.new_game()
    shifts = game / "_hockeymon" / "shifts"
    shutil.copyfile(made.evidence, shifts / "shifts-5.evidence")
    shutil.copyfile(made.evidence, shifts / "shifts--night-5.evidence")
    (shifts / "imported-first.evidence").write_text("no evidence of a run")
    result = made.games.run("solve", game)
    assert (result.returncode, result.stdout, result.stderr) == (
        REFUSED, "", f"hstream-shifts solve: {game} has the evidence of more than one run: shifts-3.evidence, "
        "shifts--night-5.evidence, shifts-5.evidence. Say which with --run N\n"), result
    result = made.games.run("solve", game, "--run", "5")
    assert (result.returncode, result.stdout, result.stderr) == (
        REFUSED, "", f"hstream-shifts solve: {game} has the evidence of more than one run of the number 5: "
        "shifts--night-5.evidence, shifts-5.evidence. Solve one of them by its file: --evidence FILE --roster FILE "
        "--out FILE\n"), result
    result = made.games.run("solve", game, "--run", "3")
    assert result.returncode == DONE and (shifts / "shifts-3.json").exists(), result
    assert not (shifts / "shifts-5.json").exists() and not (shifts / "shifts--night-5.json").exists()

    # An operation that owns the game, and another shift command that holds the lock.
    game = made.new_game()
    shifts = game / "_hockeymon" / "shifts"
    owner = game / "_hockeymon" / "game-operation.yaml"
    owner.write_text(base.OWNER)
    result = made.games.run("solve", game)
    assert (result.returncode, result.stdout) == (TRY_LATER, ""), result
    assert result.stderr == "hstream-shifts solve:" + base.OWNED, result.stderr
    assert not (shifts / "shifts-3.json").exists()
    owner.unlink()
    with open(shifts / ".lock", "r+b") as lock:
        base.fcntl.flock(lock, base.fcntl.LOCK_EX)
        result = made.games.run("solve", game, "--no-wait")
        assert result.returncode == TRY_LATER and not (shifts / "shifts-3.json").exists(), result
        assert result.stderr.startswith("hstream-shifts solve: "), result.stderr
    # Another shift command holds the lock: a solve waits, says that it does, and writes when the lock is free.
    # A solve comes to the lock when its work is done, and how long that takes is the build's and the host's:
    # the lock is held until the solve has said that it waits, a second into its wait, and is let go then.
    waits = "hstream-shifts solve: waiting for another shift command that changes this game"

    def waiting_solve():
        """A solve of the game, started while the lock is held, that has said that it waits or has ended."""
        started = made.games.start("solve", game)
        base.wait_until(lambda: waits in base.peek(started) or started.poll() is not None,
                        "a solve to say that it waits for the shift lock")
        return started

    lock = os.open(shifts / ".lock", os.O_RDWR)
    base.fcntl.flock(lock, base.fcntl.LOCK_EX)
    waiting = waiting_solve()
    assert waiting.poll() is None and not (shifts / "shifts-3.json").exists(), "a solve waits for the shift lock"
    os.close(lock)
    out, errors = waiting.communicate(timeout=60)
    errors = waiting.said.decode() + errors
    assert waiting.returncode == DONE and (shifts / "shifts-3.json").exists(), (out, errors)
    assert set(errors.splitlines()) == {waits}, errors
    # A solve that waits is stopped by a signal, and has written nothing.
    (shifts / "shifts-3.json").unlink()
    lock = os.open(shifts / ".lock", os.O_RDWR)
    base.fcntl.flock(lock, base.fcntl.LOCK_EX)
    waiting = waiting_solve()
    assert waiting.poll() is None, "a solve waits for the shift lock"
    waiting.send_signal(base.signal.SIGINT)
    out, errors = waiting.communicate(timeout=60)
    errors = waiting.said.decode() + errors
    os.close(lock)
    assert waiting.returncode == STOPPED and not (shifts / "shifts-3.json").exists(), (out, errors)
    assert set(errors.splitlines()[:-1]) == {waits}, errors
    assert errors.splitlines()[-1] == "hstream-shifts solve: stopped; nothing was written", errors
    # A solve that is stopped writes nothing: with --follow-stdin, the end of its input stops it.
    result = made.games.run("solve", game, "--follow-stdin")
    assert (result.returncode, result.stderr) == (
        STOPPED, "hstream-shifts solve: stopped; nothing was written\n"), result
    assert progress(result.stdout) == ([(0, 4)], []) and not (shifts / "shifts-3.json").exists(), result.stdout
    # And without it the end of its input stops nothing.
    result = made.games.run("solve", game)
    assert result.returncode == DONE and (shifts / "shifts-3.json").exists(), result


def solve_configuration(made):
    """Every value comes from the baseline: a key that is missing or malformed ends a solve with its name."""
    game = made.new_game()
    listed = game / "_hockeymon" / "shifts" / "shifts-3.json"
    for path, value, said in (
            (("shifts", "solver", "vote", "votes_needed"), None, "shifts.solver.vote.votes_needed is missing"),
            (("shifts", "solver", "vote", "merge_gap_s"), "x",
             "shifts.solver.vote.merge_gap_s must be a number from 0 to 3600"),
            (("shifts", "solver", "vote"), None, "shifts.solver.vote.votes_needed is missing"),
            (("shifts", "solver", "suggest", "min_looks"), "0",
             "shifts.solver.suggest.min_looks must be a whole number from 1 to 1000000"),
            (("shifts", "solver", "lineup", "max_skaters"), None, "shifts.solver.lineup.max_skaters is missing"),
            (("shifts", "solver", "presence", "on_threshold"), "2",
             "shifts.solver.presence.on_threshold must be a number from 0 to 1"),
            (("shifts", "solver", "paths", "iou_cut"), None, "shifts.solver.paths.iou_cut is missing"),
            (("shifts", "solver", "front", "readers"), "[other]",
             "shifts.solver.front.readers must be a list of the readers in use, in order: one or both of stock and "
             "pinned, each once"),
            (("shifts", "solver", "model"), None, "shifts.solver.model is missing"),
            (("shifts", "solver"), None, "shifts.solver.model is missing")):
        config = made.baseline((path, value))
        result = made.games.run("solve", game, config=config)
        assert (result.returncode, result.stdout) == (CONFIGURATION, ""), (path, result)
        assert result.stderr == f"hstream-shifts solve: {said} (the baseline is {config / 'baseline.yaml'})\n", (
            result.stderr)
        assert not listed.exists()
    config = made.baseline((("shifts", "solver", "model"), "solver-v9"))
    result = made.games.run("solve", game, config=config)
    assert (result.returncode, result.stdout, result.stderr) == (
        MISSING, "", "hstream-shifts solve: This build holds no solver model solver-v9 (it holds solver-v1) "
        f"(shifts.solver.model of the baseline {config / 'baseline.yaml'})\n"), result
    config = made.baseline((("workflow", "poll_interval_ms"), "0"))
    result = made.games.run("solve", game, config=config)
    assert (result.returncode, result.stdout) == (CONFIGURATION, "") and re.fullmatch(
        r"hstream-shifts solve: workflow\.poll_interval_ms of the baseline \(.+\) must be .+\n", result.stderr), result
    # A configuration root without a baseline.
    empty = made.root / "no-baseline"
    empty.mkdir()
    result = made.games.run("solve", game, config=empty)
    assert (result.returncode, result.stdout) == (CONFIGURATION, "") and result.stderr.startswith(
        "hstream-shifts solve: HM_CONFIG_ROOT does not contain a readable baseline.yaml: "), result
    result = made.games.run("roster", game, "--suggest", config=empty)
    assert (result.returncode, result.stdout) == (CONFIGURATION, "") and result.stderr.startswith(
        "hstream-shifts roster: HM_CONFIG_ROOT does not contain a readable baseline.yaml: "), result
    # A solve by files writes into no game and asks for no patience.
    roster = game / "_hockeymon" / "shifts" / "roster.json"
    out = made.root / "no-patience.json"
    result = made.games.run("solve", "--evidence", made.evidence, "--roster", roster, "--out", out, config=config)
    assert result.returncode == DONE and out.exists(), result
    assert not listed.exists()
    # Another setting gives another list, and the list says that its parameters are others.
    config = made.baseline((("shifts", "solver", "vote", "votes_needed"), "3"))
    result = made.games.run("solve", game, config=config)
    assert result.returncode == DONE, result
    strict = json.loads(listed.read_text())
    result = made.games.run("solve", game)
    assert result.returncode == DONE, result
    usual = json.loads(listed.read_text())
    assert strict["source"]["generator"]["parameters_sha256"] != usual["source"]["generator"]["parameters_sha256"]
    assert base.shifts_of(strict) != base.shifts_of(usual), "three votes show other seconds than two"


def what_a_side_line_says(made):
    """A side's line says what the solver found of that side: of home here, and nothing of it on away's line."""
    cases = made.cases
    # A player the reader never reads.
    never = write_evidence(made.root / "never.evidence", cases.make_game(**cases.GAMES["player_never_read"]))
    out = made.root / "never.json"
    # A goalie on the roster is no skater of the line's count.
    result = made.games.run("solve", "--evidence", never, "--roster", made.roster(home=HOME + ",g30"), "--out", out)
    lines = solved_lines(result, "never.evidence", out, shifts=None, inferred=None, candidates=None)
    assert re.fullmatch(r"home: 10 skaters, \d+ shifts; fewer than five named in \d+\.\d% of the play; never read: 15",
                        lines[0]), lines
    assert re.fullmatch(r"away: 10 skaters, \d+ shifts; fewer than five named in \d+\.\d% of the play", lines[1]), lines
    document = json.loads(out.read_text())
    assert document["teams"]["home"]["never_read"] == ["15"] and "never_read" not in document["teams"]["away"]
    # The same with the two sides the other way round: what was home's is away's.
    result = made.games.run("solve", "--evidence", never, "--roster", made.roster(home=AWAY, away=HOME), "--out", out)
    lines = solved_lines(result, "never.evidence", out, shifts=None, inferred=None, candidates=None)
    assert "never read" not in lines[0] and lines[1].endswith("; never read: 15"), lines
    # A number that is worn and not listed, and the listed number that is taken off for it.
    lacks = write_evidence(made.root / "lacks.evidence", cases.make_game(**cases.GAMES["number_the_roster_lacks"]))
    listed = HOME.replace("21", "75")
    result = made.games.run("solve", "--evidence", lacks, "--roster", made.roster(home=listed), "--out", out)
    lines = solved_lines(result, "lacks.evidence", out, shifts=None, inferred=None, candidates=None)
    assert lines[0].startswith("home: 10 skaters, ") and lines[0].endswith(
        "; worn and not on the roster: 21; on the roster, hardly seen and taken off for it: 75"), lines
    assert "roster" not in lines[1] and lines[1].startswith("away: 10 skaters, "), lines
    document = json.loads(out.read_text())
    assert numbers(document, "home") == [n for n in listed.split(",") if n != "75"] + ["21"], numbers(document, "home")
    assert [found["number"] for found in document["teams"]["home"]["discovered"]] == ["21"]
    assert document["teams"]["home"]["replaced"] == ["75"] and "discovered" not in document["teams"]["away"]
    # Two such numbers: the listed ones are taken off for them.
    listed = HOME.replace("21", "75").replace("19", "76")
    result = made.games.run("solve", "--evidence", lacks, "--roster", made.roster(home=listed), "--out", out)
    lines = solved_lines(result, "lacks.evidence", out, shifts=None, inferred=None, candidates=None)
    assert re.search(r"; worn and not on the roster: (19, 21|21, 19); on the roster, hardly seen and taken off for "
                     r"them: (75, 76|76, 75)$", lines[0]), lines
    # A number the roster lists as not dressed is not given to the solver, which finds it worn all the same: the
    # line does not say of it that it is not on the roster, and the list is the one of the roster without it.
    listed = HOME.replace("21", "75")
    result = made.games.run("solve", "--evidence", lacks, "--roster", made.roster(home=listed + ",x21"), "--out", out)
    lines = solved_lines(result, "lacks.evidence", out, shifts=None, inferred=None, candidates=None)
    assert lines[0].startswith("home: 10 skaters, ") and lines[0].endswith(
        "; worn, and on the roster as not dressed: 21; on the roster, hardly seen and taken off for it: 75"), lines
    assert "roster" not in lines[1] and lines[1].startswith("away: 10 skaters, "), lines
    marked = json.loads(out.read_text())
    assert numbers(marked, "home") == [n for n in listed.split(",") if n != "75"] + ["21"], numbers(marked, "home")
    assert base.shifts_of(marked) == base.shifts_of(document) and marked["teams"] == document["teams"], "the mark"
    # One of each: a number the roster lacks, and a number it marks.
    listed = HOME.replace("21", "75").replace("19", "76")
    result = made.games.run("solve", "--evidence", lacks, "--roster", made.roster(home=listed + ",x21"), "--out", out)
    lines = solved_lines(result, "lacks.evidence", out, shifts=None, inferred=None, candidates=None)
    assert re.search(r"; worn and not on the roster: 19; worn, and on the roster as not dressed: 21; on the roster, "
                     r"hardly seen and taken off for them: (75, 76|76, 75)$", lines[0]), lines
    # In a game, `list` asks about him: the roster marks him, and the list gives him shifts.
    game = made.new_game(home=HOME.replace("21", "75") + ",x21", evidence=lacks, archive=False)
    result = made.games.run("solve", game)
    assert result.returncode == DONE and "; worn, and on the roster as not dressed: 21; " in result.stdout, result
    result = made.games.run("list", game)
    assert result.returncode == DONE and result.stderr == "", result
    assert "home:21 is on the roster as not dressed and has a shift\n" in result.stdout, result.stdout
    # A side of four skaters is short of five in all of the play, and the other side's line does not say so
    # of itself.
    short = write_evidence(made.root / "short.evidence", cases.make_game(**cases.GAMES["short_bench"]))
    result = made.games.run("solve", "--evidence", short, "--roster", made.roster(away="31,32,33,34"), "--out", out)
    lines = solved_lines(result, "short.evidence", out, skaters=14, shifts=None, inferred=None, candidates=None)
    shares = [re.fullmatch(r"(home|away): \d+ skaters, \d+ shifts; fewer than five named in (\d+\.\d)% of the play",
                           line) for line in lines[:2]]
    assert all(shares) and float(shares[0].group(2)) < 20 and float(shares[1].group(2)) == 100.0, lines
    # One of each: a solve of three skaters that counts one candidate says it as one.
    few = write_evidence(made.root / "few.evidence", cases.make_game(**cases.GAMES["few_reads"]))
    result = made.games.run("solve", "--evidence", few, "--roster", made.roster(home="13,18", away="33"), "--out", out)
    solved_lines(result, "few.evidence", out, skaters=3, shifts=3, inferred=0, candidates=1)
    assert f"3 skaters, 3 shifts of which 0 without a read, 1 candidate: {out}\n" in result.stdout, result.stdout
    # A run without play has no share of the play to say.
    still = write_evidence(made.root / "still.evidence", cases.make_game(**cases.GAMES["no_play"]))
    result = made.games.run("solve", "--evidence", still, "--roster", made.roster(), "--out", out)
    lines = solved_lines(result, "still.evidence", out, shifts=0, inferred=0, candidates=None)
    assert lines == ["home: 10 skaters, 0 shifts", "away: 10 skaters, 0 shifts",
                     "warning: of the solver's three decoders only these had a say: lineup, presence: the evidence "
                     "holds no play, no tracked box or no look"], lines


def a_side_nobody_typed(made):
    """Away without a player: its numbers are what the evidence shows, and the solve and the list say so."""
    # Ten minutes of the made-up game: long enough for every number to show again and again.
    game = made.new_game(away=None, evidence=made.long, archive=False)
    shifts = game / "_hockeymon" / "shifts"
    home, away = HOME.split(","), AWAY.split(",")
    # `roster --suggest` prints the two sides, the typed one first, and the numbers that were read at the
    # summary's confidence or above, the most read first: no more than forty here, so all of them.
    result = made.games.run("roster", game, "--suggest")
    assert result.returncode == DONE and result.stderr == "", result
    lines = result.stdout.splitlines()
    assert lines[:5] == [
        "the numbers shifts-3.evidence shows again and again, on each of two sweater colours:",
        "  on the sweaters of home, which the roster lists: " + HOME,
        "  on the other sweaters: " + AWAY,
        "a goalie's number is among them as a skater's: type it as g and the number. As they stand:",
        f"  hstream-shifts roster {game} --set away={AWAY}"], lines
    read = re.fullmatch(r"numbers read, with the looks that read each \((\d+) numbers\): (.+)", lines[5])
    assert read and len(lines) == 6, lines
    counted = dict(word.split(":") for word in read.group(2).split())
    assert int(read.group(1)) == len(counted) and set(home + away) <= set(counted), counted
    assert [int(looks) for looks in counted.values()] == sorted(map(int, counted.values()), reverse=True), counted
    assert base.tree(shifts) == [".lock", "roster.json", "shifts-3.evidence", "work"], "a suggestion writes nothing"
    # More numbers than a summary names: it names the forty read most and says how many there are.
    crowded = made.new_game(away=None, evidence=made.many, archive=False)
    result = made.games.run("roster", crowded, "--suggest")
    assert result.returncode == DONE and result.stderr == "", result
    summary = re.fullmatch(r"numbers read, with the looks that read each \((\d+) numbers, the 40 read most\): (.+)",
                           result.stdout.splitlines()[-1])
    assert summary and int(summary.group(1)) >= 65 and len(summary.group(2).split()) == 40, result.stdout

    result = made.games.run("solve", game)
    assert result.returncode == DONE and result.stderr == "", result
    _, lines = progress(result.stdout)
    assert re.fullmatch(r"away: 10 skaters, \d+ shifts; fewer than five named in \d+\.\d% of the play; nobody on the "
                        r"roster, its numbers taken from the evidence: " + AWAY, lines[2]), lines[2]
    warning = ("warning: the roster lists no player of away: its 10 numbers are what the evidence shows on the other "
               "sweaters, a goalie's among them as a skater's. A solve with away on the roster takes the roster's "
               "numbers instead")
    # The list's warning says what is so and names no command: a window and a page are to show it. The tool,
    # which is at a terminal, adds how a command answers it.
    answer = f"`hstream-shifts roster {game} --set away=LIST` says who played for away"
    assert lines[3:5] == [warning, answer] and len(lines) == 6, lines
    document = json.loads((shifts / "shifts-3.json").read_text())
    assert numbers(document, "away") == away and numbers(document, "home") == home, document["players"]
    assert document["warnings"] == [warning[len("warning: "):]], document["warnings"]
    assert not [text for text in document["warnings"] if "`" in text or "--" in text], document["warnings"]
    # `list` prints the list's warnings as the list has them.
    result = made.games.run("list", game)
    assert result.returncode == DONE and warning + "\n" in result.stdout and answer not in result.stdout, result
    # A player whose sweater shows no number: the list says that he has no shift, and the tool how a command
    # gives him one. Solved by its files, the tool names no game.
    out = made.root / "unread.json"
    unread = made.roster(home=HOME + ",u1")
    result = made.games.run("solve", "--evidence", made.long, "--roster", unread, "--out", out)
    assert result.returncode == DONE and result.stderr == "", result
    _, lines = progress(result.stdout)
    stored = "home: 1 player wears no number a reader reads and has no shift here: only a person's correction gives one"
    assert lines[3:5] == ["warning: " + stored, "`hstream-shifts correct GAME --player SIDE:NUMBER --same-as "
                          "SIDE:NUMBER`, or `--on A-B`, gives a player without a number a shift"], lines
    assert json.loads(out.read_text())["warnings"] == [stored], out.read_text()[-600:]

    # What `roster --suggest` prints is its result, as what `list` prints is: it fails where it cannot be
    # written, and it is stopped before it prints.
    with open("/dev/full", "wb") as full:
        result = subprocess.run([str(made.games.tool), "roster", str(game), "--suggest"], stdout=full, text=True,
                                stderr=subprocess.PIPE, stdin=subprocess.DEVNULL, env=made.games.environment(None),
                                timeout=60)
    assert (result.returncode, result.stderr) == (
        FAILED, "hstream-shifts roster: cannot write the suggestion to the standard output: "
        f"{os.strerror(errno.ENOSPC)}\n"), result
    result = made.games.run("roster", game, "--suggest", "--follow-stdin")
    assert (result.returncode, result.stdout, result.stderr) == (
        STOPPED, "", "hstream-shifts roster: stopped before the suggestion was printed to its end\n"), result
    assert all(player["shifts"] for player in document["players"]), "every player of both sides has a shift"
    # `list` shows the warning, and has no roster's side to check away against.
    result = made.games.run("list", game)
    assert result.returncode == DONE and warning in result.stdout.splitlines(), result.stdout
    assert "is not on the roster" not in result.stdout, result.stdout

    # Without a roster at all nothing says which side is which.
    game = made.new_game(home=None, away=None, evidence=made.long, archive=False)
    result = made.games.run("roster", game, "--suggest", "--run", "3")
    assert result.returncode == DONE and result.stderr == "", result
    lines = result.stdout.splitlines()
    assert sorted(lines[1:3]) in (sorted(["  one side:  " + HOME, "  the other: " + AWAY]),
                                  sorted(["  one side:  " + AWAY, "  the other: " + HOME])), lines
    one = lines[1][len("  one side:  "):]
    assert lines[3] == ("nothing says which of the two is home. A goalie's number is among them as a skater's: type "
                        "it as g and the number. As they stand:"), lines
    assert lines[4] == (f"  hstream-shifts roster {game} --set home={one} "
                        f"--set away={AWAY if one == HOME else HOME}"), lines[4]
    assert base.tree(game / "_hockeymon" / "shifts") == ["shifts-3.evidence"], "a suggestion writes nothing"
    # Four minutes of the game show no number often enough: the sides without one are said, and nothing to type.
    # Neither side holds one of home's numbers, so nothing says which of the two is home's.
    short = made.new_game(away=None)
    result = made.games.run("roster", short, "--suggest")
    assert result.returncode == DONE and result.stdout.splitlines()[:4] == [
        "the numbers shifts-3.evidence shows again and again, on each of two sweater colours:",
        "  one side:  no number",
        "  the other: no number",
        "no number shows often enough for a side to be typed from it"], result
    result = made.games.run("solve", short)
    assert result.returncode == DONE, result
    _, lines = progress(result.stdout)
    assert lines[2].startswith("away: 0 skaters, 0 shifts") and lines[2].endswith(
        "; nobody on the roster and no number to suggest"), lines[2]
    assert lines[3] == ("warning: the roster lists no player of away, and the evidence shows no number often enough on "
                        "the other sweaters to suggest one: away has no player, and a number both sides wear cannot "
                        "be placed"), lines[3]
    # What `roster --suggest` takes and refuses.
    usage = base.usage_of(base.ROSTER)
    alone = "--suggest prints the numbers a scan read and writes nothing: it goes with --run N alone"
    for words, said in ((("--suggest", "--show"), alone), (("--suggest", "--set", "home=4"), alone),
                        (("--suggest", "--own", "home"), alone), (("--suggest", "--copy-from", game), alone),
                        (("--run", "3"), "--run goes with --suggest: it names the run whose evidence is read"),
                        (("--suggest", "--run", "x"), "--run is a run's number")):
        result = made.games.run("roster", game, *words)
        assert (result.returncode, result.stdout) == (USAGE, ""), (words, result)
        assert result.stderr == f"hstream-shifts roster: {said}\n" + usage, (words, result.stderr)
    result = made.games.run("roster", game, "--suggest", "--run", "4")
    assert (result.returncode, result.stdout, result.stderr) == (
        MISSING, "", f"hstream-shifts roster: {game} has no evidence of run 4: `hstream-shifts scan` reads a run's "
        "numbers into one\n"), result
    result = made.games.run("roster", made.root / "no-game", "--suggest")
    assert (result.returncode, result.stderr) == (
        MISSING, f"hstream-shifts roster: {made.root / 'no-game'} is not a game directory\n"), result
    # The evidence of two runs: a suggestion is of one, and a number says which.
    twice = made.new_game(away=None, evidence=made.long, archive=False)
    shutil.copyfile(made.long, twice / "_hockeymon" / "shifts" / "shifts-5.evidence")
    result = made.games.run("roster", twice, "--suggest")
    assert (result.returncode, result.stdout, result.stderr) == (
        REFUSED, "", f"hstream-shifts roster: {twice} has the evidence of more than one run: shifts-3.evidence, "
        "shifts-5.evidence. Say which with --run N\n"), result
    result = made.games.run("roster", twice, "--suggest", "--run", "5")
    assert result.returncode == DONE and result.stdout.startswith(
        "the numbers shifts-5.evidence shows again and again, on each of two sweater colours:\n"), result
    # A baseline without a key of the suggestion.
    config = made.baseline((("shifts", "solver", "suggest", "side_share"), None))
    result = made.games.run("roster", game, "--suggest", config=config)
    assert (result.returncode, result.stdout, result.stderr) == (
        CONFIGURATION, "", "hstream-shifts roster: shifts.solver.suggest.side_share is missing (the baseline is "
        f"{config / 'baseline.yaml'})\n"), result
    # Evidence that shows too little to tell two sides apart.
    config = made.baseline((("shifts", "solver", "suggest", "min_looks"), "1000000"))
    result = made.games.run("roster", game, "--suggest", config=config)
    assert result.returncode == DONE and re.match(
        r"shifts-3\.evidence shows too few repeated reads of two-digit numbers for two sides to be told apart by their "
        r"sweaters: no roster is suggested\nnumbers read, with the looks that read each \(\d+ numbers\): ",
        result.stdout), result
    # A baseline without a key of the scan, whose summary of the numbers the suggestion ends with.
    config = made.baseline((("shifts", "scan", "summary_confidence"), None))
    result = made.games.run("roster", game, "--suggest", config=config)
    assert (result.returncode, result.stdout, result.stderr) == (
        CONFIGURATION, "", "hstream-shifts roster: shifts.scan.summary_confidence is missing (the baseline is "
        f"{config / 'baseline.yaml'})\n"), result
    # The other side typed: away's numbers are the known ones, and home is the side to type.
    other = made.new_game(home=None, away=AWAY, evidence=made.long, archive=False)
    result = made.games.run("roster", other, "--suggest")
    assert result.returncode == DONE and result.stdout.splitlines()[:5] == [
        "the numbers shifts-3.evidence shows again and again, on each of two sweater colours:",
        "  on the sweaters of away, which the roster lists: " + AWAY,
        "  on the other sweaters: " + HOME,
        "a goalie's number is among them as a skater's: type it as g and the number. As they stand:",
        f"  hstream-shifts roster {other} --set home={HOME}"], result.stdout
    # A typed side whose numbers do not say which sweaters are its: home typed with one number, which is read in
    # the run's first two minutes alone and so is suggested for neither side. Once with a number of each team.
    # Neither side holds more of home's numbers than the other, so nothing says which of the two is home's:
    # `roster --suggest` prints them as it does for a game without a roster, and a solve takes no number for
    # away, because the numbers of either side may be those of the typed player's own team.
    untold = ("the roster lists no player of away, and the evidence does not say which sweaters are home's: as many "
              "of home's skaters' numbers show again and again on the one colour as on the other. away has no player, "
              "and a number both sides wear cannot be placed")
    assert len(untold) <= 256, len(untold)
    for number in ("17", "37"):
        seldom = made.cases.make_game(seed=6, minutes=10)
        late = 120 * 10 ** 9
        seldom["looks"] = [
            (k, ordinal, track, left, top, colour,
             ("", 0) if band[0] == number and seldom["instants"][k] >= late else band,
             ("", 0) if torso[0] == number and seldom["instants"][k] >= late else torso, last)
            for k, ordinal, track, left, top, colour, band, torso, last in seldom["looks"]]
        typed = made.new_game(home=number, away=None, archive=False,
                              evidence=write_evidence(made.root / f"seldom-{number}.evidence", seldom))
        result = made.games.run("roster", typed, "--suggest")
        assert result.returncode == DONE and result.stderr == "", result
        lines = result.stdout.splitlines()
        one, two = lines[1][len("  one side:  "):], lines[2][len("  the other: "):]
        own, others = (HOME, AWAY) if number == "17" else (AWAY, HOME)
        assert lines[1].startswith("  one side:  ") and lines[2].startswith("  the other: "), lines[:3]
        assert {one, two} == {",".join(n for n in own.split(",") if n != number), others}, lines[:3]
        assert lines[3:5] == [
            "nothing says which of the two is home. A goalie's number is among them as a skater's: type it as g and "
            "the number. As they stand:",
            f"  hstream-shifts roster {typed} --set home={one} --set away={two}"], lines[3:5]
        result = made.games.run("solve", typed)
        assert result.returncode == DONE and result.stderr == "", result
        _, lines = progress(result.stdout)
        assert lines[1].startswith("home: 1 skater, "), lines[1]
        assert lines[2].startswith("away: 0 skaters, 0 shifts") and lines[2].endswith(
            "; nobody on the roster, and nothing says which of the two sweater colours is its"), lines[2]
        assert lines[3] == "warning: " + untold, lines[3]
        assert f"`hstream-shifts roster {typed} --set away=LIST` says who played for away" in lines, lines
        solved = json.loads((typed / "_hockeymon" / "shifts" / "shifts-3.json").read_text())
        assert numbers(solved, "home") == [number] and numbers(solved, "away") == [], solved["players"]
        assert solved["warnings"][0] == untold, solved["warnings"]
    # A typed side without a skater, a goalie alone whose number nobody wears: it tells nothing of the sweaters
    # either, away gets no number, and the solver is left with nobody to find shifts for. The list says that of
    # its decoders, and not that the evidence lacks something: it states the evidence's eight stretches of play.
    alone = made.new_game(home="g30", away=None, evidence=made.long, archive=False)
    result = made.games.run("solve", alone)
    assert result.returncode == DONE and result.stderr == "", result
    _, lines = progress(result.stdout)
    assert lines[0].startswith("solved shifts-3.evidence with the roster of revision 1: 0 skaters, 0 shifts "), lines[0]
    solved = json.loads((alone / "_hockeymon" / "shifts" / "shifts-3.json").read_text())
    assert [(player["side"], player["number"], player.get("role")) for player in solved["players"]] == [
        ("home", "30", "goalie")] and len(solved["play"]) == 8, (solved["players"], solved["play"])
    assert solved["warnings"] == [
        untold,
        "the two sides' sweaters could not be told apart by colour: too few looks read a number only one side's "
        "roster lists. A number both sides wear cannot be placed",
        "of the solver's three decoders only these had a say: paths: the roster gives the solver no skater"], (
            solved["warnings"])
    assert ["warning: " + warning for warning in solved["warnings"]] == lines[3:6], lines
    # Evidence in which no number is read surely enough to be named.
    faint = made.cases.make_game(seed=6, minutes=10)
    faint["looks"] = [(k, ordinal, track, left, top, colour, (band[0], min(band[1], 500)),
                       (torso[0], min(torso[1], 500)), last)
                      for k, ordinal, track, left, top, colour, band, torso, last in faint["looks"]]
    unsure = made.new_game(home=None, away=None, evidence=write_evidence(made.root / "faint.evidence", faint),
                           archive=False)
    result = made.games.run("roster", unsure, "--suggest")
    assert (result.returncode, result.stderr) == (DONE, "") and result.stdout == (
        "shifts-3.evidence shows too few repeated reads of two-digit numbers for two sides to be told apart by their "
        "sweaters: no roster is suggested\nno number was read with a confidence of 0.65 or more\n"), result
    # A roster that cannot be read, a roster the solver cannot take, and evidence that is none.
    broken = made.new_game(evidence=made.long, archive=False)
    roster = broken / "_hockeymon" / "shifts" / "roster.json"
    kept = roster.read_text()
    roster.write_text("no roster")
    result = made.games.run("roster", broken, "--suggest")
    assert (result.returncode, result.stdout) == (FAILED, "") and result.stderr.startswith(
        f"hstream-shifts roster: {roster}: is not JSON: "), result
    roster.write_text(kept)
    assert made.games.run("roster", broken, "--set", "home=7,07,11").returncode == DONE
    result = made.games.run("roster", broken, "--suggest")
    assert (result.returncode, result.stdout, result.stderr) == (
        REFUSED, "", "hstream-shifts roster: The roster lists home:7 and home:07 as dressed: a read cannot tell the "
        "two apart, so they are one number to the solver. Mark one of them as not dressed, or take it out\n"), result
    (broken / "_hockeymon" / "shifts" / "shifts-3.evidence").write_text("no evidence")
    result = made.games.run("roster", broken, "--suggest")
    assert (result.returncode, result.stdout) == (REFUSED, "") and result.stderr.startswith(
        "hstream-shifts roster: ") and "is not a shift evidence file" in result.stderr, result


DETECT_STOPPED = "hstream-shifts detect: stopped after the scan, whose evidence is in the game; no list was written\n"


def detect_program(made):
    """`detect` scans in the program the tool starts for a scan, hstream-shifts-scan, and solves in the tool's
    own process; `solve` and `roster --suggest` start no program.

    No picture is read here, so this runs on every host: a copy of the tool stands in a directory of its own,
    first without the program and then beside a script of the program's name that stands in for it. What the
    scan is handed, what its end makes of the detection, and a stop, which is one stop for the two.
    """
    tool = made.games.tool
    program = tool.with_name("hstream-shifts-scan")
    assert program.is_file(), f"{program} is not built beside the tool: the tool's data names it"
    alone = made.root / "alone"
    alone.mkdir()
    copied = alone / tool.name
    shutil.copy2(tool, copied)
    environment = made.games.environment(None)

    def run(*arguments, **options):
        options.setdefault("stdin", subprocess.DEVNULL)
        options.setdefault("env", environment)
        return subprocess.run([str(copied), *map(str, arguments)], text=True, capture_output=True, timeout=60,
                              **options)

    # Without the program beside it, the tool's `detect` ends as its `scan` does: by the program's name, with
    # the status of something missing, and before anything is solved, though the game holds all a solve
    # needs. The program stands on PATH here and is not taken from there.
    game = made.new_game()
    shifts = game / "_hockeymon" / "shifts"
    held = [".lock", "roster.json", "shifts-3.evidence", "work"]
    assert base.tree(shifts) == held, base.tree(shifts)
    on_path = {**environment, "PATH": f"{program.parent}{os.pathsep}{os.environ.get('PATH', '')}"}
    missing = (f"hstream-shifts scan: {alone}/hstream-shifts-scan is not there: the scan is a program of its own, "
               "which is built and installed beside hstream-shifts\n")
    for words in ((game,), (game, "--run", "3"), (game, "--no-wait"), (game, "--work-dir", made.root)):
        result = run("detect", *words, env=on_path)
        assert (result.returncode, result.stdout, result.stderr) == (MISSING, "", missing), (words, result)
    assert base.tree(shifts) == held, base.tree(shifts)
    # A solve and a suggestion need no program. The copied tool alone gives what the tool beside its program
    # gives: the list of a game's solve but for when it was made, a solve by files, and the suggestion's text.
    result = run("solve", game)
    solved_lines(result, "shifts-3.evidence", shifts / "shifts-3.json")
    beside = made.new_game()
    assert made.games.run("solve", beside).returncode == DONE
    ours = json.loads((shifts / "shifts-3.json").read_text())
    theirs = json.loads((beside / "_hockeymon" / "shifts" / "shifts-3.json").read_text())
    assert ours.pop("created_utc") and theirs.pop("created_utc") and ours == theirs, "a solve without the program"
    out = made.root / "alone.json"
    result = run("solve", "--evidence", made.evidence, "--roster", shifts / "roster.json", "--out", out)
    solved_lines(result, "shifts-3.evidence", out)
    typed = made.new_game(away=None, evidence=made.long, archive=False)
    result = run("roster", typed, "--suggest")
    expected = made.games.run("roster", typed, "--suggest")
    assert (result.returncode, result.stderr) == (DONE, "") and result.stdout == expected.stdout, result
    assert result.stdout.startswith("the numbers shifts-3.evidence shows again and again, on each of two sweater "
                                    "colours:\n"), result.stdout

    def stands_in(script):
        (alone / program.name).write_text("#!/bin/sh\n" + script)
        (alone / program.name).chmod(0o755)

    def begun(of):
        """The copied tool's `detect` of a game, started as the leader of a process group and a session of its
        own; the script that stands in has said that it started, and its own process number."""
        process = subprocess.Popen([str(copied), "detect", str(of)], env=environment, text=True,
                                   stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                   start_new_session=True)
        line = process.stdout.readline().split()
        assert line[:1] == ["started"] and len(line) == 2, line
        return process, int(line[1])

    def gone(script):
        """Holds that the script has ended, within half a minute; a script that has not is ended here."""
        try:
            base.wait_until(lambda: base.ended(script), "the program to end")
        finally:
            if not base.ended(script):
                os.kill(script, signal.SIGKILL)

    def ends(process, script, number):
        """What the tool and the script said when the tool has ended, within half a minute."""
        try:
            output, errors = process.communicate(timeout=30)
        except subprocess.TimeoutExpired:
            process.kill()
            gone(script)
            raise AssertionError(f"signal {number} to the tool did not end the detection") from None
        gone(script)
        return process.returncode, output, errors

    # A scan that ends well is followed by the solve, in the tool's own process: the script solves nothing.
    # The program was handed what a scan takes of a detection's words, after `--no-wait` as the command was
    # given it and with the game after `--`.
    stands_in('printf "%s\\n" "$@"\n')
    game = made.new_game()
    shifts = game / "_hockeymon" / "shifts"
    for words, handed in (
            (("--no-wait", "--run", "3", "--work-dir", made.root, "--game-id", "game-a"),
             ["--no-wait", "--game-id", "game-a", "--work-dir", str(made.root), "--run", "3", "--", str(game)]),
            ((), ["--", str(game)])):
        result = run("detect", game, *words)
        said = result.stdout.splitlines(keepends=True)
        assert said[:len(handed)] == [word + "\n" for word in handed], (words, result)
        result.stdout = "".join(said[len(handed):])
        solved_lines(result, "shifts-3.evidence", shifts / "shifts-3.json")
        assert base.tree(shifts) == [".lock", "roster.json", "shifts-3.evidence", "shifts-3.json", "work"], (
            base.tree(shifts))
        (shifts / "shifts-3.json").unlink()
    # The run a detection is told is the run it solves; without one, where the game holds the evidence of
    # two, the solve asks which, and its status is the detection's.
    shutil.copyfile(made.evidence, shifts / "shifts-5.evidence")
    result = run("detect", game, "--run", "5")
    assert result.returncode == DONE and result.stdout.startswith(f"--run\n5\n--\n{game}\n"), result
    assert "solved shifts-5.evidence with the roster of revision 1: " in result.stdout, result.stdout
    assert (shifts / "shifts-5.json").exists() and not (shifts / "shifts-3.json").exists(), base.tree(shifts)
    result = run("detect", game)
    assert (result.returncode, result.stdout, result.stderr) == (
        REFUSED, f"--\n{game}\n", f"hstream-shifts solve: {game} has the evidence of more than one run: "
        "shifts-3.evidence, shifts-5.evidence. Say which with --run N\n"), result

    # A scan that does not end well ends the detection with its status, whatever that is: the tool says
    # nothing of its own, and suggests and solves nothing.
    game = made.new_game()
    shifts = game / "_hockeymon" / "shifts"
    for status in (FAILED, 7, REFUSED, MISSING, TRY_LATER, STOPPED):
        stands_in(f'echo "what a scan says"\necho "and why it ended" >&2\nexit {status}\n')
        result = run("detect", game)
        assert (result.returncode, result.stdout, result.stderr) == (
            status, "what a scan says\n", "and why it ended\n"), (status, result)
    assert base.tree(shifts) == held, base.tree(shifts)

    # One process tree and one stop. The scan is the tool's child, in the tool's process group and session,
    # so whoever signals the tool's group reaches both; and a stop sent to the tool's process alone is sent on
    # to the scan, whose status is the detection's. Nothing is solved after it.
    stands_in("trap 'echo stopped; exit 42' TERM INT\necho started $$\nwhile :; do sleep 0.02; done\n")
    for number in (signal.SIGTERM, signal.SIGINT):
        process, script = begun(game)
        parent, group, session = Path(f"/proc/{script}/stat").read_text().rsplit(")", 1)[1].split()[1:4]
        assert (int(parent), int(group), int(session)) == (process.pid,) * 3, (parent, group, session, process.pid)
        process.send_signal(number)
        assert ends(process, script, number) == (42, "stopped\n", ""), number
    # A tool that is killed sends nothing on: the system stops the scan, as it stops the scan of `scan`.
    process, script = begun(game)
    process.kill()
    assert process.wait(timeout=30) == -signal.SIGKILL, process.returncode
    gone(script)
    assert process.stdout.read() == "stopped\n" and process.stderr.read() == "", process
    process.stdout.close()
    process.stderr.close()
    assert base.tree(shifts) == held, base.tree(shifts)
    # A stop that finds the scan through: the program ends well all the same, and the stop is the tool's
    # too. The detection ends there and says so; it solves nothing for a game with a roster and suggests
    # nothing for a game without one.
    stands_in("trap 'echo through; exit 0' TERM INT\necho started $$\nwhile :; do sleep 0.02; done\n")
    bare = made.new_game(home=None, away=None)
    for of, number in ((game, signal.SIGTERM), (game, signal.SIGINT), (bare, signal.SIGTERM)):
        process, script = begun(of)
        process.send_signal(number)
        assert ends(process, script, number) == (STOPPED, "through\n", DETECT_STOPPED), (of, number)
    assert base.tree(shifts) == held, base.tree(shifts)
    assert base.tree(bare / "_hockeymon" / "shifts") == ["shifts-3.evidence"], base.tree(bare / "_hockeymon")
    # Without a stop the game without a roster is answered with what the evidence suggests.
    stands_in("exit 0\n")
    result = run("detect", bare)
    assert result.returncode == MISSING and result.stdout != "" and result.stderr.startswith(
        "hstream-shifts detect: the game has no roster, and shifts are found for the numbers of one: "), result
    # That suggestion is a result: where it cannot be written the detection fails, and says which text it was.
    with open("/dev/full", "wb") as full:
        result = subprocess.run([str(copied), "detect", str(bare)], stdout=full, stderr=subprocess.PIPE, text=True,
                                stdin=subprocess.DEVNULL, env=environment, timeout=60)
    assert (result.returncode, result.stderr) == (
        FAILED, "hstream-shifts detect: cannot write the suggestion to the standard output: "
        f"{os.strerror(errno.ENOSPC)}\n"), result
    # A detection's solve whose list has its name where the flush of the shift directory fails: the solve's
    # line and the status of a failure, and the list stands.
    flushed = made.new_game()
    listed = flushed / "_hockeymon" / "shifts" / "shifts-3.json"
    shim = base.slow(types.SimpleNamespace(directory=flushed / "_hockeymon" / "shifts"), directory_error=errno.EIO)
    result = run("detect", flushed, env={**environment, **{name: shim[name] for name in (
        "LD_PRELOAD", "HSTREAM_SLOW_FILES_IN", "HSTREAM_DIRECTORY_FSYNC_ERROR")}})
    assert (result.returncode, result.stderr) == (
        FAILED, f"hstream-shifts solve: {base.left_unflushed(listed)}\n"), result
    assert json.loads(listed.read_text())["source"]["kind"] == "detected" and (
        "_hockeymon/shifts/shifts-3.json", "file", "saved-state", "shifts") in base.inventory(flushed), (
            base.inventory(flushed))

    # A stop that reaches the tool after it has set its answer to one and before it starts the scan's program
    # starts no scan, and so no detection: the scan's line, and nothing suggested or solved. The shim makes
    # the tool wait where it looks for the program, and the stop is sent into that wait.
    stands_in("echo started\nexit 0\n")
    slowed = {**environment, "LD_PRELOAD": str(base.SHIM), "HSTREAM_SLOW_ACCESS_OF": str(alone / program.name),
              "HSTREAM_SLOW_ACCESS_MS": "60000"}
    for number in (signal.SIGTERM, signal.SIGINT):
        process = subprocess.Popen([str(copied), "detect", str(game)], text=True, stdin=subprocess.DEVNULL,
                                   env=slowed, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            base.wait_until(lambda: base.handles(process.pid, number) and base.sleeps(process.pid),
                            "the tool to look for the program")
            process.send_signal(number)
            output, errors = process.communicate(timeout=30)
        finally:
            if process.poll() is None:
                process.kill()
        assert (process.returncode, output, errors) == (
            STOPPED, "", "hstream-shifts scan: stopped; nothing was written\n"), (number, process.returncode, errors)
    assert base.tree(shifts) == held, base.tree(shifts)

    # Under --follow-stdin the program is handed the switch and the standard input, and the tool reads that
    # input once the program has ended. Its end stops the detection there, and so does a line `q` that the
    # scan left unread; an input that stays open and says nothing stops nothing.
    stands_in('printf "%s\\n" "$@"\n')
    handed = f"--follow-stdin\n--\n{game}\n"
    result = run("detect", game, "--follow-stdin")
    assert (result.returncode, result.stdout, result.stderr) == (STOPPED, handed, DETECT_STOPPED), result

    def followed(text):
        """`detect --follow-stdin` with a standard input that holds `text` and stays open until the command
        has ended."""
        read_end, write_end = os.pipe()
        try:
            os.write(write_end, text)
            return run("detect", game, "--follow-stdin", stdin=read_end)
        finally:
            os.close(read_end)
            os.close(write_end)

    for text in (b"q\n", b"quit\r\n", b"a line that stops nothing\nq\n"):
        result = followed(text)
        assert (result.returncode, result.stdout, result.stderr) == (STOPPED, handed, DETECT_STOPPED), (text, result)
    assert base.tree(shifts) == held, base.tree(shifts)
    result = followed(b"a line that stops nothing\n")
    assert result.stdout.startswith(handed), result
    result.stdout = result.stdout[len(handed):]
    solved_lines(result, "shifts-3.evidence", shifts / "shifts-3.json")


def detect_of_a_run_no_list_can_state(scans):
    """A game whose directory is named in another encoding than UTF-8, with a run that recorded the name as
    its id: `detect` ends as `scan` does there, with the real program's refusal where its scan starts, before
    a model is opened or a picture read, and with the status of something refused. It solves nothing and
    leaves nothing: a list of that run could not be written."""
    games = scans.games
    drawn = games.new()
    base.written(scans.maker, "h264", drawn / base.SCAN_ARCHIVE)
    base.write_run(drawn / base.SCAN_DATABASE, games.schema, 120, rate=(30, 1))
    latin = os.fsencode(games.new().parent) + b"/game-\xe9"
    os.mkdir(latin)
    with open(latin + b"/game-\xe9-program_4k_output-with-audio-3.mp4", "wb") as copy:
        copy.write((drawn / base.SCAN_ARCHIVE).read_bytes())
    shutil.copyfile(drawn / base.SCAN_DATABASE, latin + b"/game-\xe9_telemetry-3.db")
    recorded = sqlite3.connect(os.fsdecode(latin + b"/game-\xe9_telemetry-3.db"))
    recorded.execute("UPDATE runs SET game_id = CAST(? AS TEXT)", (b"game-\xe9",))
    recorded.commit()
    recorded.close()
    held = sorted(os.listdir(latin))
    result = subprocess.run([os.fsencode(games.tool), b"detect", latin, b"--work-dir",
                             os.fsencode(scans.work_of(drawn))], env=scans.environment(None, None),
                            capture_output=True, timeout=120, stdin=subprocess.DEVNULL)
    assert (result.returncode, result.stdout, result.stderr) == (
        REFUSED, b"", b"hstream-shifts scan: a shift list cannot state this run: game_id must be UTF-8\n"), result
    assert sorted(os.listdir(latin)) == held and scans.kept(drawn) == [], (os.listdir(latin), scans.kept(drawn))


def detect_without_a_decoder(scans):
    """A build that decodes no picture in software: `detect` ends as `scan` does there, in the words of the
    real program and with the status of something missing, and solves nothing though the game has a roster."""
    games = scans.games
    game = games.new()
    base.written(scans.maker, "h264", game / base.SCAN_ARCHIVE)
    base.write_run(game / base.SCAN_DATABASE, games.schema, 120, rate=(30, 1))
    assert scans.run("roster", game, "--set", "home=17", "--own", "home").returncode == DONE
    shifts = game / "_hockeymon" / "shifts"
    held = base.tree(shifts)
    scanned = scans.scan(game)
    assert scanned.returncode == MISSING and scanned.stdout == "", scanned
    (line,) = base.said(scanned.stderr)
    assert line.startswith("hstream-shifts scan: this build cannot decode the archive's pictures: "), line
    result = scans.run("detect", game, "--work-dir", scans.work_of(game))
    assert (result.returncode, result.stdout, base.said(result.stderr)) == (MISSING, "", [line]), result
    assert base.tree(shifts) == held and scans.kept(game) == [], (base.tree(shifts), scans.kept(game))


def detect_stopped_in_its_scan(scans):
    """A stop that is sent to the tool alone while its `detect` scans, with the real program: the scan is a
    process of its own, the program beside the tool, with the tool's standard input, output and error; the
    stop is sent on to it, and the detection ends with the scan's status and solves nothing. The next
    detection scans and solves."""
    config = scans.baseline((("shifts", "scan", "minimum_look_interval_ms"), "0"))
    game = scans.game()
    work = scans.work_of(game)
    assert scans.run("roster", game, "--set", "home=17", "--own", "home").returncode == DONE
    shifts = game / "_hockeymon" / "shifts"
    held = base.tree(shifts)
    # The detection's output goes into a pipe that takes no more: its scan waits at its first line of progress.
    read_end, write_end = base.full_pipe()
    process = scans.start("detect", game, "--work-dir", work, config=config, stdout=write_end)
    os.close(write_end)
    base.wait_until(lambda: any(line.startswith("hstream-shifts scan: scanning ") for line in base.peek(process)),
                    "the detection's scan to reach its long work")
    program = base.program_of(process)
    assert program not in (None, process.pid), program
    assert os.readlink(f"/proc/{program}/exe") == str(scans.games.tool.with_name("hstream-shifts-scan")), program
    assert base.standard_descriptors(program) == base.standard_descriptors(process.pid), program
    # The signal goes to the tool's process alone, as a supervisor sends it.
    process.send_signal(signal.SIGTERM)
    base.drain(read_end)
    errors = process.said.decode() + process.stderr.read()
    assert process.wait(timeout=60) == STOPPED, (process.returncode, errors)
    # The scan's line, once, and no line of a detection or a solve after it; the program ended before the
    # tool did, and the game holds what it held.
    assert base.said(errors)[1:] == ["hstream-shifts scan: stopped; nothing was written"], errors
    assert not Path(f"/proc/{program}").exists(), program
    assert base.tree(shifts) == held and scans.kept(game) == [], (base.tree(shifts), scans.kept(game))
    process.stderr.close()
    result = scans.run("detect", game, "--work-dir", work)
    assert result.returncode == DONE and (shifts / "shifts-3.json").exists(), result
    assert "solved shifts-3.evidence with the roster of revision 1: 1 skater, 1 shift " in result.stdout, result.stdout


def detect_end_to_end(made, scans):
    """`detect` on the scan's made-up run: without a roster, then with one; and the way on to a video."""
    game = scans.game()
    shifts = game / "_hockeymon" / "shifts"
    evidence = shifts / "shifts-3.evidence"
    work = scans.work_of(game)
    # What `detect` is told of the run and of the game's id goes to its scan: a run the game does not have and
    # an id its files do not carry end the detection as they end a scan, with the scan's own words, before
    # anything is suggested or solved.
    for words in (("--run", "7"), ("--game-id", "another-game")):
        result = scans.run("detect", game, *words, "--work-dir", work)
        scanned = scans.run("scan", game, *words, "--work-dir", work)
        assert scanned.returncode not in (DONE, USAGE) and scanned.stdout == "", (words, scanned)
        assert (result.returncode, result.stdout, result.stderr) == (
            scanned.returncode, "", scanned.stderr), (words, result)
        assert not shifts.exists() or base.tree(shifts) == [], (words, base.tree(shifts))
    # Without a roster: the scan, what the evidence suggests, and the status of something missing.
    result = scans.run("detect", game, "--run", "3", "--game-id", "game-a", "--work-dir", work)
    assert result.returncode == MISSING, result
    lines = [line for line in result.stdout.splitlines() if not line.startswith("HSTREAM_SHIFTS")]
    assert re.fullmatch(r"scanned 60 instants and 360 looks, of which the gate kept \d+: .+", lines[0]), lines
    # One player's number, read on one tracker id all through: one sighting, which is too few for a number
    # to be suggested. What the scan read is said all the same.
    # The scan says the numbers it read, once: the suggestion does not say them again.
    assert lines[-5:] == [
        "numbers read, with the looks that read each (1 number): 17:60",
        "the numbers shifts-3.evidence shows again and again, on each of two sweater colours:",
        "  one side:  no number", "  the other: no number",
        "no number shows often enough for a side to be typed from it"], lines
    said = base.said(result.stderr)
    assert said[-1] == (f"hstream-shifts detect: the game has no roster, and shifts are found for the numbers of one: "
                        f"type it with `hstream-shifts roster {game} --set SIDE=LIST`, a side at least, and run "
                        f"`hstream-shifts solve {game}`"), said
    assert evidence.exists() and base.tree(shifts) == [".lock", "shifts-3.evidence", "work"], base.tree(shifts)
    before = evidence.stat()
    result = scans.run("roster", game, "--suggest")
    assert result.returncode == DONE and result.stdout.splitlines()[-1] == (
        "numbers read, with the looks that read each (1 number): 17:60"), result
    # The roster typed from it; `detect` again finds the scan done and solves.
    assert scans.run("roster", game, "--set", "home=17", "--own", "home").returncode == DONE
    result = scans.run("detect", game, "--work-dir", work)
    assert result.returncode == DONE, result
    steps, lines = progress(result.stdout)
    assert lines[0] == (f"{evidence} is the evidence of this run, archive, reader and settings already: nothing was "
                        "scanned. --restart scans the run anew"), lines
    assert steps[0] == (0, 4) and steps[-1] == (4, 4), steps
    assert lines[1] == ("solved shifts-3.evidence with the roster of revision 1: 1 skater, 1 shift of which 0 "
                        f"without a read, 0 candidates: {shifts / 'shifts-3.json'}"), lines[1]
    assert lines[2].startswith("home: 1 skater, 1 shift; fewer than five named in 99.9% of the play"), lines[2]
    assert lines[3].startswith("away: 0 skaters, 0 shifts"), lines[3]
    assert lines[4] == ("warning: the roster lists no player of away, and the evidence shows no number often enough "
                        "on the other sweaters to suggest one: away has no player, and a number both sides wear "
                        "cannot be placed"), lines[4]
    assert lines[5] == ("warning: the two sides' sweaters could not be told apart by colour: too few looks read a "
                        "number only one side's roster lists. A number both sides wear cannot be placed"), lines[5]
    # Under the warnings, how a command answers the first of them.
    assert lines[6] == f"`hstream-shifts roster {game} --set away=LIST` says who played for away", lines[6]
    assert len(lines) == 8, lines
    assert (evidence.stat().st_ino, evidence.stat().st_mtime_ns) == (before.st_ino, before.st_mtime_ns)
    document = json.loads((shifts / "shifts-3.json").read_text())
    # The run begins at 171 s of the game and lasts a quarter of a minute: one shift of the standing player
    # whose number the pictures show, from the run's first sample on.
    (player,) = document["players"]
    assert (player["side"], player["number"]) == ("home", "17") and len(player["shifts"]) == 1, player
    shift = player["shifts"][0]
    assert shift["start_ms"] == 171000 and 171000 + 13000 <= shift["end_ms"] <= 171000 + 17000, shift
    assert shift["reads"] >= 50 and not shift["inferred"] and shift["best_look"]["text"] == "17", shift
    assert document["source"]["database"] == base.SCAN_DATABASE and document["source"]["run_id"] == base.SCAN_RUN
    assert document["source"]["archive"]["name"] == base.SCAN_ARCHIVE and document["clock"]["origin_ns"] == 171000000000
    assert document["source"]["evidence"]["sha256"] == hashlib.sha256(evidence.read_bytes()).hexdigest()
    assert base.inventory(game) == [
        ("_hockeymon/shifts", "directory", "saved-state", "shifts"),
        ("_hockeymon/shifts/.lock", "file", "recovery", "shifts"),
        ("_hockeymon/shifts/roster.json", "file", "saved-state", "shifts"),
        ("_hockeymon/shifts/shifts-3.evidence", "file", "saved-state", "shifts"),
        ("_hockeymon/shifts/shifts-3.json", "file", "saved-state", "shifts"),
        ("_hockeymon/shifts/work", "directory", "temporary", "shifts")], base.inventory(game)
    # list, correct and video on the detected list.
    result = scans.run("list", game)
    assert result.returncode == DONE and result.stdout.startswith(
        f"shifts-3: game game-a, detected in run {base.SCAN_RUN} of {base.SCAN_DATABASE}, made "), result
    assert re.search(r"^  17  1 shift, ", result.stdout, re.M), result.stdout
    result = scans.run("correct", game, "--player", "home:17", "--confirm", "1")
    assert result.returncode == DONE, result
    result = scans.run("video", game, "--player", "home:17")
    assert result.returncode == DONE, result
    videos = sorted(path.name for path in (game / "shifts").iterdir())
    assert videos == ["game-a-shifts-home-17-program_4k-3-v1.mp4",
                      "game-a-shifts-home-17-program_4k-3-v1.mp4.hstream-shift-video.json"], videos
    assert (game / "shifts" / videos[0]).stat().st_size > 10000, videos

    # What else a detection can meet once its scan is done. A roster that cannot be read.
    roster = shifts / "roster.json"
    kept = roster.read_text()
    roster.write_text("no roster")
    result = scans.run("detect", game, "--work-dir", work)
    assert result.returncode == FAILED and base.said(result.stderr)[-1].startswith(
        f"hstream-shifts detect: {roster}: is not JSON: "), result
    roster.write_text(kept)
    # The evidence of a second run beside the first: the run `detect` is told is the run it solves, and
    # without one the solve asks which.
    shutil.copyfile(evidence, shifts / "shifts-5.evidence")
    result = scans.run("detect", game, "--run", "3", "--work-dir", work)
    assert result.returncode == DONE and "solved shifts-3.evidence with the roster" in result.stdout, result
    result = scans.run("detect", game, "--work-dir", work)
    assert result.returncode == REFUSED and base.said(result.stderr)[-1] == (
        f"hstream-shifts solve: {game} has the evidence of more than one run: shifts-3.evidence, shifts-5.evidence. "
        "Say which with --run N"), result
    (shifts / "shifts-5.evidence").unlink()
    # One side typed is a roster to solve with, whichever side it is.
    assert scans.run("roster", game, "--set", "home=", "--set", "away=17").returncode == DONE
    result = scans.run("detect", game, "--work-dir", work)
    assert result.returncode == DONE, result
    assert "solved shifts-3.evidence with the roster of revision " in result.stdout, result.stdout
    assert any(line.startswith("away: 1 skater, 1 shift") for line in result.stdout.splitlines()), result.stdout
    # A roster of nobody again: the suggestion needs the solver's settings, and says which is missing.
    assert scans.run("roster", game, "--set", "away=").returncode == DONE
    config = scans.baseline((("shifts", "solver", "suggest", "side_share"), None))
    result = scans.run("detect", game, "--work-dir", work, config=config)
    assert result.returncode == CONFIGURATION and base.said(result.stderr)[-1] == (
        "hstream-shifts detect: shifts.solver.suggest.side_share is missing (the baseline is "
        f"{config / 'baseline.yaml'})"), result
    # A detection that is stopped ends as its scan does, and says and suggests nothing more.
    result = scans.run("detect", game, "--work-dir", work, "--follow-stdin")
    assert (result.returncode, result.stdout) == (STOPPED, ""), result
    assert base.said(result.stderr)[-1] == "hstream-shifts scan: stopped; nothing was written", result.stderr


def main(tool, maker, baseline, schema, table, cases_script):
    # A tool that went wrong could write without end: no file here is larger than a few megabytes.
    resource.setrlimit(resource.RLIMIT_FSIZE, (1 << 26, 1 << 26))
    spec = importlib.util.spec_from_file_location("solver_cases", cases_script)
    cases = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(cases)
    with tempfile.TemporaryDirectory(dir=os.environ.get("TEST_TMPDIR")) as directory:
        root = Path(directory)
        games = base.Games(tool, root, baseline, schema)
        made = Solves(games, maker, cases)
        solve_usage(made)
        by_files = solve_by_files(made)
        solve_in_a_game(made, by_files)
        solve_after_the_name(made)
        solve_refusals(made)
        solve_configuration(made)
        what_a_side_line_says(made)
        a_side_nobody_typed(made)
        detect_program(made)

        scans = base.Scans(games, maker, table)
        detect_of_a_run_no_list_can_state(scans)
        if not base.scan_no_pictures(scans):
            detect_without_a_decoder(scans)
            print("SKIPPED: this build decodes no picture in software, so `scan` refuses every archive by name: "
                  "`detect` on the scan's made-up run, end to end and stopped in its scan, did not run")
            return
        if scans.archive is None:
            print("SKIPPED: this host's ffmpeg encodes no H.264 from the pictures the test draws: `detect` on the "
                  "scan's made-up run, end to end and stopped in its scan, did not run")
            return
        detect_end_to_end(made, scans)
        detect_stopped_in_its_scan(scans)


if __name__ == "__main__":
    # A failed expectation ends the test with a status, not the interpreter with an exception.
    try:
        main(*(Path(argument).resolve() for argument in sys.argv[1:7]))
    except Exception:  # pylint: disable=broad-except
        traceback.print_exc()
        sys.exit(1)
