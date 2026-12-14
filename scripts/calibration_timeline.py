#!/usr/bin/env python3
"""Print where a stitching calibration spent its time, from one run's log.

Usage: scripts/calibration_timeline.py LOG [--steps] [--run N]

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

A log is read as one run. The desktop opens a run with an `archive job log:`
line, the line that opens a cleanup or a `pipeline command` line, and the
clock starts at the first of them: what a session logged before it is the
operator's. A cleanup opens with `stitching calibration invalidation`, or
with `stitching calibration clean command` in the log of an older desktop,
which ran `hstream-cli --clean` for it; both read the same way. Clean and the
Play that follows are one run. The next such line after the run's pipeline
command opens another run: the desktop's `events.log` covers a whole session.
The tool shows the first run, lists where each one opens when there are
several, and reads another with --run N. A log without these lines, such as a
capture of the CLI, is one run from its first line.

The phases come from the records the applications already print. Before the
pipeline command they are the desktop's: Clean Stitching up to its
`stitching calibration clean complete`, then Play. What lies between that line
and the first line of Play is the operator's and is left out of the machine
total, as is the time between a dialog becoming ready and its answer, with
whatever the dialog itself computes. The first line of Play is a line that
opens a run, or one of the two a Play logs before it cleans. A Clean reloads
the controls after its last line, about 0.2 s that this counts as the
operator's. `HSTREAM_TIMING` records (docs/calibration-wall-time.md) are
summed per step and listed with --steps. Under a dialog's row the tool prints
what was timed inside it: the dialog's own steps, which the desktop logs with
scope `dialog`, and calibration applying the answer (`prompt-apply`). The rest
of the row is the operator's.

Offline tooling. Nothing here enters calibration or playback.
"""
import argparse
import re
import sys
from collections import OrderedDict

