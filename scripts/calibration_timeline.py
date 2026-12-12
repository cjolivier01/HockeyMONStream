#!/usr/bin/env python3
"""Print where a stitching calibration spent its time, from one run's log.

Usage: scripts/calibration_timeline.py LOG [--steps]

LOG is one of:
- a desktop run log (`HH:MM:SS.mmm text`), as written under
  `<output-root>/<game>/runs/<run>/telemetry.hstream-run-ui-*.log` and printed
  by the UI E2E test;
- the desktop's diagnostics `events.log` (`<epoch-ms> tid=N <category> text`,
  whose runner lines carry the same text);
- a capture of the CLI's stdout whose lines begin with epoch seconds and a
  fraction.
hstream-cli's own diagnostics `events.log` is not enough: it holds only what
passes GLib's print handler, which leaves out most stage records, the dialog
records and every HSTREAM_TIMING record. The tool says so when a log looks
like that.

The phases come from the records the applications already print. Time between
a dialog becoming ready and its answer is shown but left out of the machine
total: it is the operator's, plus whatever the dialog itself computes.
`HSTREAM_TIMING` records (docs/calibration-wall-time.md) are summed per step
and listed with --steps.

Offline tooling. Nothing here enters calibration or playback.
"""
import argparse
import re
import sys
from collections import OrderedDict

# (pattern, name of the phase that this record ENDS, operator wait)
# A phase runs from the previous boundary that appeared to the record that
# matches, so its name describes what precedes the record whichever earlier
# records the run printed.
BOUNDARIES = [
    (r"stitching calibration clean command", "UI before the clean helper", False),
    (r"pipeline command ", "clean helper process", False),
    (r"HSTREAM_CALIBRATION stage=input status=complete", "start to captured or retained frames", False),
    (r"HSTREAM_CALIBRATION stage=features status=started", "write and tag calibration stills", False),
    (r"HSTREAM_CALIBRATION stage=features status=complete", "load stills and match features", False),
    (r"HSTREAM_CALIBRATION stage=optimizer status=complete", "Hugin project and optimizer", False),
    (r"HSTREAM_CALIBRATION stage=projection status=complete", "projection", False),
    (r"HSTREAM_RINK_LEVELING status=ready", "before the leveling dialog", False),
    (r"HSTREAM_RINK_LEVELING status=(selected|skipped)", "leveling dialog", True),
    (r"HSTREAM_PROJECTION_CROP status=ready", "apply leveling", False),
    (r"HSTREAM_PROJECTION_CROP status=selected", "crop dialog", True),
    (r"HSTREAM_CALIBRATION stage=canvas status=started", "before the canvas stage", False),
    (r"HSTREAM_CALIBRATION stage=canvas status=complete", "maps, seam, panorama, publication", False),
    (r"HSTREAM_CALIBRATION stage=rink-mask status=started message=Preparing", "load stitcher, tear down, configure mask pass", False),
    (r"HSTREAM_CALIBRATION stage=rink-mask status=started message=Looking", "mask graph to its frame", False),
    (r"HSTREAM_CALIBRATION stage=rink-mask status=complete", "mask input capture, rink model, publication", False),
    (r"HSTREAM_CALIBRATION stage=calibration status=complete", "up to calibration complete", False),
    (r"HSTREAM_CALIBRATION stage=playback-restart status=complete", "tear down and rebuild for playback", False),
    (r"GPU preview ready channel=stitched", "first stitched frame", False),
    (r"scoreboard selector opened", "scoreboard proposal", False),
    (r"scoreboard selection complete", "scoreboard dialog", True),
    (r"GPU preview ready channel=program", "first Program frame", False),
]
BOUNDARIES = [(re.compile(pattern), name, wait) for pattern, name, wait in BOUNDARIES]
TIMING = re.compile(r"HSTREAM_TIMING scope=(\S+) step=(\S+) ms=([0-9.]+)(?: detail=(.*))?$")
CLOCK = re.compile(r"^(\d\d):(\d\d):(\d\d)\.(\d{3})\s+(.*)$")
EVENT = re.compile(r"^(\d{13})\s+tid=\d+\s+(?:\S+\s+)?(.*)$")
EPOCH = re.compile(r"^(\d{10}\.\d+)\s+(?:\+\s*[\d.]+\s+)?(.*)$")
# Phases shorter than this are bookkeeping between two records, not work.
MINIMUM_PHASE_SECONDS = 0.05


def parse_line(line):
    """Returns (seconds, text) or None. Clock times are seconds since midnight."""
    line = line.rstrip("\n")
    match = CLOCK.match(line)
    if match:
        hours, minutes, seconds, millis, text = match.groups()
        return int(hours) * 3600 + int(minutes) * 60 + int(seconds) + int(millis) / 1000.0, text
    match = EVENT.match(line)
    if match:
        return int(match.group(1)) / 1000.0, match.group(2)
    match = EPOCH.match(line)
    if match:
        text = match.group(2)
        nested = CLOCK.match(text)  # a capture of a desktop log keeps the UI's own stamp
        return float(match.group(1)), nested.group(5) if nested else text
    return None


