#!/usr/bin/env python3
"""Write solver_presence_cases.inc: what the measured shift solver's decoder P makes of the made-up games.

src/libs/shifts/SolverPresence.cpp is a port of a decoder that was written and measured in Python with numpy.
That program is not part of the repository. solver_cases.py makes small games by formula and names the runs
of them; this script names the runs decoder P is held to, which are those and a few more that change the
decoder's settings or where the play begins, and writes down what that program's decoder P answered for each,
so that solver_presence_test can hold the port to it: the same sightings out, bit for bit, and the same
seconds shown; each skater's probabilities and his own multipliers to the digits two programs with their own
sums, exponentials and logarithms share.

usage:
  python3 solver_presence_cases.py runs
      the runs as JSON: each a name, the run of solver_cases.py it is made of, the settings it changes and,
      for one, the second its play is made to begin at
  python3 solver_presence_cases.py table RESULTS.json > solver_presence_cases.inc
      RESULTS.json  what the measured program answered for each run, as the tool beside the program writes it
  python3 solver_presence_cases.py check solver_presence_cases.inc
      whether the table's runs, their settings and their faceoffs are this script's: the test
      //src/libs/shifts:solver_presence_cases_test

A digest is solver_cases.py's: FNV-1a's step taken a 64-bit word at a time.
"""
import json
import os
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import solver_cases  # noqa: E402

# The clean-up the vote gives decoder P's seconds: holes of this many seconds or less are closed, then pieces
# shorter than the second number are dropped. They are the vote's settings; here they are the measured
# program's.
MERGE_GAP_S, MIN_SHIFT_S = 3, 5

# Runs of decoder P beside those of solver_cases.py: a name, the run it is made of, and the settings of
# `shifts.solver.presence` it changes. Each changes what the baseline's values leave untried: no mates, no
# sync, a chain of one phase and of many, periods that leave seconds out, and every setting at another
# value, each at one of its own. One changes the evidence instead: with `faceoff_s`, the run's first play
# stretch and its period begin at that second, so that the grid's first second is play.
MORE = [
    dict(name="play_from_the_start", of="two_lines", settings={}, faceoff_s=0),
    dict(name="no_mates", of="two_lines", settings={"mate_weight": 0}),
    dict(name="no_sync", of="change_on_the_fly", settings={"sync_beta": 0}),
    dict(name="one_phase", of="two_lines", settings={"shift_phases": 1, "rest_phases": 1}),
    dict(name="many_phases", of="number_on_both_teams", settings={"shift_phases": 2, "rest_phases": 9}),
    dict(name="short_periods", of="player_never_read", settings={"period_lead_s": 3.5, "period_tail_s": 1.25}),
    dict(name="no_source", of="goalie_stands", settings={"mate_source_min_sightings": 1000}),
    dict(name="other_settings", of="misread_team_mate", settings={
        "chain_gap_s": 2, "contest_margin_s": 1, "colour_sighting_cap": 2, "shift_mean_s": 40, "skaters_on": 4,
        "boundary_at_stoppage": 0.6, "switch_cap": 0.2, "period_lead_s": 4, "period_tail_s": 2,
        "price_iterations": 7, "price_step": 0.5, "price_step_halves_after": 5, "price_min_stretch_s": 60,
        "price_bounds": [-1, 2], "sync_beta": 1.5, "sync_window_s": 2, "sync_damping": 0.3,
        "player_prior_sightings": 2, "player_multiplier_bounds": [0.5, 1.5], "mate_weight": 1.5,
        "mate_clip": 0.5, "mate_smoothing_s": 20, "mate_source_min_sightings": 3, "mate_rounds": 1,
        "mate_damping": 0.8, "on_threshold": 0.6}),
    dict(name="other_settings_two_readers", of="second_reader", settings={
        "chain_gap_s": 8, "contest_margin_s": 9, "colour_sighting_cap": 1, "shift_mean_s": 120, "shift_phases": 4,
        "rest_phases": 2, "skaters_on": 6, "boundary_at_stoppage": 0.95, "switch_cap": 0.9,
        "price_iterations": 12, "price_step": 2, "price_step_halves_after": 3, "price_min_stretch_s": 5,
        "price_bounds": [-6, 7], "sync_beta": 6, "sync_window_s": 9, "sync_damping": 0.9,
        "player_prior_sightings": 20, "player_multiplier_bounds": [0.25, 8], "mate_weight": 0.3,
        "mate_clip": 5, "mate_smoothing_s": 200, "mate_source_min_sightings": 6, "mate_rounds": 3,
        "mate_damping": 0.2, "on_threshold": 0.3}),
]


def runs():
    """Every run of decoder P: solver_cases.py's, each with the baseline's settings, then the ones above."""
    out = [dict(name=run["name"], of=run["name"], settings={}) for run in solver_cases.RUNS]
    return out + [dict(run) for run in MORE]


def faceoff_rows(run):
    if "faceoff_s" not in run:
        return []
    return ["SOLVER_PRESENCE_CASE_FACEOFF(%s, %d)" % (run["name"], run["faceoff_s"])]


def number(value):
    """A double as C++ reads it back to the same bits."""
    return repr(float(value))


