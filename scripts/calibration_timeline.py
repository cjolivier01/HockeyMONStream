#!/usr/bin/env python3
"""Print where a stitching calibration spent its time, from one run's log.

Usage: scripts/calibration_timeline.py LOG [--steps]

LOG is one of:
- a desktop run log (`HH:MM:SS.mmm text`), as written under
  `<output-root>/<game>/runs/<run>/telemetry.hstream-run-ui-*.log` and printed
  by the UI E2E test;
- the desktop's diagnostics `events.log` (`<epoch-ms> tid=N <category> text`,
  whose `ui-log` and `runner-output` lines carry the same text);
- a capture of the CLI's stdout whose lines begin with epoch seconds and a
  fraction.
hstream-cli's own diagnostics `events.log` is not enough: it holds only what
passes GLib's print handler, which leaves out most stage records, the dialog
records and every HSTREAM_TIMING record. Its lines are filed under `stdout`
and `stderr`; the tool knows it by that and says so.

A log is read as one run. The desktop opens a run with an `archive job log:`,
`stitching calibration clean command` or `pipeline command` line, and the
clock starts at the first of them: what a session logged before it is the
operator's. Clean and the Play that follows are one run. The next such line
after the run's pipeline command opens another run, which is not read: the
desktop's `events.log` covers a whole session, and the tool says how many runs
a log holds when it shows only the first. A log without these lines, such as a
capture of the CLI, is one run from its first line.

The phases come from the records the applications already print. Time between
a dialog becoming ready and its answer is shown but left out of the machine
total: it is the operator's, plus whatever the dialog itself computes.
`HSTREAM_TIMING` records (docs/calibration-wall-time.md) are summed per step
and listed with --steps. Under a dialog's row the tool prints what was timed
inside it: the dialog's own steps, which the desktop logs with scope `dialog`,
and calibration applying the answer (`prompt-apply`). The rest of the row is
the operator's.

Offline tooling. Nothing here enters calibration or playback.
"""
import argparse
import re
import sys
from collections import OrderedDict

# The desktop's own lines for a run. They begin the message: other messages
# mention "the pipeline command" further in.
CLEAN_COMMAND = r"^stitching calibration clean command "
PIPELINE_COMMAND = r"^pipeline command "
RUN_START = re.compile("|".join((r"^archive job log: ", CLEAN_COMMAND, PIPELINE_COMMAND)))
LAUNCH = re.compile(PIPELINE_COMMAND)
# (pattern, name of the phase that this record ENDS, operator wait)
# A phase runs from the previous boundary that appeared to the record that
# matches, so its name describes what precedes the record whichever earlier
# records the run printed.
BOUNDARIES = [
    (CLEAN_COMMAND, "UI before the clean helper", False),
    (PIPELINE_COMMAND, "clean helper process", False),
    (r"HSTREAM_CALIBRATION stage=input status=complete", "start to captured or retained frames", False),
    (r"HSTREAM_CALIBRATION stage=features status=started", "write and tag calibration stills", False),
    (r"HSTREAM_CALIBRATION stage=features status=complete", "load stills and match features", False),
    # A solve from captured frames writes only the stills Hugin reads, after
    # matching; the optimizer stage reports that first and Hugin's start second.
    (r"HSTREAM_CALIBRATION stage=optimizer status=started message=Preparing", "write and tag the solve's stills", False),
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
# hstream-cli files its own events.log under these two categories; the desktop
# files its under ui-log, runner-output and runner-stderr.
CLI_EVENT = re.compile(r"^\d{13}\s+tid=\d+\s+(?:stdout|stderr)\s")
CLI_EVENTS_NOTE = (
    "This is hstream-cli's own diagnostics events.log: it lacks most stage records, the dialog records and every "
    "HSTREAM_TIMING record. Use the desktop run log, the desktop's events.log or a capture of the CLI's stdout."
)
SEVERAL_RUNS_NOTE = (
    "This log holds {count} runs and only the first is shown. To read another, cut the log at the line that opens "
    "it: the first archive job log, clean command or pipeline command line after the previous run's pipeline command."
)
# Phases shorter than this are bookkeeping between two records, not work.
MINIMUM_PHASE_SECONDS = 0.05


def message(text):
    """A desktop line inside another format keeps the UI's own stamp in front of its message."""
    nested = CLOCK.match(text)
    return nested.group(5) if nested else text


def parse_line(line):
    """Returns (seconds, message) or None. Clock times are seconds since midnight."""
    line = line.rstrip("\n")
    match = CLOCK.match(line)
    if match:
        hours, minutes, seconds, millis, text = match.groups()
        return int(hours) * 3600 + int(minutes) * 60 + int(seconds) + int(millis) / 1000.0, text
    match = EVENT.match(line)
    if match:
        return int(match.group(1)) / 1000.0, message(match.group(2))
    match = EPOCH.match(line)
    if match:
        return float(match.group(1)), message(match.group(2))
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


def split_runs(events):
    """The events of each run the log holds, in order. There is always one list, which may be empty."""
    runs = []
    launched = False
    for event in events:
        if RUN_START.search(event[1]) and (not runs or launched):
            runs.append([])
            launched = False
        if runs:  # what precedes the first run is not part of any
            runs[-1].append(event)
            launched = launched or bool(LAUNCH.search(event[1]))
    return runs or [list(events)]


def read_log(lines):
    """Returns the events of the run that is shown and what the reader has to know about the log."""
    lines = list(lines)
    runs = split_runs(read_events(lines))
    notes = []
    if any(CLI_EVENT.match(line) for line in lines):
        notes.append(CLI_EVENTS_NOTE)
    if len(runs) > 1:
        notes.append(SEVERAL_RUNS_NOTE.format(count=len(runs)))
    return runs[0], notes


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


def timed_in_dialog(phase, steps):
    """The records of a dialog's own work and of its answer being applied that end inside its row."""
    return [step for step in steps
            if (step["scope"] == "dialog" or step["step"] == "prompt-apply")
            and phase["start"] < step["end"] <= phase["end"] + 1e-6]


def render(phases, steps, show_steps, notes=()):
    out = list(notes)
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
            timed = timed_in_dialog(phase, steps) if phase["wait"] else []
            if timed:
                listed = ", ".join(f"{step['step']} {step['seconds']:.2f}" for step in timed)
                out.append(f"{'':8}  {sum(step['seconds'] for step in timed):8.1f}    timed: {listed}")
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
        events, notes = read_log(source)
    print(render(build_phases(events), collect_steps(events), args.steps, notes))
    return 0


if __name__ == "__main__":
    sys.exit(main())