def read_events(lines):
    events = []
    day = 0.0
    previous = None
    for line in lines:
        parsed = parse_line(line)
        if not parsed:
            continue
        seconds, text = parsed
        if CLOCK.match(line) and previous is not None and seconds + day < previous - 43200:
            day += 86400.0  # a run that crosses midnight
        seconds += day if CLOCK.match(line) else 0.0
        previous = seconds
        events.append((seconds, text.strip()))
    return events


def build_phases(events):
    """One entry per boundary record that appears, in log order."""
    phases = []
    start = None
    used = set()
    for seconds, text in events:
        if start is None:
            start = seconds
        for index, (pattern, name, wait) in enumerate(BOUNDARIES):
            if index in used or not pattern.search(text):
                continue
            # The mask pass prints "started" twice and the stitched preview is
            # ready once per pipeline: only the first of each bounds a phase.
            used.add(index)
            last = phases[-1]["end"] if phases else start
            phases.append({"name": name, "start": last - start, "end": seconds, "seconds": seconds - last, "wait": wait})
            break
    for phase in phases:
        phase["end"] -= start
    return phases


def collect_steps(events):
    start = events[0][0] if events else 0.0
    steps = []
    for seconds, text in events:
        match = TIMING.search(text)
        if not match:
            continue
        scope, step, milliseconds, detail = match.groups()
        duration = float(milliseconds) / 1000.0
        steps.append({"scope": scope, "step": step, "detail": detail or "", "seconds": duration,
                      "start": seconds - start - duration, "end": seconds - start})
    return steps


def summarize_steps(steps):
    totals = OrderedDict()
    for step in steps:
        key = (step["scope"], step["step"])
        entry = totals.setdefault(key, {"count": 0, "seconds": 0.0, "longest": 0.0})
        entry["count"] += 1
        entry["seconds"] += step["seconds"]
        entry["longest"] = max(entry["longest"], step["seconds"])
    return totals


def incomplete(events):
    """True for a log that reports a finished calibration without the records in between."""
    text = "\n".join(line for _, line in events)
    finished = "HSTREAM_CALIBRATION stage=calibration status=complete" in text
    solved = "HSTREAM_CALIBRATION stage=features status=" in text or "HSTREAM_CALIBRATION stage=canvas status=" in text
    return finished and not solved


def render(phases, steps, show_steps, warn=False):
    out = []
    if warn:
        out.append(
            "This log reports a finished calibration but none of its feature or canvas records: it is probably "
            "hstream-cli's diagnostics events.log. Use the desktop run log, the desktop's events.log or a capture "
            "of the CLI's stdout."
        )
    if not phases:
        out.append("No calibration records found.")
    else:
        width = max(len(phase["name"]) for phase in phases)
        out.append(f"{'at':>8}  {'took':>8}  phase")
        machine = 0.0
        waited = 0.0
        for phase in phases:
            if phase["wait"]:
                waited += phase["seconds"]
            else:
                machine += phase["seconds"]
            if phase["seconds"] < MINIMUM_PHASE_SECONDS and not phase["wait"]:
                continue
            mark = "  (operator)" if phase["wait"] else ""
            out.append(f"{phase['start']:8.1f}  {phase['seconds']:8.1f}  {phase['name']:<{width}}{mark}".rstrip())
        out.append(f"machine time {machine:.1f} s, dialogs {waited:.1f} s, total {machine + waited:.1f} s")
    if steps:
        out.append("")
        out.append(f"{'count':>5}  {'total':>8}  {'longest':>8}  step")
        for (scope, step), entry in sorted(summarize_steps(steps).items(), key=lambda item: -item[1]["seconds"]):
            out.append(f"{entry['count']:5d}  {entry['seconds']:8.2f}  {entry['longest']:8.2f}  {scope}/{step}")
        if show_steps:
            out.append("")
            out.append(f"{'at':>8}  {'took':>8}  step")
            for step in sorted(steps, key=lambda item: item["start"]):
                detail = f" {step['detail']}" if step["detail"] else ""
                out.append(f"{step['start']:8.2f}  {step['seconds']:8.2f}  {step['scope']}/{step['step']}{detail}")
    return "\n".join(out)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("log")
    parser.add_argument("--steps", action="store_true", help="list every HSTREAM_TIMING record in time order")
    args = parser.parse_args(argv)
    with open(args.log, errors="replace") as source:
        events = read_events(source)
    print(render(build_phases(events), collect_steps(events), args.steps, incomplete(events)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
