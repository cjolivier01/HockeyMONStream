#!/usr/bin/env python3
"""Write solver_vote_cases.inc: what the measured shift solver, whole, makes of the made-up games.

src/libs/shifts/SolverVote.cpp and SolverSuggest.cpp are a port of a solver that was written and measured in
Python with numpy. That program is not part of the repository. solver_cases.py makes small games by formula
and names the runs of them; this script names the runs the vote is held to, which are those and a few more
that change the vote's settings or leave a decoder out, and the cases of the roster suggestion, and writes
down what that program answered for each, so that shift_solver_test can hold the port to it: the same shifts,
candidates and unnamed stretches, second for second, the same confidences to the three decimals a list
keeps, and their sums to the digits two programs with their own exponentials and logarithms share.

usage:
  python3 solver_vote_cases.py runs
      the runs and the suggestion's cases as JSON
  python3 solver_vote_cases.py table RESULTS.json > solver_vote_cases.inc
      RESULTS.json  what the measured program answered for each, as the tool beside the program writes it
  python3 solver_vote_cases.py check solver_vote_cases.inc
      whether the table's runs and cases, with their settings, are this script's: the test
      //src/libs/shifts:solver_vote_cases_test

A digest is solver_cases.py's: FNV-1a's step taken a 64-bit word at a time.
"""
import json
import os
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import solver_cases  # noqa: E402

# The decoders, in the order of their names: a candidate's decoder is its place here.
DECODERS = ["lineup", "paths", "presence"]

# Runs of the vote beside those of solver_cases.py: a name, the run it is made of, the settings of
# `shifts.solver.vote` it changes and, for some, the decoders it takes. The baseline's values leave untried:
# a vote of one and of three, a clean-up that closes nothing and one that closes much, and a vote with one
# or two decoders, where the count a skater needs comes down to the decoders there are.
MORE = [
    dict(name="one_vote", of="standing_body", settings={"votes_needed": 1}),
    dict(name="three_votes", of="two_lines", settings={"votes_needed": 3}),
    dict(name="no_merge", of="few_reads", settings={"merge_gap_s": 0, "min_shift_s": 1, "unnamed_min_s": 1}),
    dict(name="wide_merge", of="change_on_the_fly",
         settings={"merge_gap_s": 12, "min_shift_s": 20, "unnamed_min_s": 30}),
    dict(name="only_presence", of="two_lines", settings={}, decoders=["presence"]),
    dict(name="only_paths", of="change_on_the_fly", settings={}, decoders=["paths"]),
    dict(name="only_lineup", of="short_bench", settings={}, decoders=["lineup"]),
    dict(name="without_presence", of="player_never_read", settings={}, decoders=["lineup", "paths"]),
    dict(name="without_paths", of="misread_team_mate", settings={}, decoders=["lineup", "presence"]),
    dict(name="without_lineup", of="number_on_both_teams", settings={}, decoders=["paths", "presence"]),
    dict(name="three_votes_of_two", of="one_digit_number", settings={"votes_needed": 3},
         decoders=["lineup", "presence"]),
]

# The roster suggestion's cases: a name, the game, the settings of `shifts.solver.suggest` it changes and,
# for some, the team whose roster is known: its numbers are then the run's roster of that team.
SUGGEST = [dict(name=game, game=game, settings={}) for game in solver_cases.GAMES] + [
    dict(name="known_a", game="number_the_roster_lacks", settings={}, known="A", run="number_the_roster_lacks"),
    dict(name="known_b", game="one_digit_number", settings={}, known="B", run="one_digit_number"),
    dict(name="strict", game="two_lines",
         settings={"confidence": 0.9, "min_reads": 3, "min_sightings": 6, "min_minutes": 5}),
    dict(name="loose", game="misread_team_mate",
         settings={"confidence": 0.5, "min_reads": 1, "chain_gap_s": 2, "contest_margin_s": 1, "min_sightings": 2,
                   "min_minutes": 1, "weak_min_sightings": 3, "weak_min_minutes": 2, "max_shared": 0.9,
                   "side_share": 0.55}),
    dict(name="many_looks_needed", game="same_twice", settings={"min_looks": 100000}),
    dict(name="one_round", game="near_colours", settings={"rounds": 1}),
    dict(name="shared", game="second_reader", settings={"max_shared": 0.05, "weak_min_sightings": 4,
                                                        "weak_min_minutes": 2}),
]


