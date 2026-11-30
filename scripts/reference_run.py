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
The command's input is empty. Its environment is built from nothing: `HOME`,
`PATH`, `USER`, `LOGNAME`, `LANG`, `LC_ALL`, `TMPDIR` and `XDG_RUNTIME_DIR` of
the caller's, and what --env sets. Nothing else the caller had set reaches the
command, so the run does not depend on it.

The command runs in a process group of its own. When it ends, whatever it
started and left in that group is killed, and its output is read to the end of
what had been written by then. A measurement that is cut short, by an
interruption or by SIGTERM or SIGHUP, asks the group to end, gives it 20
seconds or --grace-seconds, and kills what is left. After the first such
signal a second changes nothing, and one the caller ignores stays ignored. A process that leaves the group is not followed. This is for
Linux: it waits on the command without collecting it, and looks for the
group's processes in /proc.

- Speed is the video time between the first and the last `HSTREAM_PROGRESS`
  record divided by the wall time between them. Model preparation and
  teardown lie outside that interval. Frame rate is speed times --source-fps.
  This is sustained throughput, not the `fps` field the applications log.
- GPU memory is device-wide: the largest reading of the sysfs counter given
  with --vram-file, or of `nvidia-smi --query-gpu=memory.used` for
  --nvidia-gpu, taken as the command starts and once a second until it has
  ended, less the reading taken before it started. A reading counts when it
  was finished while the command ran. A reading that fails fails the
  measurement. So does memory that never reaches the reading before, since
  something else gave memory back, and so does a command that ended before
  its memory was read once. With --log-prefix the readings that count are
  written as they are taken.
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
import codecs
import contextlib
import fcntl
import fractions
import io
import json
import math
import os
import re
import selectors
import signal
import statistics
import subprocess
import sys
import termios
import threading
import time

# Matched from the start of a line.
PROGRESS = re.compile(r"HSTREAM_PROGRESS .*?processed_ns=(\d+)")
# The budget's fixed part: what a head may lose to its base.
TOLERANCE = fractions.Fraction(2, 100)
# All of the caller's environment that the command gets. The applications, GStreamer and the GPU
# runtimes read many variables, and any of them would make a run depend on who starts it.
KEPT = ("HOME", "PATH", "USER", "LOGNAME", "LANG", "LC_ALL", "TMPDIR", "XDG_RUNTIME_DIR")
# How long a command that is asked to end has before it is killed, unless --grace-seconds says.
GRACE_SECONDS = 20.0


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


def watch(read, stop, period, readings, failures, note=None):
    """Read memory now and then every `period` seconds until `stop` is set.

    A reading counts when it was finished before `stop` was set: one still
    being taken then may be of what came after. Those that count go to
    `readings`, and to `note` when there is one. One that raises, whatever it
    raises, is counted in `failures[0]`.
    """
    while not stop.is_set():
        try:
            value, failed = read(), False
        except Exception:  # pylint: disable=broad-except
            value, failed = None, True
        if stop.is_set():
            return
        if failed:
            failures[0] += 1
        else:
            readings.append(value)
            if note:
                note(value)
        if stop.wait(period):
            return


def output_lines(descriptor, ended):
    """What is written to `descriptor`, line by line, until it closes or `ended` is set.

    Once `ended` is set, what is in the pipe at that moment is still read and
    nothing after it, so that something which goes on writing cannot keep
    this going. Bytes that are not text become replacement characters, and
    \r and \r\n end a line as \n does.
    """
    decoder = io.IncrementalNewlineDecoder(codecs.getincrementaldecoder("utf-8")(errors="replace"), translate=True)
    pending, remaining = "", None
    with selectors.DefaultSelector() as waiting:
        waiting.register(descriptor, selectors.EVENT_READ)
        while remaining is None or remaining > 0:
            if remaining is None and ended.is_set():
                # How much there is to read, as four bytes of an int.
                remaining = int.from_bytes(fcntl.ioctl(descriptor, termios.FIONREAD, bytes(4)), sys.byteorder)
                continue
            if remaining is None and not waiting.select(timeout=0.1):
                continue
            data = os.read(descriptor, 65536 if remaining is None else min(65536, remaining))
            if not data:
                break
            if remaining is not None:
                remaining -= len(data)
            *complete, pending = (pending + decoder.decode(data)).split("\n")
            for line in complete:
                yield line + "\n"
    pending += decoder.decode(b"", final=True)
    if pending:
        yield pending