def setting_rows(run):
    rows = []
    for key in sorted(run["settings"]):
        value = run["settings"][key]
        pair = value if isinstance(value, list) else [value, 0]
        rows.append(
            "SOLVER_PRESENCE_CASE_SETTING(%s, %s, %s, %s)" % (run["name"], key, number(pair[0]), number(pair[1])))
    return rows


def write_table(results_path):
    with open(results_path) as f:
        results = json.load(f)
    print("// Made by solver_presence_cases.py from what the measured solver's decoder P answered: do not edit.")
    print("// SOLVER_PRESENCE_CASE_CLEANUP(the hole the vote's clean-up closes, the piece it drops, in seconds)")
    print("// SOLVER_PRESENCE_CASE_SETTING(run, key of shifts.solver.presence, its value, a pair's second value)")
    print("// SOLVER_PRESENCE_CASE_FACEOFF(run, the second at which its first play stretch and its period begin"
          " instead)")
    print("// SOLVER_PRESENCE_CASE_RUN(run, the run of solver_cases.py it is made of, whether the decoder ran,"
          " seconds,")
    print("//                          seconds of play, seconds of a period, sightings, digest of them, sum of"
          " their colour)")
    print("// SOLVER_PRESENCE_CASE_SKATER(run, team, number, his sightings, his covered seconds, his multiplier"
          " on the ice,")
    print("//                             and off it, sum of his probabilities, their sum weighted by the second,"
          " seconds")
    print("//                             shown, digest of them, seconds shown after the clean-up, digest of them,")
    print("//                             the least distance of a probability from the threshold)")
    print("SOLVER_PRESENCE_CASE_CLEANUP(%d, %d)" % (MERGE_GAP_S, MIN_SHIFT_S))
    for run in runs():
        r = results[run["name"]]
        for row in setting_rows(run) + faceoff_rows(run):
            print(row)
        words = []
        s = r["sightings"]
        for i in range(len(s["track"])):
            words += [s["track"][i], s["number"][i], solver_cases.double_word(s["t0"][i]),
                      solver_cases.double_word(s["t1"][i]), s["reads"][i], s["stock"][i], s["contest"][i]]
        colour = 0.0
        for z in s["colour"]:
            colour += z
        print("SOLVER_PRESENCE_CASE_RUN(%s, %s, %s, %d, %d, %d, %d, 0x%016xull, %s)" % (
            run["name"], run["of"], "true" if r["ran"] else "false", r["seconds"], r["play_seconds"],
            r["active_seconds"], len(s["track"]), solver_cases.digest_words(words), number(colour)))
        for skater in r["skaters"]:
            total, weighted = 0.0, 0.0
            for second, p in enumerate(skater["posterior"]):
                total += p
                weighted += p * float(second % 97 + 1)
            on = [second for second, shown in enumerate(skater["on"]) if shown]
            cleaned = [second for second, shown in enumerate(skater["cleaned"]) if shown]
            row = ("SOLVER_PRESENCE_CASE_SKATER(%s, '%s', %d, %d, %d, %s, %s, %s, %s, "
                   "%d, 0x%016xull, %d, 0x%016xull, %s)")
            print(row % (
                run["name"], skater["team"], skater["number"], skater["sightings"], skater["covered"],
                number(skater["multipliers"][0]), number(skater["multipliers"][1]), number(total), number(weighted),
                len(on), solver_cases.digest_words(on), len(cleaned), solver_cases.digest_words(cleaned),
                number(skater["margin"])))


def check(table_path):
    """0 when the table's runs, in order, and the settings each changes are this script's."""
    listed, settings, cleanup = [], [], []
    with open(table_path) as f:
        for line in f:
            if line.startswith("SOLVER_PRESENCE_CASE_CLEANUP("):
                cleanup.append(line.strip())
            elif line.startswith("SOLVER_PRESENCE_CASE_RUN("):
                fields = [x.strip() for x in line[len("SOLVER_PRESENCE_CASE_RUN("):line.rindex(")")].split(",")]
                listed.append((fields[0], fields[1]))
            elif line.startswith("SOLVER_PRESENCE_CASE_SETTING(") or line.startswith("SOLVER_PRESENCE_CASE_FACEOFF("):
                settings.append(line.strip())
    want = [(run["name"], run["of"]) for run in runs()]
    want_settings = [row for run in runs() for row in setting_rows(run) + faceoff_rows(run)]
    status = 0
    if listed != want:
        print("the table's runs are not this script's: %s against %s" % (listed, want))
        status = 1
    if settings != want_settings:
        print("the table's settings and faceoffs are not this script's: %s against %s" % (settings, want_settings))
        status = 1
    if cleanup != ["SOLVER_PRESENCE_CASE_CLEANUP(%d, %d)" % (MERGE_GAP_S, MIN_SHIFT_S)]:
        print("the table's clean-up is not this script's: %s" % cleanup)
        status = 1
    if status == 0:
        print("solver_presence_cases.inc is of the %d runs this script names" % len(want))
    return status


def main():
    if len(sys.argv) == 2 and sys.argv[1] == "runs":
        json.dump({"runs": runs(), "merge_gap_s": MERGE_GAP_S, "min_shift_s": MIN_SHIFT_S}, sys.stdout)
        return 0
    if len(sys.argv) == 3 and sys.argv[1] == "table":
        write_table(sys.argv[2])
        return 0
    if len(sys.argv) == 3 and sys.argv[1] == "check":
        return check(sys.argv[2])
    sys.stderr.write(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
