#!/usr/bin/env python3
"""Look through scoreboard readings for values a board cannot have shown.

Takes the JSON lines scripts/read_scoreboard.py prints, or a Program log with
HSTREAM_SCOREBOARD_READING records (a launch with rink.scoreboard.readings.log=true). Needs no record
of what the board showed: it counts, for each field, the readings with a value and without one, and
lists what a scoreboard does not do. A clock that rises, or falls faster than the time between two
readings. A score, a shot count or a period that goes down or jumps. A number that shows another
value for one reading and then the first one again. Each line is a place to look at the board, not a
verdict: a clock is set at a new period, and a scorekeeper corrects a score.

    check_readings.py readings.jsonl
"""

import argparse
import json
import sys
from pathlib import Path

RECORD = "HSTREAM_SCOREBOARD_READING "


def records(path):
    with path.open(encoding="utf-8", errors="replace") as stream:
        for line in stream:
            at = line.find(RECORD)
            text = line[at + len(RECORD) :] if at >= 0 else line.strip()
            if not text.startswith("{"):
                continue
            try:
                record = json.loads(text)
            except ValueError:
                continue
            if (
                isinstance(record, dict)
                and isinstance(record.get("fields"), dict)
                and isinstance(record.get("time_ns"), int)
            ):
                yield record


def text_of(value):
    return value["display"] if isinstance(value, dict) else str(value)


def clock_step(name, elapsed, before, after):
    """What is odd about a clock going from one reading to the next, or None."""
    change = after["milliseconds"] - before["milliseconds"]
    whole_seconds = ":" in before["display"] or ":" in after["display"]
    if change > 0:
        if not whole_seconds and change <= 300:
            # The filter's known limit ("What stays unknown" in docs/scoreboard-readings.md): for a
            # moment after a clock in tenths stops, the reading is a tenth or two below the board.
            return (
                f"{name} rose {change // 100} tenths {before['display']} -> {after['display']} "
                "(a clock in tenths that stopped)"
            )
        kind = "was set" if change >= 60_000 else "rose"
        return f"{name} {kind} {before['display']} -> {after['display']}"
    slack = 1000 if whole_seconds else 200
    if -change > elapsed * 1000 + slack:
        return f"{name} fell {-change / 1000:g} s in {elapsed:g} s: {before['display']} -> {after['display']}"
    return None


def number_step(name, before, after):
    limit = 3 if name.endswith("_shots") else 1
    if name.endswith(("_score", "_shots")) or name == "period":
        if after < before:
            return f"{name} fell {before} -> {after}"
        if after - before > limit:
            return f"{name} jumped {before} -> {after}"
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("readings", type=Path, help="JSON lines of readings, or a log that holds the records")
    parser.add_argument("--all", action="store_true", help="list every finding (default: the first 60)")
    args = parser.parse_args()

    names, stats, findings = [], {}, []
    last = {}  # field -> (seconds, value) of its last reading with a value, in this stretch of time
    recent = {}  # field -> the last two values with their times, for a value shown for one reading
    count, first_time, previous_time, layout = 0, None, None, None
    try:
        for record in records(args.readings):
            seconds = record["time_ns"] / 1e9
            layout = record.get("layout", layout)
            if previous_time is not None and seconds < previous_time:
                findings.append(
                    (seconds, f"time went back from {previous_time:.1f} s: a seek, or another run in the same file")
                )
                last.clear()
                recent.clear()
            previous_time = seconds
            first_time = seconds if first_time is None else first_time
            count += 1
            for name, value in record["fields"].items():
                if name not in stats:
                    names.append(name)
                    stats[name] = {
                        "read": 0,
                        "null": 0,
                        "run": 0,
                        "longest": (0, None),
                        "values": {},
                        "run_start": None,
                    }
                field = stats[name]
                if value is None:
                    field["null"] += 1
                    field["run_start"] = seconds if field["run"] == 0 else field["run_start"]
                    field["run"] += 1
                    if field["run"] > field["longest"][0]:
                        field["longest"] = (field["run"], field["run_start"])
                    continue
                field["run"] = 0
                field["read"] += 1
                field["values"][text_of(value)] = field["values"].get(text_of(value), 0) + 1
                if name in last:
                    then, before = last[name]
                    odd = (
                        clock_step(name, seconds - then, before, value)
                        if isinstance(value, dict)
                        else number_step(name, before, value)
                    )
                    if odd:
                        findings.append((seconds, odd))
                last[name] = (seconds, value)
                if not isinstance(value, dict):
                    shown = recent.setdefault(name, [])
                    shown.append((seconds, value))
                    del shown[:-3]
                    if len(shown) == 3 and shown[0][1] == shown[2][1] != shown[1][1]:
                        findings.append(
                            (
                                shown[1][0],
                                f"{name} showed {shown[1][1]} for one reading between {shown[0][1]} and {shown[2][1]}",
                            )
                        )
    except OSError as exc:
        parser.exit(1, f"check_readings: {exc}\n")
    if not count:
        parser.exit(1, f"check_readings: no reading with a time in {args.readings}\n")

    print(
        f"{count} readings from {first_time:.1f} s to {previous_time:.1f} s"
        + (f', layout "{layout}"' if layout else "")
    )
    print(f"{'field':28s} {'read':>6s} {'null':>6s}  longest run of nulls; values")
    for name in names:
        field = stats[name]
        longest, start = field["longest"]
        run = f"{longest} from {start:.1f} s" if longest else "none"
        values = list(field["values"])
        listed = " ".join(values[:6]) + (f" ... {values[-1]} ({len(values)} values)" if len(values) > 6 else "")
        print(f"{name:28s} {field['read']:6d} {field['null']:6d}  {run}; {listed}")
    findings.sort(key=lambda item: item[0])
    print(f"\n{len(findings)} findings" + (":" if findings else ""))
    for seconds, text in findings if args.all else findings[:60]:
        print(f"  {seconds:9.1f} s  {text}")
    if len(findings) > 60 and not args.all:
        print(f"  ... {len(findings) - 60} more (--all)")


if __name__ == "__main__":
    try:
        main()
    except BrokenPipeError:
        sys.exit(0)