class Command:
    """A command in a process group of its own, which is ended with it."""

    def __init__(self, arguments, environment, grace):
        """Start it. The caller holds the stopping signals back until it has arranged for `end` to be called."""
        self.grace = grace
        self.process = subprocess.Popen(
            arguments,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            env=environment,
            start_new_session=True,
            # The command starts with no signal held back, whatever its starter holds back at the time.
            preexec_fn=lambda: signal.pthread_sigmask(signal.SIG_SETMASK, ()),
        )
        # Set once the command has ended and what it left has been dealt with.
        self.ended = threading.Event()
        # Set when the measurement is cut short: the group is then asked to end and given time.
        self.cut_short = threading.Event()
        self.lost = False
        self.watcher = threading.Thread(target=self._watch, daemon=True)
        try:
            self.watcher.start()
        except BaseException:
            # Nothing will watch the command, and nobody holds it yet to end it: it does not outlive this.
            self._signal(signal.SIGKILL)
            self.process.wait()
            raise

    def _signal(self, which):
        # The group's number is the command's, and stays its own for as long as the command is not collected.
        with contextlib.suppress(ProcessLookupError):
            os.killpg(self.process.pid, which)

    def _watch(self):
        try:
            # Waits for the command to end and leaves it to be collected later.
            os.waitid(os.P_PID, self.process.pid, os.WEXITED | os.WNOWAIT)
        except ChildProcessError:
            self.lost = True
        try:
            # What the command started and left would hold its output open, and is killed.
            if not self.cut_short.is_set():
                self._signal(signal.SIGKILL)
        finally:
            self.ended.set()

    def running(self):
        """How many processes of the group are still running. One that has ended and waits to be collected is not."""
        count = 0
        for entry in os.scandir("/proc"):
            if entry.name.isdigit():
                try:
                    with open(os.path.join(entry.path, "stat")) as handle:
                        state, _, group = handle.read().rsplit(")", 1)[1].split()[:3]
                except (OSError, ValueError):
                    continue
                count += state != "Z" and int(group) == self.process.pid
        return count

    def status(self):
        """The command's exit status, once it has ended and its group has been dealt with."""
        self.watcher.join()
        status = self.process.wait()
        if self.lost:
            raise RuntimeError("the command's exit status was collected by something else; is SIGCHLD ignored?")
        return status

    def end(self):
        """End whatever is left: ask the group to end, kill what is still there when its time is up, collect the command."""
        if self.process.returncode is None:
            self.cut_short.set()
            self._signal(signal.SIGTERM)
            deadline = time.monotonic() + self.grace
            while self.running() and time.monotonic() < deadline:
                time.sleep(0.02)
            self._signal(signal.SIGKILL)
            self.watcher.join()
            self.process.wait()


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


STOPPING = (signal.SIGTERM, signal.SIGHUP, signal.SIGINT)


@contextlib.contextmanager
def deferred_signals():
    """Hold back the signals that stop the script until what is inside has run.

    This is the main thread's doing, and it is enough because the script's
    other threads are started inside it and so hold those signals back for
    good: a signal to the process can only arrive here.
    """
    held = signal.pthread_sigmask(signal.SIG_BLOCK, STOPPING)
    try:
        yield
    finally:
        signal.pthread_sigmask(signal.SIG_SETMASK, held)


def stop_on_signals():
    """Make SIGTERM, SIGHUP and an interruption end the script through what cleans up, once, and collect children as usual.

    The first of the three to arrive ends the script. A later one changes
    nothing, so that it cannot interrupt the cleaning up the first set off:
    not between two steps of it, and not before its first.

    One the caller had ignored stays ignored, as Python leaves SIGINT: under nohup a hangup does not end the measurement.
    """
    first = []

    def stopped(number, _frame):
        if not first:
            first.append(number)
            sys.exit(128 + number)

    for number in STOPPING:
        if signal.getsignal(number) is not signal.SIG_IGN:
            signal.signal(number, stopped)
    # Inherited as ignored, SIGCHLD would have the kernel collect the command and lose its status.
    signal.signal(signal.SIGCHLD, signal.SIG_DFL)