def runs():
    """Every run of the vote: solver_cases.py's, each with the baseline's settings, then the ones above."""
    out = [dict(name=run["name"], of=run["name"], settings={}) for run in solver_cases.RUNS]
    return out + [dict(run) for run in MORE]


def number(value):
    """A double as C++ reads it back to the same bits."""
    return repr(float(value))


def setting_rows(macro, case):
    return ["%s(%s, %s, %s)" % (macro, case["name"], key, number(case["settings"][key]))
            for key in sorted(case["settings"])]


def decoder_rows(run):
    if "decoders" not in run:
        return []
    return ["SOLVER_VOTE_CASE_DECODERS(%s, %s)" % (
        run["name"], ", ".join("true" if name in run["decoders"] else "false" for name in DECODERS))]


def known_rows(case):
    if "known" not in case:
        return []
    return ["SOLVER_SUGGEST_CASE_KNOWN(%s, '%s', %s)" % (case["name"], case["known"], case["run"])]


def thousandths(value):
    """A value a list keeps to three decimals, as the whole number of thousandths it is rounded to."""
    return int(round(round(value, 3) * 1000))


def write_table(results_path):
    with open(results_path) as f:
        results = json.load(f)
    print("// Made by solver_vote_cases.py from what the measured solver answered: do not edit.")
    print("// SOLVER_VOTE_CASE_SETTING(run, key of shifts.solver.vote, its value)")
    print("// SOLVER_VOTE_CASE_DECODERS(run, whether it takes decoder L, decoder T, decoder P)")
    print("// SOLVER_VOTE_CASE_RUN(run, the run of solver_cases.py it is made of, seconds, whether decoder L,")
    print("//                      T and P had a say, skaters, shifts, candidates, unnamed stretches, digest of")
    print("//                      the unnamed stretches: team, start, end, places)")
    print("// SOLVER_VOTE_CASE_SKATER(run, team, number, whether he is never read, his shifts, digest of their")
    print("//                         starts, ends and reads, digest of their confidences, votes and posteriors")
    print("//                         in thousandths, the sums of the three as they are, his candidates, digest")
    print("//                         of their starts, ends, decoders and reads, digest of their confidences and")
    print("//                         posteriors in thousandths, the sums of the two as they are)")
    print("// SOLVER_SUGGEST_CASE_SETTING(case, key of shifts.solver.suggest, its value)")
    print("// SOLVER_SUGGEST_CASE_KNOWN(case, the team whose roster is known, the run whose roster it is)")
    print("// SOLVER_SUGGEST_CASE(case, game, whether two sides were found, numbers of the one side, of the"
          " other)")
    print("// SOLVER_SUGGEST_CASE_NUMBER(case, side, number, its sightings on that side, the minutes they begin"
          " in)")
    for run in runs():
        r = results["runs"][run["name"]]
        for row in setting_rows("SOLVER_VOTE_CASE_SETTING", run) + decoder_rows(run):
            print(row)
        words = []
        for u in r["unnamed"]:
            words += [ord(u["team"]), u["start"], u["end"], u["slots"]]
        print("SOLVER_VOTE_CASE_RUN(%s, %s, %d, %s, %d, %d, %d, %d, 0x%016xull)" % (
            run["name"], run["of"], r["seconds"],
            ", ".join("true" if name in r["decoders"] else "false" for name in DECODERS),
            len(r["skaters"]), sum(len(s["shifts"]) for s in r["skaters"]),
            sum(len(s["candidates"]) for s in r["skaters"]), len(r["unnamed"]), solver_cases.digest_words(words)))
        for skater in r["skaters"]:
            places, rounded = [], []
            confidence = votes = posterior = 0.0
            for shift in skater["shifts"]:
                places += [shift["start"], shift["end"], shift["reads"]]
                rounded += [thousandths(shift["confidence"]), thousandths(shift["votes"]),
                            thousandths(shift["posterior"])]
                confidence += shift["confidence"]
                votes += shift["votes"]
                posterior += shift["posterior"]
            c_places, c_rounded = [], []
            c_confidence = c_posterior = 0.0
            for candidate in skater["candidates"]:
                c_places += [candidate["start"], candidate["end"], DECODERS.index(candidate["decoder"]),
                             candidate["reads"]]
                c_rounded += [thousandths(candidate["confidence"]), thousandths(candidate["posterior"])]
                c_confidence += candidate["confidence"]
                c_posterior += candidate["posterior"]
            print("SOLVER_VOTE_CASE_SKATER(%s, '%s', %d, %s, %d, 0x%016xull, 0x%016xull, %s, %s, %s, "
                  "%d, 0x%016xull, 0x%016xull, %s, %s)" % (
                      run["name"], skater["team"], skater["number"], "true" if skater["never_read"] else "false",
                      len(skater["shifts"]), solver_cases.digest_words(places), solver_cases.digest_words(rounded),
                      number(confidence), number(votes), number(posterior), len(skater["candidates"]),
                      solver_cases.digest_words(c_places), solver_cases.digest_words(c_rounded),
                      number(c_confidence), number(c_posterior)))
    for case in SUGGEST:
        r = results["suggest"][case["name"]]
        for row in setting_rows("SOLVER_SUGGEST_CASE_SETTING", case) + known_rows(case):
            print(row)
        print("SOLVER_SUGGEST_CASE(%s, %s, %s, %d, %d)" % (
            case["name"], case["game"], "true" if r["found"] else "false", len(r["sides"][0]), len(r["sides"][1])))
        for side in (0, 1):
            for row in r["sides"][side]:
                print("SOLVER_SUGGEST_CASE_NUMBER(%s, %d, %d, %d, %d)" % (
                    case["name"], side, row["number"], row["sightings"], row["minutes"]))


