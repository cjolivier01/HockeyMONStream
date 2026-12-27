#!/usr/bin/env python3
"""Runs the built hstream-game-events on a scripted timeline, with the shipped baseline and with its own.

The tool reads the timeline and the baseline, and labels a goal with the baseline's two team names. The
baseline has no compiled-in fallback: a name that is missing, null or empty is refused by its key.
"""

import itertools
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

# The times of rink.scoreboard.events, as the shipped baseline has them.
EVENTS = (
    "confirm_seconds: 5, correction_seconds: 20, clock_standing_seconds: 2.5, gap_seconds: 10, "
    "running_clock_lead_seconds: 5, clock_stop_age_seconds: 90, clock_slack_seconds: 1.5, "
    "penalty_slack_seconds: 3, penalty_unread_seconds: 60, penalty_memory_seconds: 600, "
    "shortest_period_seconds: 60, board_reset_seconds: 120, misread_seconds: 120, period_named_seconds: 30, "
    "timeout_seconds: 180"
)


def timeline():
    """A hundred seconds of play, a whistle, and the home team's goal on the board four seconds after it."""
    state = {"second": 60, "clock": 900000, "home": 0}

    def reading():
        fields = {"home_score": state["home"], "away_score": 0, "period": 1,
                  "game_clock": {"display": "-", "milliseconds": state["clock"]}}
        return json.dumps({"schema": "hstream-scoreboard-reading-v1", "layout": "test",
                           "time_ns": state["second"] * 10**9, "fields": fields})

    lines = [json.dumps({"schema": "hstream-scoreboard-timeline-v1", "game_id": "game-42", "start_time_ms": 60000}),
             reading()]
    for running, seconds in ((True, 100), (False, 4)):
        for _ in range(seconds):
            state["second"] += 1
            state["clock"] -= 1000 if running else 0
            lines.append(reading())
    state["home"] = 1
    for _ in range(30):
        state["second"] += 1
        lines.append(reading())
    return "\n".join(lines) + "\n"


def run(tool, config, path):
    """The tool on a timeline, with a configuration root of the caller's."""
    return subprocess.run([str(tool), str(path)], env={**os.environ, "HM_CONFIG_ROOT": str(config)},
                          capture_output=True, text=True, timeout=60)


def goals(result):
    """The goals the tool printed, of a run that ended well."""
    assert result.returncode == 0, result
    events = [json.loads(line) for line in result.stdout.splitlines()]
    return [(event["id"], event["label"]) for event in events if event.get("kind") == "goal"]


def main(tool, baseline):
    # Under Bazel the scratch is the test's own directory.
    with tempfile.TemporaryDirectory(dir=os.environ.get("TEST_TMPDIR")) as directory:
        root = Path(directory)
        path = root / "game-42_scoreboard-1.jsonl"
        path.write_text(timeline())
        roots = itertools.count()

        def own(teams):
            """A configuration root whose baseline has the rules' times and these teams."""
            config = root / f"config-{next(roots)}"
            config.mkdir()
            (config / "baseline.yaml").write_text("rink: {scoreboard: {" + teams + "events: {" + EVENTS + "}}}\n")
            return config

        # The shipped baseline has all the tool reads: the goal is labelled with its home team's name.
        shipped = goals(run(tool, baseline.parent, path))
        assert shipped == [("goal:home:1-0", "Goal: HOME, 1-0, period 1 at 13:20")], shipped
        # A baseline of the test's own with two names: the label is the baseline's name.
        named = goals(run(tool, own("teams: {home: {name: Bears}, away: {name: Wave}}, "), path))
        assert named == [("goal:home:1-0", "Goal: Bears, 1-0, period 1 at 13:20")], named

        # A name that is missing, null, empty or no text at all is refused by its key, and nothing is printed.
        for teams, side in (
            ("", "home"),
            ("teams: unused, ", "home"),
            ("teams: {away: {name: Wave}}, ", "home"),
            ("teams: {home: {name: Bears}}, ", "away"),
            ("teams: {home: {name: Bears}, away: {color: '#F0F7FF'}}, ", "away"),
            ("teams: {home: {name: null}, away: {name: Wave}}, ", "home"),
            ("teams: {home: {name: Bears}, away: {name: ~}}, ", "away"),
            ('teams: {home: {name: ""}, away: {name: Wave}}, ', "home"),
            ('teams: {home: {name: Bears}, away: {name: ""}}, ', "away"),
            ("teams: {home: {name: [Bears]}, away: {name: Wave}}, ", "home"),
            ("teams: {home: {name: Bears}, away: {name: {first: Wave}}}, ", "away"),
        ):
            refused = run(tool, own(teams), path)
            assert refused.returncode == 1, (teams, refused)
            assert f"rink.scoreboard.teams.{side}.name" in refused.stderr, (teams, refused.stderr)
            assert refused.stdout == "", (teams, refused.stdout)

        # A timeline whose scores settle on more values than the rules take is refused: the tool says why, prints
        # no event and does not end well.
        endless = root / "endless_scoreboard-1.jsonl"
        endless.write_text("".join(
            json.dumps({"schema": "hstream-scoreboard-reading-v1", "layout": "test",
                        "time_ns": (value * 10 + at) * 10**9, "fields": {"home_score": value}}) + "\n"
            for value in range(4201) for at in (0, 5)))
        refused = run(tool, baseline.parent, endless)
        assert refused.returncode == 1, refused.returncode
        assert "changes of score" in refused.stderr, refused.stderr
        assert refused.stdout == "", refused.stdout[:200]


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