def run_once(arguments, number):
    """One run of the command: its exit status, speed, frame rate and peak memory."""

    def filled(text):
        return text.replace("{run}", str(number)).replace("{pid}", str(os.getpid()))

    command = [filled(item) for item in arguments.command]
    environment = {name: os.environ[name] for name in KEPT if name in os.environ}
    for item in arguments.env:
        name, _, value = item.partition("=")
        environment[name] = filled(value)
    before = read_memory(arguments)
    readings, failures, watched = [], [0], []
    with contextlib.ExitStack() as cleanup:
        # Written line by line, so that the log can be followed while the command runs.
        log = cleanup.enter_context(open(f"{arguments.log_prefix}{number}.log", "w", encoding="utf-8", buffering=1)) if arguments.log_prefix else None
        # Each reading that counts, as it is taken: seconds since the command started, and bytes.
        trace = cleanup.enter_context(open(f"{arguments.log_prefix}{number}.memory", "w", encoding="utf-8", buffering=1)) if arguments.log_prefix else None
        # A request to stop the script waits from before the command exists until its end is arranged for.
        with deferred_signals():
            command = Command(command, environment, arguments.grace_seconds)

            started = time.monotonic()

            def sample():
                # Memory is read until the command has ended, not for as long as its output takes to read.
                note = (lambda value: trace.write(f"{time.monotonic() - started:.3f} {value}\n")) if trace else None
                watch(lambda: read_memory(arguments), command.ended, arguments.sample_seconds, readings, failures, note)
                watched.append(True)

            sampler = threading.Thread(target=sample, daemon=True)

            def end():
                # Whatever ended the measurement, nothing of it is left running.
                with deferred_signals():
                    command.end()
                    if sampler.is_alive():
                        sampler.join()

            cleanup.callback(end)
            sampler.start()

        def lines():
            for line in output_lines(command.process.stdout.fileno(), command.ended):
                if log:
                    log.write(line)
                yield line

        measured = interval(lines())
        status = command.status()
    # A peak that did not reach the reading before is below nothing, however little it missed by.
    above = max(readings) - before if readings else 0
    result = {
        "run": number,
        "exit": status,
        "memory_before_mib": round(before / 1048576),
        "peak_memory_mib": round(above / 1048576) if above >= 0 else math.floor(above / 1048576),
        "memory_readings": len(readings),
        # A watcher that did not come to its end did not read to the end either.
        "memory_readings_failed": failures[0] + (0 if watched else 1),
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
    if not all(run.get("memory_readings") for run in runs):
        return {"error": "a run ended before its GPU memory was read"}
    if not all(math.isfinite(run["fps"]) and run["fps"] > 0 for run in runs):
        return {"error": "a run's frame rate is not a positive number"}
    if not all(math.isfinite(run["peak_memory_mib"]) for run in runs):
        return {"error": "a run's GPU memory is not a number"}
    if any(run["peak_memory_mib"] < 0 for run in runs):
        return {"error": "a run's GPU memory stayed below the reading before it"}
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
    measure.add_argument("--grace-seconds", type=positive, default=GRACE_SECONDS, help="how long a command that is asked to end has before it is killed")
    measure.add_argument("--env", action="append", default=[], metavar="NAME=VALUE", help="set in the command's environment; {run} and {pid} as in the command")
    measure.add_argument("--log-prefix", help="write each run's output to PREFIX<run>.log and its memory readings to PREFIX<run>.memory")
    measure.add_argument("--output", help="write the results here as JSON")
    measure.add_argument("command", nargs=argparse.REMAINDER, help="after --: the command; {run} is the run's number, {pid} this process's")
    against = modes.add_parser("compare", help="hold a head's results to a base's")
    against.add_argument("base")
    against.add_argument("head")
    arguments = parser.parse_args()
    stop_on_signals()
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
