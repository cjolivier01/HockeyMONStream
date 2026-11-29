#!/usr/bin/env python3
"""Measure the reference run: frame rate and peak GPU memory of a pipeline command, over several runs.

docs/reference-run.md says what the reference run is and records its results.
This script is how it is timed, so that two people measure the same thing.

    scripts/reference_run.py measure --runs 3 --source-fps 59.94 \\
        --vram-file /sys/class/drm/card1/device/mem_info_vram_used \\
        --output results.json -- COMMAND...
    scripts/reference_run.py measure --nvidia-gpu 0 ... -- COMMAND...
    scripts/reference_run.py compare BASE.json HEAD.json

`measure` runs COMMAND once for each run and reads its output. In COMMAND, and
in a value given with --env, `{run}` becomes the run's number, so that each
run can write to a directory of its own, and `{pid}` the number of the process
that starts the command, which is what `HSTREAM_UI_PARENT_PID` has to name.
The command's input is empty. Its environment is the caller's without
`LD_LIBRARY_PATH` and without any variable whose name begins with `HSTREAM_`,
`HM_` or `GST_`, so that the run does not depend on what the caller had set;
--env then sets what the run needs.

- Speed is the video time between the first and the last `HSTREAM_PROGRESS`
  record divided by the wall time between them. Model preparation and
  teardown lie outside that interval. Frame rate is speed times --source-fps.
  This is sustained throughput, not the `fps` field the applications log.
- GPU memory is device-wide: the largest reading of the sysfs counter given
  with --vram-file, or of `nvidia-smi --query-gpu=memory.used` for
  --nvidia-gpu, taken as the command starts and once a second while it runs,
  less the reading taken before it started. A reading that fails fails the
  measurement.
- A run's frame rate is recorded to a thousandth and its memory to a MiB.
  The result is the median of the runs' recorded values, for frame rate and
  for memory. Each has a noise floor: the range of the runs over their median.

`compare` applies the budget to the runs two results files record: the head
may be slower than the base by no more than the larger of 2% and the two
frame-rate noise floors, and may use more GPU memory by no more than the
larger of 2% and the two memory noise floors. A head exactly at a limit is
within it; the arithmetic is exact. It exits 1 otherwise.
"""

import argparse
import contextlib
import fractions
import json
import math
import os
import re
import statistics
import subprocess
import sys
import threading
import time

# Matched from the start of a line.
PROGRESS = re.compile(r"HSTREAM_PROGRESS .*?processed_ns=(\d+)")
# The budget's fixed part: what a head may lose to its base.
TOLERANCE = fractions.Fraction(2, 100)
# What the applications and GStreamer read from the environment by these names would make a run
# depend on who starts it. The command gets none of it but what --env sets.
CLEARED_PREFIXES = ("HSTREAM_", "HM_", "GST_")
CLEARED = ("LD_LIBRARY_PATH",)


def read_memory(arguments):
    """The device's memory in use, in bytes. Raises when there is no reading."""
    if arguments.vram_file:
        with open(arguments.vram_file) as handle:
            return int(handle.read().strip())
    out = subprocess.run(
        ["nvidia-smi", f"--id={arguments.nvidia_gpu}", "--query-gpu=memory.used", "--format=csv,noheader,nounits"],
        capture_output=True,
        text=True,
        timeout=10,
        check=True,
    ).stdout
    return int(out.strip().splitlines()[0]) * 1024 * 1024


def watch(read, stop, period, readings, failures):
    """Read memory now and then every `period` seconds until `stop` is set.

    Readings go to `readings`. A reading that raises, whatever it raises, is
    counted in `failures[0]`.
    """
    while True:
        try:
            readings.append(read())
        except Exception:  # pylint: disable=broad-except
            failures[0] += 1
        if stop.wait(period):
            return


def interval(lines, clock=time.monotonic):
    """The first and last progress record of `lines`: (wall seconds between them, video seconds between them).

    None when there are not two records at different times.
    """
    first = last = None
    for line in lines:
        match = PROGRESS.match(line)
        if match:
            now, processed = clock(), int(match.group(1))
            if first is None:
                first = (now, processed)
            last = (now, processed)
    if first is None or last[0] <= first[0]:
        return None
    return last[0] - first[0], (last[1] - first[1]) / 1e9