def check(table_path):
    """0 when the table's runs and cases, in order, and the settings each changes are this script's."""
    listed, cases, rows = [], [], []
    with open(table_path) as f:
        for line in f:
            if line.startswith("SOLVER_VOTE_CASE_RUN(") or line.startswith("SOLVER_SUGGEST_CASE("):
                fields = [x.strip() for x in line[line.index("(") + 1:line.rindex(")")].split(",")]
                (listed if line.startswith("SOLVER_VOTE") else cases).append((fields[0], fields[1]))
            elif line.startswith(("SOLVER_VOTE_CASE_SETTING(", "SOLVER_VOTE_CASE_DECODERS(",
                                  "SOLVER_SUGGEST_CASE_SETTING(", "SOLVER_SUGGEST_CASE_KNOWN(")):
                rows.append(line.strip())
    want = [(run["name"], run["of"]) for run in runs()]
    want_cases = [(case["name"], case["game"]) for case in SUGGEST]
    want_rows = [row for run in runs() for row in setting_rows("SOLVER_VOTE_CASE_SETTING", run) + decoder_rows(run)]
    want_rows += [row for case in SUGGEST
                  for row in setting_rows("SOLVER_SUGGEST_CASE_SETTING", case) + known_rows(case)]
    status = 0
    if listed != want:
        print("the table's runs are not this script's: %s against %s" % (listed, want))
        status = 1
    if cases != want_cases:
        print("the table's cases of the suggestion are not this script's: %s against %s" % (cases, want_cases))
        status = 1
    if rows != want_rows:
        print("the table's settings, decoders and known teams are not this script's: %s against %s" % (
            rows, want_rows))
        status = 1
    if status == 0:
        print("solver_vote_cases.inc is of the %d runs and the %d cases this script names" % (
            len(want), len(want_cases)))
    return status


def main():
    if len(sys.argv) == 2 and sys.argv[1] == "runs":
        json.dump({"runs": runs(), "suggest": SUGGEST, "decoders": DECODERS}, sys.stdout)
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