# The desktop's own lines for a run. They begin the message: other messages
# mention "the pipeline command" further in. A desktop that cleans a stale
# calibration in its own process says `invalidation`; an older one, which ran
# `hstream-cli --clean` for it, logged that helper's command line.
CLEANUP_PATTERN = r"^stitching calibration (?:clean command|invalidation) "
PIPELINE_COMMAND = r"^pipeline command "
RUN_START = re.compile("|".join((r"^archive job log: ", CLEANUP_PATTERN, PIPELINE_COMMAND)))
LAUNCH = re.compile(PIPELINE_COMMAND)
CLEANUP = re.compile(CLEANUP_PATTERN)
CLEAN_COMPLETE = re.compile(r"^stitching calibration clean complete")
# The first line of a Play that follows a Clean: one that opens a run, or one
# of the two a Play logs before it reaches its cleanup.
PLAY_BEGINS = re.compile(
    "|".join((RUN_START.pattern, r"^pipeline start waiting ", r"^stitching calibration required: "))
)
# (pattern, name of the phase that this record ENDS, operator wait)
# A phase runs from the previous boundary that appeared to the record that
# matches, so its name describes what precedes the record whichever earlier
# records the run printed.
BOUNDARIES = [
    (r"HSTREAM_CALIBRATION stage=input status=complete", "start to captured or retained frames", False),
    (r"HSTREAM_CALIBRATION stage=features status=started", "write and tag calibration stills", False),
    (r"HSTREAM_CALIBRATION stage=features status=complete", "load stills and match features", False),
    # A solve from captured frames writes only the stills of the pairs its Hugin
    # attempts are given, and begins them after matching; the optimizer stage
    # reports that first and Hugin's start second. Where Hugin starts on
    # stand-ins, this phase holds those, and the stills' own records fall under
    # the phases after it.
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
SEVERAL_RUNS_NOTE = "This log holds {count} runs and run {shown} is shown. Read another with --run N:"
RUN_LINE = "  run {number}: line {line}, {time}"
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


def read_events(lines, numbers=None):
    """The (seconds, message) of each stamped line. `numbers` receives their 1-based line numbers."""
    events = []
    day = 0.0
    previous = None
    for number, line in enumerate(lines, 1):
        parsed = parse_line(line)
        if not parsed:
            continue
        seconds, text = parsed
        if CLOCK.match(line) and previous is not None and seconds + day < previous - 43200:
            day += 86400.0  # a run that crosses midnight
        seconds += day if CLOCK.match(line) else 0.0
        previous = seconds
        events.append((seconds, text.strip()))
        if numbers is not None:
            numbers.append(number)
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


def read_log(lines, run=1):
    """Returns the events of run `run`, counted from one, and what the reader has to know about the log."""
    lines = list(lines)
    numbers = []
    events = read_events(lines, numbers)
    runs = split_runs(events)
    if not 1 <= run <= len(runs):
        raise ValueError(f"The log holds {len(runs)} run{'' if len(runs) == 1 else 's'}; there is no run {run}.")
    notes = []
    if any(CLI_EVENT.match(line) for line in lines):
        notes.append(CLI_EVENTS_NOTE)
    if len(runs) > 1:
        notes.append(SEVERAL_RUNS_NOTE.format(count=len(runs), shown=run))
        opening = len(events) - sum(len(events_of_run) for events_of_run in runs)
        for number, events_of_run in enumerate(runs, 1):
            # The desktop's own clock where the line has one, as a reader of the log sees it.
            stamp = re.search(r"\d\d:\d\d:\d\d\.\d{3}", lines[numbers[opening] - 1])
            time = stamp.group(0) if stamp else f"{events_of_run[0][0]:.3f}"
            notes.append(RUN_LINE.format(number=number, line=numbers[opening], time=time))
            opening += len(events_of_run)
    return runs[run - 1], notes


def desktop_phases(events):
    """The desktop's phases up to the pipeline command, and how many events they cover.

    Clean Stitching runs to its `clean complete` line. What follows, up to the first line of Play, is the operator's.
    Play runs to its pipeline command, split at the line that opens its cleanup when it logs anything before that.
    """
    phases = []
    start = events[0][0] if events else 0.0
    last = start
    after_clean = False  # a Clean has returned and Play has not begun
    cleanup_open = False  # a cleanup has begun since the last boundary

    def end_phase(name, seconds, wait=False):
        nonlocal last
        phases.append({"name": name, "start": last - start, "end": seconds, "seconds": seconds - last, "wait": wait})
        last = seconds

    for index, (seconds, text) in enumerate(events):
        if LAUNCH.search(text):
            if after_clean:  # a Play that logged nothing before its pipeline command
                end_phase("between Clean and Play", seconds, wait=True)
            else:
                end_phase("Play's cleanup and launch" if cleanup_open else "Play up to the pipeline launch", seconds)
            return phases, index + 1
        if CLEAN_COMPLETE.search(text):
            end_phase("Clean Stitching", seconds)
            after_clean, cleanup_open = True, False
        elif after_clean and PLAY_BEGINS.search(text):
            end_phase("between Clean and Play", seconds, wait=True)
            after_clean, cleanup_open = False, bool(CLEANUP.search(text))
        elif CLEANUP.search(text):
            if index:
                end_phase("Play before its cleanup", seconds)
            cleanup_open = True
    return phases, len(events) if phases else 0


def build_phases(events):
    """One entry per boundary record that appears, in log order."""
    phases, covered = desktop_phases(events)
    start = events[0][0] if events else None
    used = set()
    for seconds, text in events[covered:]:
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
    """Each timed step with where it began and ended, in seconds after the run's first line.

    A record's line is the end of its step, with one exception. hstream-cli keeps `startup/process` until its
    options have parsed and prints it just ahead of `startup/runtime-init`, the stage that began where the
    process record's time ends. So that record ends where the `runtime-init` after it begins. One with no
    `runtime-init` after it is placed by its own line.
    """
    start = events[0][0] if events else 0.0
    steps = []
    process = None  # a startup/process record that the next runtime-init places
    for seconds, text in events:
        match = TIMING.search(text)
        if not match:
            continue
        scope, step, milliseconds, detail = match.groups()
        duration = float(milliseconds) / 1000.0
        steps.append({"scope": scope, "step": step, "detail": detail or "", "seconds": duration,
                      "start": seconds - start - duration, "end": seconds - start})
        if (scope, step) == ("startup", "process"):
            process = steps[-1]
        elif (scope, step) == ("startup", "runtime-init") and process is not None:
            process["end"] = steps[-1]["start"]
            process["start"] = process["end"] - process["seconds"]
            process = None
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
        out.append(f"machine time {machine:.1f} s, operator {waited:.1f} s, total {machine + waited:.1f} s")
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
                # A step that opens the run starts at zero, give or take a rounding error: no "-0.00".
                at = round(step["start"], 2) + 0.0
                out.append(f"{at:8.2f}  {step['seconds']:8.2f}  {step['scope']}/{step['step']}{detail}")
    return "\n".join(out)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("log")
    parser.add_argument("--steps", action="store_true", help="list every HSTREAM_TIMING record in time order")
    parser.add_argument("--run", type=int, default=1, metavar="N", help="read the Nth run of a log that holds several")
    args = parser.parse_args(argv)
    with open(args.log, errors="replace") as source:
        try:
            events, notes = read_log(source, args.run)
        except ValueError as error:
            parser.error(str(error))
    print(render(build_phases(events), collect_steps(events), args.steps, notes))
    return 0


if __name__ == "__main__":
    sys.exit(main())