def run_once(arguments, number):
    """One run of the command: its exit status, speed, frame rate and peak memory."""

    def filled(text):
        return text.replace("{run}", str(number)).replace("{pid}", str(os.getpid()))

    command = [filled(item) for item in arguments.command]
    environment = {name: value for name, value in os.environ.items() if not name.startswith(CLEARED_PREFIXES) and name not in CLEARED}
    for item in arguments.env:
        name, _, value = item.partition("=")
        environment[name] = filled(value)
    before = read_memory(arguments)
    readings, failures, ended, stop = [before], [0], [], threading.Event()

    def sample():
        watch(lambda: read_memory(arguments), stop, arguments.sample_seconds, readings, failures)
        ended.append(True)

    sampler = threading.Thread(target=sample, daemon=True)
    with contextlib.ExitStack() as cleanup:
        log = cleanup.enter_context(open(f"{arguments.log_prefix}{number}.log", "w")) if arguments.log_prefix else None
        # Output that is not text is kept as replacement characters: it is not a reason to stop measuring.
        process = subprocess.Popen(
            command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", bufsize=1, env=environment
        )

        def end():
            # Whatever ended the measurement, nothing of it is left running.
            if process.poll() is None:
                process.kill()
            process.wait()
            stop.set()
            if sampler.is_alive():
                sampler.join()

        cleanup.callback(end)
        sampler.start()

        def lines():
            for line in process.stdout:
                if log:
                    log.write(line)
                yield line

        measured = interval(lines())
        status = process.wait()
    result = {
        "run": number,
        "exit": status,
        "memory_before_mib": round(before / 1048576),
        "peak_memory_mib": round((max(readings) - before) / 1048576),
        "memory_readings": len(readings) - 1,
        # A watcher that did not come to its end did not read to the end either.
        "memory_readings_failed": failures[0] + (0 if ended else 1),
    }
    if measured:
        wall, video = measured
        result.update(wall_seconds=round(wall, 3), video_seconds=round(video, 3), speed=round(video / wall, 5), fps=round(video / wall * arguments.source_fps, 3))
    return result


def exact(value):
    """A recorded number as the fraction its decimal form names."""
    return fractions.Fraction(str(value))


def spread(values):
    """The median of `values` and their range over it, the noise floor, both exact.

    The floor is None when the median is zero and the values differ: there is
    no saying how large the difference is beside nothing.
    """
    values = sorted(exact(value) for value in values)
    median, width = statistics.median(values), values[-1] - values[0]
    if median == 0:
        return median, None if width else fractions.Fraction(0)
    return median, width / median


def summarise(runs):
    """The median frame rate and memory of `runs` with the noise floor of each, as exact fractions, or why there is none."""
    if not runs:
        return {"error": "there are no runs"}
    if any(run["exit"] != 0 for run in runs):
        return {"error": "a run failed"}
    if any("fps" not in run for run in runs):
        return {"error": "a run printed fewer than two progress records"}
    if any(run.get("memory_readings_failed") for run in runs):
        return {"error": "a GPU memory reading failed"}
    if not all(math.isfinite(run["fps"]) and run["fps"] > 0 for run in runs):
        return {"error": "a run's frame rate is not a positive number"}
    if not all(math.isfinite(run["peak_memory_mib"]) and run["peak_memory_mib"] >= 0 for run in runs):
        return {"error": "a run's GPU memory is not a number"}
    rate, rate_floor = spread([run["fps"] for run in runs])
    memory, memory_floor = spread([run["peak_memory_mib"] for run in runs])
    if memory_floor is None:
        return {"error": "the runs' GPU memory has a median of zero and is not the same in each"}
    return {"fps": rate, "noise_floor": rate_floor, "peak_memory_mib": memory, "memory_noise_floor": memory_floor}


