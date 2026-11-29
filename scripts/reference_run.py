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
The command's input is empty.

- Speed is the video time between the first and the last `HSTREAM_PROGRESS`
  record divided by the wall time between them. Model preparation and
  teardown lie outside that interval. Frame rate is speed times --source-fps.
  This is sustained throughput, not the `fps` field the applications log.
- GPU memory is device-wide: the largest reading of the sysfs counter given
  with --vram-file, or of `nvidia-smi --query-gpu=memory.used` for
  --nvidia-gpu, taken as the command starts and once a second while it runs,
  less the reading taken before it started. A reading that fails fails the
  measurement.
- The result is the median of the runs, for frame rate and for memory. Each
  has a noise floor: the range of the runs over their median.

`compare` applies the budget: the head may be slower than the base by no more
than the larger of 2% and the two frame-rate noise floors, and may use more
GPU memory by no more than the larger of 2% and the two memory noise floors.
It exits 1 otherwise.
"""

import argparse
import json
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
TOLERANCE = 0.02


def read_memory(arguments):
    """The device's memory in use, in bytes."""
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

    Readings go to `readings`; a reading that raises is counted in `failures[0]`.
    """
    while True:
        try:
            readings.append(read())
        except (OSError, ValueError, subprocess.SubprocessError):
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
    environment = dict(os.environ)
    for item in arguments.env:
        name, _, value = item.partition("=")
        environment[name] = filled(value)
    before = read_memory(arguments)
    readings, failures, stop = [before], [0], threading.Event()
    sampler = threading.Thread(target=watch, args=(lambda: read_memory(arguments), stop, arguments.sample_seconds, readings, failures), daemon=True)
    log = open(f"{arguments.log_prefix}{number}.log", "w") if arguments.log_prefix else None
    process = subprocess.Popen(
        command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1, env=environment
    )
    sampler.start()

    def lines():
        for line in process.stdout:
            if log:
                log.write(line)
            yield line

    measured = interval(lines())
    status = process.wait()
    stop.set()
    sampler.join()
    if log:
        log.close()
    result = {
        "run": number,
        "exit": status,
        "memory_before_mib": round(before / 1048576),
        "peak_memory_mib": round((max(readings) - before) / 1048576),
        "memory_readings": len(readings) - 1,
        "memory_readings_failed": failures[0],
    }
    if measured:
        wall, video = measured
        result.update(wall_seconds=round(wall, 3), video_seconds=round(video, 3), speed=round(video / wall, 5), fps=round(video / wall * arguments.source_fps, 3))
    return result


def spread(values):
    """The median of `values` and their range over it: the noise floor."""
    median = statistics.median(values)
    return median, round((max(values) - min(values)) / median, 5) if median else 0.0


def summarise(runs):
    """The median frame rate and memory of `runs` with the noise floor of each, or why there is none."""
    if any(run["exit"] != 0 for run in runs):
        return {"error": "a run failed"}
    if any("fps" not in run for run in runs):
        return {"error": "a run printed fewer than two progress records"}
    if any(run.get("memory_readings_failed") for run in runs):
        return {"error": "a GPU memory reading failed"}
    rate, rate_floor = spread([run["fps"] for run in runs])
    memory, memory_floor = spread([run["peak_memory_mib"] for run in runs])
    return {"fps": round(rate, 3), "noise_floor": rate_floor, "peak_memory_mib": round(memory), "memory_noise_floor": memory_floor}


def compare(base, head):
    """Why `head` is outside the budget set by `base`, one line for each reason. Empty when it is within."""
    reasons = []
    for name, results in (("base", base), ("head", head)):
        if "error" in results["result"]:
            reasons.append(f"the {name} has no result: {results['result']['error']}")
    if reasons:
        return reasons
    base, head = base["result"], head["result"]
    allowed = max(TOLERANCE, base["noise_floor"], head["noise_floor"])
    if head["fps"] < base["fps"] * (1 - allowed):
        reasons.append(f"frame rate {head['fps']} is more than {allowed:.2%} below the base's {base['fps']}")
    allowed = max(TOLERANCE, base["memory_noise_floor"], head["memory_noise_floor"])
    if head["peak_memory_mib"] > base["peak_memory_mib"] * (1 + allowed):
        reasons.append(f"peak GPU memory {head['peak_memory_mib']} MiB is more than {allowed:.2%} above the base's {base['peak_memory_mib']} MiB")
    return reasons


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    modes = parser.add_subparsers(dest="mode", required=True)
    measure = modes.add_parser("measure", help="run a command and measure it")
    source = measure.add_mutually_exclusive_group(required=True)
    source.add_argument("--vram-file", help="a sysfs counter of device memory in use, in bytes")
    source.add_argument("--nvidia-gpu", help="the index nvidia-smi knows the GPU by")
    measure.add_argument("--runs", type=int, default=3)
    measure.add_argument("--source-fps", type=float, required=True, help="the recording's frame rate")
    measure.add_argument("--sample-seconds", type=float, default=1.0, help="how often GPU memory is read while the command runs")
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
    if not arguments.command or arguments.runs < 1 or arguments.sample_seconds <= 0:
        parser.error("measure needs a command after --, at least one run and a positive --sample-seconds")
    if any("=" not in item for item in arguments.env):
        parser.error("--env takes NAME=VALUE")
    runs = []
    for number in range(1, arguments.runs + 1):
        runs.append(run_once(arguments, number))
        print(json.dumps(runs[-1]), flush=True)
    results = {"command": arguments.command, "source_fps": arguments.source_fps, "runs": runs, "result": summarise(runs)}
    print(json.dumps(results["result"]))
    if arguments.output:
        with open(arguments.output, "w") as handle:
            json.dump(results, handle, indent=2)
            handle.write("\n")
    return 1 if "error" in results["result"] else 0


if __name__ == "__main__":
    sys.exit(main())