def shown(result):
    """A summary as it is printed and written: numbers, not fractions."""
    return {name: value if name == "error" else float(value) for name, value in result.items()}


def compare(base, head):
    """Why `head` is outside the budget set by `base`, one line for each reason. Empty when it is within.

    Both are results as `measure` writes them. Only their runs are read.
    """
    reasons, summaries = [], {}
    for name, results in (("base", base), ("head", head)):
        summaries[name] = summarise(results["runs"])
        if "error" in summaries[name]:
            reasons.append(f"the {name} has no result: {summaries[name]['error']}")
    if reasons:
        return reasons
    base, head = summaries["base"], summaries["head"]
    allowed = max(TOLERANCE, base["noise_floor"], head["noise_floor"])
    if head["fps"] < base["fps"] * (1 - allowed):
        reasons.append(f"frame rate {float(head['fps']):g} is more than {float(allowed):.2%} below the base's {float(base['fps']):g}")
    allowed = max(TOLERANCE, base["memory_noise_floor"], head["memory_noise_floor"])
    if head["peak_memory_mib"] > base["peak_memory_mib"] * (1 + allowed):
        reasons.append(
            f"peak GPU memory {float(head['peak_memory_mib']):g} MiB is more than {float(allowed):.2%} above the base's {float(base['peak_memory_mib']):g} MiB"
        )
    return reasons


def positive(text):
    """A command-line number that is finite and above zero."""
    value = float(text)
    if not math.isfinite(value) or value <= 0:
        raise argparse.ArgumentTypeError(f"{text} is not a positive number")
    return value


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    modes = parser.add_subparsers(dest="mode", required=True)
    measure = modes.add_parser("measure", help="run a command and measure it")
    source = measure.add_mutually_exclusive_group(required=True)
    source.add_argument("--vram-file", help="a sysfs counter of device memory in use, in bytes")
    source.add_argument("--nvidia-gpu", help="the index nvidia-smi knows the GPU by")
    measure.add_argument("--runs", type=int, default=3)
    measure.add_argument("--source-fps", type=positive, required=True, help="the recording's frame rate")
    measure.add_argument("--sample-seconds", type=positive, default=1.0, help="how often GPU memory is read while the command runs")
    measure.add_argument("--env", action="append", default=[], metavar="NAME=VALUE", help="set in the command's environment; {run} and {pid} as in the command")
    measure.add_argument("--log-prefix", help="write each run's output to PREFIX<run>.log")
    measure.add_argument("--output", help="write the results here as JSON")
    measure.add_argument("command", nargs=argparse.REMAINDER, help="after --: the command; {run} is the run's number, {pid} this process's")
    against = modes.add_parser("compare", help="hold a head's results to a base's")
    against.add_argument("base")
    against.add_argument("head")
    arguments = parser.parse_args()
    if arguments.mode == "compare":
        with open(arguments.base) as base, open(arguments.head) as head:
            reasons = compare(json.load(base), json.load(head))
        for reason in reasons:
            print(reason)
        if not reasons:
            print("within the budget")
        return 1 if reasons else 0
    arguments.command = arguments.command[1:] if arguments.command[:1] == ["--"] else arguments.command
    # A wait takes no more seconds than this, and that is years.
    if not arguments.command or arguments.runs < 1 or arguments.sample_seconds > threading.TIMEOUT_MAX:
        parser.error("measure needs a command after --, at least one run and a --sample-seconds a wait can take")
    if any("=" not in item for item in arguments.env):
        parser.error("--env takes NAME=VALUE")
    runs = []
    for number in range(1, arguments.runs + 1):
        runs.append(run_once(arguments, number))
        print(json.dumps(runs[-1]), flush=True)
    results = {"command": arguments.command, "source_fps": arguments.source_fps, "runs": runs, "result": shown(summarise(runs))}
    print(json.dumps(results["result"]))
    if arguments.output:
        with open(arguments.output, "w") as handle:
            json.dump(results, handle, indent=2)
            handle.write("\n")
    return 1 if "error" in results["result"] else 0


if __name__ == "__main__":
    sys.exit(main())
