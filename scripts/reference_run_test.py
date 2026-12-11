#!/usr/bin/env python3
"""The reference run's arithmetic and its budget, on made-up runs: no GPU and no pipeline.

Also what the two files beside the script must stay: a list of inputs that
`sha256sum -c` can read from the game's directory, and a user configuration
with no values in it.

Where the script's own timing would decide a result, the test puts fixed times
or a clock of its own in its place. Most cases that start a real command go on
when the command says or writes something, and not after a time. That does not
make the test free of time: a host that stalls for long enough can fail a case
with nothing wrong, and some of its waits have no limit of their own.
"""

import argparse
import itertools
import json
import os
import pathlib
import re
import signal
import subprocess
import sys
import tempfile
import threading
import time
import types
from fractions import Fraction

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import reference_run  # noqa: E402

SCRIPT = pathlib.Path(__file__).with_name("reference_run.py")
INPUTS = pathlib.Path(__file__).with_name("reference_run_inputs.sha256")
USER_CONFIGURATION = pathlib.Path(__file__).with_name("reference_run_user_config.yaml")

# In place of nvidia-smi: 100 MiB the first time it is asked, what SECOND holds the next time, LATER after that.
NVIDIA_SMI = """#!/bin/sh
count=$(cat "$COUNTER" 2>/dev/null || echo 0)
echo $((count + 1)) > "$COUNTER"
echo "$*" > "$ASKED"
case $count in 0) echo 100 ;; 1) printf '%s' "$SECOND" ;; *) printf '%s' "$LATER" ;; esac
"""
# A command that prints two progress records, a second of video apart.
TWO_RECORDS = "import os, sys, time;print('HSTREAM_PROGRESS processed_ns=0', flush=True);print('HSTREAM_PROGRESS processed_ns=1000000000', flush=True);"
# Added to a command so that it stays until its memory has been read once: the script writes each reading
# that counts to a file beside the run's log, and READINGS names that file.
WAITS = "\nimport os, time\nos.environ.get('READINGS') and any(os.path.getsize(os.environ['READINGS']) or time.sleep(0.005) for _ in iter(int, 1))"
# One that starts another process, which sleeps with the command's output open, and says which.
STARTS_ANOTHER = "import subprocess; other = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(600)']{how}); print(os.getpid(), other.pid, flush=True);"


def ticks(times):
    """A clock that reads the next of `times` each time it is asked."""
    remaining = iter(times)
    return lambda: next(remaining)


class Stops:
    """In place of the event that ends memory readings: set on the wait after `waits` of them, or by a test."""

    def __init__(self, waits):
        self.waits = waits
        self.over = False

    def is_set(self):
        return self.over

    def wait(self, _period):
        self.waits -= 1
        self.over = self.over or self.waits < 0
        return self.over


def reader(values):
    """Reads the next of `values`, raising it if it is an exception."""
    remaining = iter(values)

    def read():
        value = next(remaining)
        if isinstance(value, Exception):
            raise value
        return value

    return read


def results(rates, memory=5000):
    """Results as `measure` writes them, for runs at `rates`, each using `memory` or the amounts listed in it."""
    amounts = memory if isinstance(memory, list) else [memory] * len(rates)
    return {"runs": [{"run": index + 1, "exit": 0, "fps": rate, "peak_memory_mib": amount, "memory_readings": 60} for index, (rate, amount) in enumerate(zip(rates, amounts))]}


def kill_if_there(pid):
    """SIGKILL the writer this test leaves behind, tolerating one already gone.

    It inherits the measured command's stdout and writes to it in a loop, so
    it ends on an unhandled BrokenPipeError the moment the measurement closes
    the read end; CPython ignores SIGPIPE, so the write raises rather than the
    signal killing it. Whether it is still there when the test tidies up is
    then decided by who reaps the orphan rather than by anything the test
    asserts: reparented to init it is gone, under a subreaper that does not
    reap it is a zombie and can still be signalled.
    """
    try:
        os.kill(pid, signal.SIGKILL)
    except ProcessLookupError:
        pass


def gone(pid, wait=True):
    """Whether process `pid` has ended, waiting a while for it unless told not to: a zombie has."""
    for _ in range(1000 if wait else 1):
        try:
            if pathlib.Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0] == "Z":
                return True
        except OSError:
            return True
        time.sleep(0.01)
    return False


def main():
    failures = []
    # However this was started, in the background or under nohup, it and what it starts begin from the defaults.
    for number in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(number, signal.SIG_DFL)
    signal.signal(signal.SIGINT, signal.default_int_handler)

    def expect(name, found, wanted):
        if found != wanted:
            failures.append(f"{name}: {found!r}, not {wanted!r}")

    prefixes = tempfile.TemporaryDirectory()

    def measure(*arguments, **how):
        arguments = list(arguments)
        before = arguments.index("--") if "--" in arguments else len(arguments)
        if "--vram-file" in arguments[:before] and "-c" in arguments[before:]:
            # A command of the test's own, whose memory is read from a file: it stays for one reading. Its
            # source is what follows -c, whatever arguments of its own come after.
            if "--log-prefix" not in arguments[:before]:
                arguments[before:before] = ["--log-prefix", tempfile.mkdtemp(dir=prefixes.name) + "/run-"]
                before += 2
            prefix = arguments[arguments.index("--log-prefix") + 1]
            arguments[before:before] = ["--env", f"READINGS={prefix}{{run}}.memory"]
            arguments[arguments.index("-c", before) + 1] += WAITS
        return subprocess.run([sys.executable, str(SCRIPT), "measure", *arguments], capture_output=True, text=True, timeout=300, **how)

    # Nothing the script starts beside its own flow may fail unseen.
    threading.excepthook = lambda raised: failures.append(f"a thread raised {raised.exc_type.__name__}: {raised.exc_value}")

    # Speed is video time over wall time, between the first and the last progress record only.
    lines = [
        "preparing models\n",
        "HSTREAM_PROGRESS stage=0 processed_ns=1000000000 total_ns=60000000000\n",
        "HSTREAM_FRAME 1\n",
        "HSTREAM_PROGRESS stage=0 processed_ns=4000000000\n",
        "HSTREAM_PROGRESS stage=0 processed_ns=7000000000\n",
        "publishing\n",
    ]
    expect("the interval between progress records", reference_run.interval(lines, clock=ticks([10.0, 22.0, 34.0])), (24.0, 6.0))
    expect("one progress record", reference_run.interval(lines[:3], clock=ticks([10.0])), None)
    expect("no progress record", reference_run.interval(["nothing\n"]), None)
    elsewhere = ["x HSTREAM_PROGRESS processed_ns=1000000000\n", "x HSTREAM_PROGRESS processed_ns=2000000000\n"]
    expect("records that are not at the start of their lines", reference_run.interval(elsewhere, clock=ticks([1.0, 2.0])), None)

    # The command's output is read to its close, or, once the command has ended, to the end of what
    # is in the pipe at that moment: what is written afterwards is not waited for.
    reading, writing = os.pipe()
    ended = threading.Event()
    os.write(writing, b"first\nsecond\r\nthird\rno newline")
    os.close(writing)
    expect("output read to its close", list(reference_run.output_lines(reading, ended)), ["first\n", "second\n", "third\n", "no newline"])
    os.close(reading)
    reading, writing = os.pipe()
    os.write(writing, b"before\n\xff\n")
    ended.set()
    output = reference_run.output_lines(reading, ended)
    expect("what was written before the command ended", [next(output), next(output)], ["before\n", "\ufffd\n"])
    os.write(writing, b"after\n")
    expect("what is written after it ended", list(output), [])
    os.close(reading)
    os.close(writing)

    # Memory is read as the command starts and after each wait, until the wait that finds it over.
    readings, failed = [], [0]
    reference_run.watch(reader([100, 300, 200]), Stops(2), 1.0, readings, failed)
    expect("a reading at once and one after each wait", (readings, failed), ([100, 300, 200], [0]))
    # Whatever a reading raises, it is a reading that failed, and the ones after it are still taken.
    for error in (OSError("gone"), ValueError("not a number"), IndexError("nothing printed"), subprocess.TimeoutExpired("nvidia-smi", 10)):
        readings, failed, noted = [], [0], []
        reference_run.watch(reader([100, error, 200]), Stops(2), 1.0, readings, failed, noted.append)
        expect(f"a reading that raises {type(error).__name__}", (readings, failed, noted), ([100, 200], [1], [100, 200]))
    # A reading counts when it was finished while the command ran. None is taken once it has ended, and one
    # that was being taken as it ended is of what came after: it does not count, and neither does its failing.
    readings, failed, taken, over = [], [0], [], Stops(5)
    over.over = True
    reference_run.watch(lambda: taken.append(True) or 100, over, 1.0, readings, failed)
    expect("readings of a command that had ended before the first", (readings, failed, taken), ([], [0], []))
    for name, last in (("a reading", 900), ("a failed reading", OSError("gone"))):
        readings, failed, noted, ending = [], [0], [], Stops(5)
        remaining = iter([100, 300, last])

        def read_as_it_ends(remaining=remaining, ending=ending):
            value = next(remaining)
            if value not in (100, 300):
                ending.over = True
            if isinstance(value, Exception):
                raise value
            return value

        reference_run.watch(read_as_it_ends, ending, 1.0, readings, failed, noted.append)
        expect(f"{name} that was being taken as the command ended", (readings, failed, noted), ([100, 300], [0], [100, 300]))

    # The result is the median of what the runs recorded, and each noise floor the range over the median, exactly.
    three = [{"exit": 0, "fps": rate, "peak_memory_mib": memory, "memory_readings": 60} for rate, memory in ((5.263, 5551), (5.236, 5540), (5.253, 5560))]
    expect(
        "the median of three runs",
        reference_run.summarise(three),
        {"fps": Fraction("5.253"), "noise_floor": Fraction(27, 5253), "peak_memory_mib": Fraction(5551), "memory_noise_floor": Fraction(20, 5551)},
    )
    expect("as it is shown", reference_run.shown(reference_run.summarise(three))["fps"], 5.253)
    two = reference_run.summarise([{"exit": 0, "fps": 5.0, "peak_memory_mib": memory, "memory_readings": 60} for memory in (4999, 5000)])
    expect("the median of two runs", (two["peak_memory_mib"], two["memory_noise_floor"]), (Fraction(9999, 2), Fraction(2, 9999)))
    run = {"exit": 0, "fps": 5.0, "peak_memory_mib": 1, "memory_readings": 60}
    for name, runs, error in (
        ("no runs", [], "there are no runs"),
        ("a run that failed", [run, dict(run, exit=1)], "a run failed"),
        ("a run without an interval", [{"exit": 0, "peak_memory_mib": 1}], "a run printed fewer than two progress records"),
        ("a memory reading that failed", [dict(run, memory_readings_failed=1)], "a GPU memory reading failed"),
        ("a run whose memory was never read", [run, dict(run, memory_readings=0)], "a run ended before its GPU memory was read"),
        ("a run that does not say how often its memory was read", [{key: value for key, value in run.items() if key != "memory_readings"}], "a run ended before its GPU memory was read"),
        ("a frame rate that is not a number", [dict(run, fps=float("nan"))], "a run's frame rate is not a positive number"),
        ("a frame rate without end", [dict(run, fps=float("inf"))], "a run's frame rate is not a positive number"),
        ("a frame rate of nothing", [dict(run, fps=0.0)], "a run's frame rate is not a positive number"),
        ("memory that is not a number", [dict(run, peak_memory_mib=float("nan"))], "a run's GPU memory is not a number"),
        ("memory below the reading before", [dict(run, peak_memory_mib=-20)], "a run's GPU memory stayed below the reading before it"),
        (
            "memory with a median of zero that differs",
            [dict(run, peak_memory_mib=memory) for memory in (0, 0, 100)],
            "the runs' GPU memory has a median of zero and is not the same in each",
        ),
    ):
        expect(name, reference_run.summarise(runs), {"error": error})
    expect("runs that used no memory", reference_run.summarise([dict(run, peak_memory_mib=0)] * 3)["memory_noise_floor"], 0)

    # The budget: the larger of 2% and the two noise floors, for frame rate and for memory apart.
    base = results([100.0, 100.0, 100.0])
    expect("the same result", reference_run.compare(base, results([100.0, 100.0, 100.0])), [])
    expect("faster, with less memory", reference_run.compare(base, results([120.0, 120.0, 120.0], memory=4000)), [])
    expect("2% slower", reference_run.compare(base, results([98.0, 98.0, 98.0])), [])
    expect("more than 2% slower", len(reference_run.compare(base, results([97.999, 97.999, 97.999]))), 1)
    expect("2% more memory", reference_run.compare(base, results([100.0, 100.0, 100.0], memory=5100)), [])
    expect("more than 2% more memory", len(reference_run.compare(base, results([100.0, 100.0, 100.0], memory=5101))), 1)
    expect("slower and larger", len(reference_run.compare(base, results([90.0, 90.0, 90.0], memory=6000))), 2)
    # A noisy base widens the budget to its noise floor: 95, 100, 105 is 10%.
    noisy = results([95.0, 100.0, 105.0])
    expect("at a noisy base's floor", reference_run.compare(noisy, results([90.0, 90.0, 90.0])), [])
    expect("beyond a noisy base's floor", len(reference_run.compare(noisy, results([89.999, 89.999, 89.999]))), 1)
    # So does a noisy head: 86, 91, 96 is 10/91, and 100 less that is above 89.
    expect("within a noisy head's floor", reference_run.compare(base, results([86.0, 91.0, 96.0])), [])
    # Each quantity has its own floor: noise in the frame rate allows no more memory, and the other way round.
    expect("more memory beside a noisy frame rate", len(reference_run.compare(noisy, results([100.0, 100.0, 100.0], memory=5101))), 1)
    uneven = results([100.0, 100.0, 100.0], memory=[4750, 5000, 5250])
    expect("at a base's noisy memory", reference_run.compare(uneven, results([100.0, 100.0, 100.0], memory=5500)), [])
    expect("beyond a base's noisy memory", len(reference_run.compare(uneven, results([100.0, 100.0, 100.0], memory=5501))), 1)
    expect("slower beside noisy memory", len(reference_run.compare(uneven, results([97.9, 97.9, 97.9], memory=5000))), 1)
    # A head's noisy memory: 100, 110, 120 is 20/110 around 110, and 100 with that much more is above 118.
    steady = results([100.0, 100.0, 100.0], memory=100)
    expect("within a head's noisy memory", reference_run.compare(steady, results([100.0, 100.0, 100.0], memory=[100, 110, 120])), [])
    expect("beyond a head's noisy memory", len(reference_run.compare(steady, results([100.0, 100.0, 100.0], memory=[109, 119, 129]))), 1)
    # The limits are exact. 11/101 of 101 is 11, so 90 is at the limit; half a MiB counts; 2.45 less 2% is 2.401.
    expect("at a floor that is not a round number", reference_run.compare(results([95.0, 101.0, 106.0]), results([90.0, 90.0, 90.0])), [])
    expect("beyond a median between two runs", len(reference_run.compare(results([5.0, 5.0], memory=[4999, 5000]), results([5.0, 5.0], memory=5100))), 1)
    expect("at a limit binary fractions miss", reference_run.compare(results([2.45]), results([2.401])), [])
    # Only the runs are read: what a file says its result is changes nothing.
    claimed = dict(results([100.0, 100.0, 100.0]), result={"fps": 1.0, "noise_floor": 0.9, "peak_memory_mib": 1.0, "memory_noise_floor": 0.9})
    expect("a file that misstates its result", len(reference_run.compare(claimed, results([90.0, 90.0, 90.0], memory=6000))), 2)
    failed = {"runs": [{"run": 1, "exit": 1, "peak_memory_mib": 0}]}
    expect("a base without a result", reference_run.compare(failed, base), ["the base has no result: a run failed"])
    expect("a head without a result", reference_run.compare(base, {"runs": []}), ["the head has no result: there are no runs"])
    expect("neither with a result", len(reference_run.compare(failed, failed)), 2)

    with tempfile.TemporaryDirectory() as scratch:
        scratch = pathlib.Path(scratch)
        (scratch / "memory").write_text("1048576000\n")
        constant = ["--source-fps", "60", "--sample-seconds", "0.05", "--vram-file", str(scratch / "memory")]

        def arguments(command, **changed):
            """What `run_once` is given for `command`, as the command line would give it."""
            given = dict(command=[sys.executable, "-c", command + WAITS], env=[f"READINGS={scratch}/once-{{run}}.memory"], vram_file=str(scratch / "memory"), nvidia_gpu=None, log_prefix=str(scratch / "once-"), sample_seconds=0.05, source_fps=60.0, grace_seconds=60.0)
            return argparse.Namespace(**dict(given, **changed))

        # What is made of the times between the records: speed is video over wall, and frame rate that
        # times the recording's rate. The times themselves are put in place of the script's own.
        timing = reference_run.interval

        def four_seconds(lines, clock=None):
            return (4.0, timing(lines, clock=ticks([0.0, 4.0]))[1] * 2)

        reference_run.interval = four_seconds
        try:
            run = reference_run.run_once(arguments(TWO_RECORDS), 7)
        finally:
            reference_run.interval = timing
        expect("a run's number, status and rates", {key: run[key] for key in ("run", "exit", "wall_seconds", "video_seconds", "speed", "fps")}, {"run": 7, "exit": 0, "wall_seconds": 4.0, "video_seconds": 2.0, "speed": 0.5, "fps": 30.0})
        expect("its memory, which did not change", (run["memory_before_mib"], run["peak_memory_mib"], run["memory_readings"] >= 1, run["memory_readings_failed"]), (1000, 0, True, 0))

        # Memory that misses the reading before by a single byte is below it, and the run has no result.
        bytes_read = itertools.chain([104857600], itertools.repeat(104857599))
        reading, reference_run.read_memory = reference_run.read_memory, lambda _arguments: next(bytes_read)
        try:
            run = reference_run.run_once(arguments(TWO_RECORDS), 1)
        finally:
            reference_run.read_memory = reading
        expect("memory a byte below the reading before", (run["memory_before_mib"], run["peak_memory_mib"]), (100, -1))
        expect("its result", reference_run.summarise([dict(run, fps=5.0)]), {"error": "a run's GPU memory stayed below the reading before it"})

        # Memory is read until the command has ended, not for as long as its output takes to read: what
        # something else takes afterwards is not this run's. Here memory rises by 800 MiB a while after the
        # command has ended, and the reading of its output is held up for longer than that.
        ended_at = []

        def rises_afterwards(_arguments):
            if not ended_at and gone(int((scratch / "pid").read_text()) if (scratch / "pid").exists() else os.getpid(), wait=False):
                ended_at.append(time.monotonic())
            return 1048576 * (900 if ended_at and time.monotonic() - ended_at[0] > 0.5 else 100)

        def held_up(lines, clock=None):
            found = timing(lines, clock=ticks([0.0, 1.0]))
            time.sleep(1.5)
            return found

        reading, reference_run.read_memory = reference_run.read_memory, rises_afterwards
        reference_run.interval = held_up
        try:
            run = reference_run.run_once(arguments(f"import os; open({str(scratch / 'pid')!r}, 'w').write(str(os.getpid()));" + TWO_RECORDS), 1)
        finally:
            reference_run.read_memory, reference_run.interval = reading, timing
        # The command ran, and memory did rise in the end, as the next reading shows: it was not this run's.
        expect("the command whose memory is read", (run["exit"], run.get("video_seconds"), gone(int((scratch / "pid").read_text()))), (0, 1.0, True))
        rises_afterwards(None)
        time.sleep(0.6)
        expect("memory afterwards", rises_afterwards(None), 1048576 * 900)
        expect("memory that rose after the command had ended", (run["memory_before_mib"], run["peak_memory_mib"]), (100, 0))

        # The whole of it, from the command line, on a command that prints two progress records.
        command = TWO_RECORDS + "open(os.environ['MARK'], 'w').write(f'{sys.argv[1]}, parent {os.getppid()}, input {sys.stdin.read()!r}')"
        for name in ("base", "head"):
            run = measure(
                "--runs",
                "2",
                *constant,
                "--env",
                f"MARK={scratch}/mark-{{run}}",
                "--log-prefix",
                f"{scratch}/{name}-",
                "--output",
                str(scratch / f"{name}.json"),
                "--",
                sys.executable,
                "-c",
                command,
                "run {run} of {pid}",
                input="not for the command",
            )
            expect(f"measuring the {name}", (run.returncode, run.stderr), (0, ""))
        measured = json.loads((scratch / "base.json").read_text())
        expect("two runs measured", [run["run"] for run in measured["runs"]], [1, 2])
        # The command names the process that started it, as the applications require of
        # HSTREAM_UI_PARENT_PID, and reads nothing.
        for number in (1, 2):
            mark = (scratch / f"mark-{number}").read_text()
            starter = mark.partition(" of ")[2].partition(",")[0]
            expect(f"run {number}'s number, the starting process and an empty input", mark, f"run {number} of {starter}, parent {starter}, input ''")
        expect("each run's output kept", (scratch / "base-1.log").read_text().count("HSTREAM_PROGRESS"), 2)
        expect("a second of video in each run", [run["video_seconds"] for run in measured["runs"]], [1.0, 1.0])
        expect("the result written is the two runs' median", Fraction(str(measured["result"]["fps"])).limit_denominator(10**6), sum(Fraction(str(run["fps"])) for run in measured["runs"]) / 2)
        expect("memory less the reading before", measured["result"]["peak_memory_mib"], 0)

        def compared(base, head):
            done = subprocess.run([sys.executable, str(SCRIPT), "compare", str(scratch / base), str(scratch / head)], capture_output=True, text=True)
            return done.returncode, done.stdout.strip().splitlines()

        expect("a result compared with itself", compared("base.json", "base.json"), (0, ["within the budget"]))
        (scratch / "good.json").write_text(json.dumps(results([100.0, 100.0, 100.0])))
        (scratch / "worse.json").write_text(json.dumps(results([90.0, 90.0, 90.0], memory=6000)))
        status, reasons = compared("good.json", "worse.json")
        expect("a slower and larger head", (status, len(reasons)), (1, 2))

        # Memory from nvidia-smi: MiB as it prints them, asked of the GPU that was named. The peak is the
        # largest reading, not the last, less the one before; a reading that fails, or memory that never
        # reaches the reading before, fails the measurement.
        (scratch / "bin").mkdir()
        (scratch / "bin" / "nvidia-smi").write_text(NVIDIA_SMI)
        (scratch / "bin" / "nvidia-smi").chmod(0o755)
        # The command stays until memory has been asked for four times: before it, and three times since. The
        # stand-in counts a reading as it begins, and readings follow one another, so the two that came
        # before the fourth are finished by then, whether they gave a number or failed.
        thrice = "\nwhile int(open(os.environ['COUNTER']).read() or 0) < 4: time.sleep(0.01)"
        nvidia = ["--runs", "1", "--source-fps", "60", "--sample-seconds", "0.05", "--nvidia-gpu", "7", "--env", f"COUNTER={scratch}/counter"]
        nvidia += ["--", sys.executable, "-c", TWO_RECORDS + thrice]
        for name, second, later, error, wanted in (
            ("memory that rose by 300 MiB and fell again", "400\n", "200\n", None, {"exit": 0, "memory_before_mib": 100, "peak_memory_mib": 300, "memory_readings_failed": 0}),
            ("a reading that printed nothing", "", "", "a GPU memory reading failed", {"exit": 0, "memory_before_mib": 100, "peak_memory_mib": 0, "memory_readings": 0}),
            ("a reading that is not a number", "N/A\n", "200\n", "a GPU memory reading failed", {"exit": 0, "memory_before_mib": 100, "peak_memory_mib": 100, "memory_readings_failed": 1}),
            ("memory below the reading before", "80\n", "80\n", "a run's GPU memory stayed below the reading before it", {"exit": 0, "memory_before_mib": 100, "peak_memory_mib": -20}),
        ):
            (scratch / "counter").unlink(missing_ok=True)
            environment = dict(os.environ, PATH=f"{scratch}/bin:{os.environ['PATH']}", COUNTER=str(scratch / "counter"), ASKED=str(scratch / "asked"), SECOND=second, LATER=later)
            run = measure(*nvidia, env=environment)
            first, summary = (json.loads(line) for line in run.stdout.splitlines()[:2])
            expect(name, (run.returncode, {key: first[key] for key in wanted}), (1 if error else 0, wanted))
            expect(f"{name}: why there is no result", summary.get("error"), error)
        expect("what nvidia-smi is asked", (scratch / "asked").read_text().split(), ["--id=7", "--query-gpu=memory.used", "--format=csv,noheader,nounits"])

        # The command's environment: eight of the caller's variables and what --env sets, whatever else the caller has.
        told = "import json; json.dump(dict(os.environ, PARENT=str(os.getppid())), open(os.environ['TOLD_AT'], 'w'));"
        caller = {
            "PATH": os.environ["PATH"],
            "HOME": "/home/someone",
            "USER": "someone",
            "LOGNAME": "someone",
            "LANG": "C.UTF-8",
            "LC_ALL": "C.UTF-8",
            "TMPDIR": str(scratch),
            "XDG_RUNTIME_DIR": "/run/user/1",
            "HM_CONFIG_ROOT": "/elsewhere",
            "HM_GAME_DIR": "/the/caller's/games",
            "HSTREAM_UI_PREVIEW_OVERLAYS": "players",
            "HSTREAM_USER_CONFIG_SNAPSHOT": "/elsewhere",
            "GST_DEBUG": "9",
            "LD_LIBRARY_PATH": "/elsewhere",
            "TEST_SRCDIR": "/elsewhere",
            "TEST_WORKSPACE": "elsewhere",
            "BUILD_WORKSPACE_DIRECTORY": "/elsewhere",
            "USE_NEW_NVSTREAMMUX": "no",
            "CUDA_VISIBLE_DEVICES": "3",
            "XDG_CACHE_HOME": "/elsewhere",
        }
        run = measure("--runs", "1", *constant, "--env", "HM_GAME_DIR=/games", "--env", "HSTREAM_UI_PARENT_PID={pid}", "--env", f"TOLD_AT={scratch}/environment", "--", sys.executable, "-c", TWO_RECORDS + told, env=caller)
        seen = json.loads((scratch / "environment").read_text())
        starter, parent = seen.pop("HSTREAM_UI_PARENT_PID", ""), seen.pop("PARENT", None)
        # The test's own addition, which names where the run's memory readings go.
        expect("where the command is told its memory readings go", seen.pop("READINGS", "").endswith("1.memory"), True)
        kept = {name: caller[name] for name in ("PATH", "HOME", "USER", "LOGNAME", "LANG", "LC_ALL", "TMPDIR", "XDG_RUNTIME_DIR")}
        expect("the command's environment", seen, dict(kept, HM_GAME_DIR="/games", TOLD_AT=f"{scratch}/environment"))
        expect("the starting process, named in the environment", starter, parent)

        # A command that fails after printing its records fails the measurement, and its status is recorded.
        failing = measure("--runs", "1", *constant, "--", sys.executable, "-c", TWO_RECORDS + "sys.exit(3)")
        first, summary = (json.loads(line) for line in failing.stdout.splitlines()[:2])
        expect("a command that fails", (failing.returncode, first["exit"], "fps" in first, summary), (1, 3, True, {"error": "a run failed"}))
        # Output that is not text does not stop the measuring, nor does a locale that cannot write it down.
        # A carriage return ends a line as the applications' progress bars use it.
        garbled_output = "os.write(1, b'\\xff\\xfe not text\\n drawing a bar\\r');"
        for name, environment in (("in this locale", dict(os.environ)), ("in the C locale", dict(os.environ, LC_ALL="C", PYTHONUTF8="0", PYTHONCOERCECLOCALE="0"))):
            garbled = measure("--runs", "1", *constant, "--log-prefix", f"{scratch}/garbled-", "--", sys.executable, "-c", "import os;" + garbled_output + TWO_RECORDS, env=environment)
            first = json.loads(garbled.stdout.splitlines()[0]) if garbled.stdout else {}
            expect(f"a command whose output is not all text, {name}", (garbled.returncode, first.get("video_seconds")), (0, 1.0))
            expect(f"its log, {name}", (scratch / "garbled-1.log").read_bytes().count(b"HSTREAM_PROGRESS"), 2)

        # A last line without its newline is still a line.
        unfinished = "import sys; sys.stdout.write('HSTREAM_PROGRESS processed_ns=0\\nHSTREAM_PROGRESS processed_ns=3000000000'); sys.stdout.flush()"
        run = measure("--runs", "1", *constant, "--log-prefix", f"{scratch}/unfinished-", "--", sys.executable, "-c", unfinished)
        first = json.loads(run.stdout.splitlines()[0]) if run.stdout else {}
        expect("output that ends without a newline", (run.returncode, first.get("video_seconds"), (scratch / "unfinished-1.log").read_text()), (0, 3.0, "HSTREAM_PROGRESS processed_ns=0\nHSTREAM_PROGRESS processed_ns=3000000000"))

        # What a command starts and leaves does not keep the measurement waiting, whether or not it ends
        # with the command: one still in its process group is killed, and one that left the group is left
        # running and simply not waited for.
        for name, how, killed in (("in its group", "", True), ("outside its group", ", start_new_session=True", False)):
            run = measure("--runs", "1", *constant, "--log-prefix", f"{scratch}/left-", "--", sys.executable, "-c", "import os, sys;" + STARTS_ANOTHER.format(how=how) + TWO_RECORDS)
            command_pid, other_pid = (int(word) for word in (scratch / "left-1.log").read_text().splitlines()[0].split())
            expect(f"a command that leaves a process {name}", (run.returncode, gone(command_pid)), (0, True))
            if killed:
                expect(f"the process left {name}", gone(other_pid), True)
            else:
                # reference_run only ever signals the command's own process
                # group, and this one left it, so nothing should have killed
                # it. If it has gone, the measurement reached outside that
                # group -- which is the whole point of this case.
                left = gone(other_pid, wait=False)
                expect(f"the process left {name}", left, False)
                if not left:
                    os.kill(other_pid, signal.SIGKILL)

        # One that left the group and goes on writing does not keep the measurement reading.
        # It starts writing once the command has printed its two lines and its records, so that what it writes
        # cannot land among them: the command says when.
        go = str(scratch / "writer.go")
        writes = f"import os, sys, time\nwhile not os.path.exists({go!r}): time.sleep(0.01)\nwhile True: sys.stdout.write(chr(120) * 1000 + chr(10))"
        writer = f"import subprocess; other = subprocess.Popen([sys.executable, '-c', {writes!r}], start_new_session=True); print(os.getpid(), other.pid, flush=True);"
        run = measure("--runs", "1", *constant, "--log-prefix", f"{scratch}/writer-", "--", sys.executable, "-c", "import os, sys;" + writer + TWO_RECORDS + f"open({go!r}, 'w').close()")
        command_pid, other_pid = (int(word) for word in re.search(r"^(\d+ \d+)$", (scratch / "writer-1.log").read_text(), re.MULTILINE).group(1).split())
        first = json.loads(run.stdout.splitlines()[0]) if run.stdout else {}
        expect("a command that leaves a process writing", (run.returncode, first.get("video_seconds"), gone(command_pid)), (0, 1.0, True))
        # Beside the run's log, each memory reading that counted: seconds since the command started, and bytes.
        noted = (scratch / "writer-1.memory").read_text().splitlines()
        expect("the readings written beside the log", (len(noted), all(re.fullmatch(r"\d+\.\d{3} \d+", line) for line in noted)), (first.get("memory_readings"), True))
        kill_if_there(other_pid)

        # A caller that ignores SIGCHLD would have the kernel collect the command, and its status with it.
        ignoring = measure("--runs", "1", *constant, "--", sys.executable, "-c", TWO_RECORDS + "sys.exit(3)", preexec_fn=lambda: signal.signal(signal.SIGCHLD, signal.SIG_IGN))
        first = json.loads(ignoring.stdout.splitlines()[0]) if ignoring.stdout else {}
        expect("a command that fails under a caller that ignores SIGCHLD", (ignoring.returncode, first.get("exit")), (1, 3))

        # The script itself told to end, as a job scheduler or a closing terminal tells it: the command ends with it.
        for name, which in (("SIGTERM", signal.SIGTERM), ("SIGHUP", signal.SIGHUP), ("SIGINT", signal.SIGINT)):
            log = scratch / f"told-{name}-1.log"
            script = subprocess.Popen(
                [sys.executable, str(SCRIPT), "measure", "--runs", "1", *constant, "--log-prefix", f"{scratch}/told-{name}-", "--", sys.executable, "-c", "import os, sys, time;" + STARTS_ANOTHER.format(how="") + "time.sleep(600)"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            for _ in range(6000):
                if log.exists() and log.read_text().count("\n"):
                    break
                time.sleep(0.01)
            pids = [int(word) for word in log.read_text().split()]
            script.send_signal(which)
            status = script.wait(timeout=120)
            expect(f"the script after {name}", (status != 0, len(pids), [gone(pid) for pid in pids]), (True, 2, [True, True]))

        # A signal the caller ignores stays ignored, as under nohup or for a shell's background job: the
        # measurement goes on and gives its result.
        for name, which in (("SIGTERM", signal.SIGTERM), ("SIGHUP", signal.SIGHUP), ("SIGINT", signal.SIGINT)):
            log, go = scratch / f"ignored-{name}-1.log", scratch / f"ignored-{name}.go"
            waits = f"import os, sys, time; print(os.getpid(), flush=True)\nwhile not os.path.exists({str(go)!r}): time.sleep(0.01)\n" + TWO_RECORDS + WAITS
            script = subprocess.Popen(
                [sys.executable, str(SCRIPT), "measure", "--runs", "1", *constant, "--log-prefix", f"{scratch}/ignored-{name}-", "--env", f"READINGS={scratch}/ignored-{name}-{{run}}.memory", "--", sys.executable, "-c", waits],
                stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL,
                text=True,
                preexec_fn=lambda which=which: signal.signal(which, signal.SIG_IGN),
            )
            for _ in range(6000):
                if log.exists() and log.read_text().count("\n"):
                    break
                time.sleep(0.01)
            command_pid = int(log.read_text().split()[0])
            script.send_signal(which)
            time.sleep(0.5)
            still_running = not gone(command_pid, wait=False)
            go.touch()
            try:
                printed, _ = script.communicate(timeout=120)
            except subprocess.TimeoutExpired:
                script.kill()
                printed, _ = script.communicate()
            first = json.loads(printed.splitlines()[0]) if printed else {}
            expect(f"a measurement whose caller ignores {name}", (still_running, script.returncode, first.get("exit"), first.get("video_seconds")), (True, 0, 0, 1.0))

        # A second request to end, while the first is still being carried out, does not cut that short: the
        # command here does not end when asked, and is still killed when its time is up.
        log = scratch / "twice-1.log"
        stubborn = "import os, signal, sys, time; signal.signal(signal.SIGTERM, signal.SIG_IGN);" + STARTS_ANOTHER.format(how="") + "time.sleep(600)"
        script = subprocess.Popen(
            [sys.executable, str(SCRIPT), "measure", "--runs", "1", *constant, "--grace-seconds", "3", "--log-prefix", f"{scratch}/twice-", "--", sys.executable, "-c", stubborn],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        for _ in range(6000):
            if log.exists() and log.read_text().count("\n"):
                break
            time.sleep(0.01)
        pids = [int(word) for word in log.read_text().split()]
        script.send_signal(signal.SIGTERM)
        time.sleep(1)
        script.send_signal(signal.SIGTERM)
        status = script.wait(timeout=120)
        expect("the script told twice to end", (status != 0, len(pids), [gone(pid) for pid in pids]), (True, 2, [True, True]))

        # A request to end that arrives as the command is being started waits until its end is arranged for.
        # Here it arrives the moment the command exists, before the script has done anything else with it.
        starting, handlers = reference_run.Command.__init__, {number: signal.getsignal(number) for number in (signal.SIGTERM, signal.SIGHUP, signal.SIGINT, signal.SIGCHLD)}
        started = []

        def settle():
            """Undo what the script's handlers did here: a request still waiting is dropped, the three are let through again, and the test's own handlers are back."""
            for number in reference_run.STOPPING:
                signal.signal(number, signal.SIG_IGN)
            signal.pthread_sigmask(signal.SIG_UNBLOCK, reference_run.STOPPING)
            for number, handler in handlers.items():
                signal.signal(number, handler)

        def told_at_once(self, *given):
            starting(self, *given)
            started.append(self.process.pid)
            os.kill(os.getpid(), signal.SIGTERM)

        reference_run.Command.__init__ = told_at_once
        reference_run.stop_on_signals()
        try:
            reference_run.run_once(arguments("import time; time.sleep(600)", grace_seconds=5.0), 1)
            failures.append("a measurement told to end as its command started returned a result")
        except SystemExit as stopped:
            expect("the script's status when told to end", stopped.code, 128 + signal.SIGTERM)
        finally:
            reference_run.Command.__init__ = starting
            settle()
        expect("a command started as the script was told to end", [gone(pid) for pid in started], [True])
        expect("the threads left after it", [thread.name for thread in threading.enumerate() if thread is not threading.main_thread()], [])

        # A second request that arrives as the cleaning up begins, before its first step, does not stop it:
        # the first request holds later ones back from inside its handler. The command is asked to end the
        # moment it exists, so it may not yet ignore the request; the cleaning up runs to its end either way.
        del started[:]
        deferring, begun = reference_run.deferred_signals, []

        def and_again():
            begun.append(True)
            if len(begun) == 2:
                os.kill(os.getpid(), signal.SIGTERM)
            return deferring()

        reference_run.Command.__init__, reference_run.deferred_signals = told_at_once, and_again
        reference_run.stop_on_signals()
        try:
            reference_run.run_once(arguments("import signal, time; signal.signal(signal.SIGTERM, signal.SIG_IGN); time.sleep(600)", grace_seconds=0.5), 1)
            failures.append("a measurement told twice to end returned a result")
        except SystemExit as stopped:
            expect("the script's status when told again as it began to clean up", stopped.code, 128 + signal.SIGTERM)
        finally:
            reference_run.Command.__init__, reference_run.deferred_signals = starting, deferring
            settle()
        expect("how often signals were held back", len(begun), 2)
        expect("a command whose script was told again as it began to clean up", [gone(pid) for pid in started], [True])
        expect("the threads left after that", [thread.name for thread in threading.enumerate() if thread is not threading.main_thread()], [])

        # A command that was started and cannot be watched is ended before the failure goes on.
        making, thread, made = subprocess.Popen, threading.Thread, []

        def recorded(*given, **how):
            made.append(making(*given, **how))
            return made[-1]

        class Unstartable(thread):
            def start(self):
                raise RuntimeError("can't start new thread")

        reference_run.subprocess.Popen, reference_run.threading.Thread = recorded, Unstartable
        try:
            reference_run.run_once(arguments("import time; time.sleep(600)"), 1)
            failures.append("a measurement whose command could not be watched returned a result")
        except RuntimeError as error:
            expect("why it could not be watched", str(error), "can't start new thread")
        finally:
            reference_run.subprocess.Popen, reference_run.threading.Thread = making, thread
        expect("a command that could not be watched", [(gone(process.pid), process.returncode is not None) for process in made], [(True, True)])

        # A command that has ended before its memory could be read once has no reading: what is read
        # afterwards is not its own. Here the first reading of the run is held until the command has ended.
        commands, asked = [], []

        def kept(self, *given):
            starting(self, *given)
            commands.append(self)

        def too_late(_arguments):
            asked.append(True)
            if len(asked) > 1:
                commands[0].ended.wait()
            return 1048576 * (100 if len(asked) == 1 else 900)

        reading, reference_run.read_memory, reference_run.Command.__init__ = reference_run.read_memory, too_late, kept
        try:
            # The command as it is, without the wait for a reading that the other cases give theirs.
            run = reference_run.run_once(argparse.Namespace(**dict(vars(arguments(TWO_RECORDS)), command=[sys.executable, "-c", TWO_RECORDS])), 1)
        finally:
            reference_run.read_memory, reference_run.Command.__init__ = reading, starting
        expect("a command that ended before its memory was read", (run["exit"], run["memory_readings"], run["peak_memory_mib"], run["memory_readings_failed"]), (0, 0, 0, 0))
        expect("its result", reference_run.summarise([run]), {"error": "a run ended before its GPU memory was read"})

        # A measurement that is cut short leaves nothing running: not the command, not what it started, not
        # the readings. The command is asked to end first, and killed if it has not ended in time.
        # The one that ends when asked has a minute to, so that a host too busy to run it for a moment does not
        # fail the case; the one that does not is given a third of a second, and nothing has to happen in it.
        for name, on_request, asked, grace in (
            ("that ends when asked", f"lambda *_: (open({str(scratch / 'asked')!r}, 'w').close(), os._exit(0))", True, 60.0),
            ("that does not end when asked", "signal.SIG_IGN", False, 0.3),
        ):
            started = []

            def interrupted(lines, clock=None):
                started.extend(int(word) for word in next(iter(lines)).split())
                raise KeyboardInterrupt

            (scratch / "asked").unlink(missing_ok=True)
            reference_run.interval = interrupted
            try:
                reference_run.run_once(arguments(f"import os, signal, sys, time; signal.signal(signal.SIGTERM, {on_request});" + STARTS_ANOTHER.format(how="") + "time.sleep(600)", grace_seconds=grace), 1)
                failures.append(f"an interrupted measurement of a command {name} returned a result")
            except KeyboardInterrupt:
                pass
            finally:
                reference_run.interval = timing
            expect(f"a command {name}, and what it started", ([gone(pid) for pid in started], (scratch / "asked").exists()), ([True, True], asked))
            expect(f"the threads left after a command {name}", [thread.name for thread in threading.enumerate() if thread is not threading.main_thread()], [])
        # What is left when the time is up is killed and not waited for. Here the command does not end, and
        # what it started would take two minutes to: with a third of a second, it is killed before it has
        # finished. Two minutes, so that only a pause of the host that long, between the request and the
        # kill, would let it finish all the same.
        unhurried = "import os, signal, time; signal.signal(signal.SIGTERM, lambda *_: (time.sleep(120), open(%r, 'w').close(), os._exit(0))); print('ready', flush=True); time.sleep(600)" % str(scratch / "unhurried")
        started = []

        def interrupted_once_ready(lines, clock=None):
            ready = False
            for line in lines:
                started.extend(int(word) for word in line.split() if word.isdigit())
                ready = ready or "ready" in line
                if ready and started:
                    raise KeyboardInterrupt

        reference_run.interval = interrupted_once_ready
        try:
            reference_run.run_once(
                arguments(f"import os, signal, subprocess, sys, time; signal.signal(signal.SIGTERM, signal.SIG_IGN); other = subprocess.Popen([sys.executable, '-c', {unhurried!r}]); print(os.getpid(), other.pid, flush=True); time.sleep(600)", grace_seconds=0.3),
                1,
            )
            failures.append("an interrupted measurement of a command given a third of a second returned a result")
        except KeyboardInterrupt:
            pass
        finally:
            reference_run.interval = timing
        expect("a command given a third of a second, and what it started", ([gone(pid) for pid in started], (scratch / "unhurried").exists()), ([True, True], False))

        # What the command started is given the time too, when the command itself ends at once: a minute,
        # for a process that needs half a second.
        slow = "import os, signal, time; signal.signal(signal.SIGTERM, lambda *_: (time.sleep(0.5), open(%r, 'w').close(), os._exit(0))); print('ready', flush=True); time.sleep(600)" % str(scratch / "finished")
        started = []

        def interrupted_when_ready(lines, clock=None):
            # The command says which processes there are and its child that it is ready, in either order.
            ready = False
            for line in lines:
                started.extend(int(word) for word in line.split() if word.isdigit())
                ready = ready or "ready" in line
                if ready and started:
                    raise KeyboardInterrupt

        reference_run.interval = interrupted_when_ready
        try:
            reference_run.run_once(
                arguments(f"import os, subprocess, sys, time; other = subprocess.Popen([sys.executable, '-c', {slow!r}]); print(os.getpid(), other.pid, flush=True); time.sleep(600)", grace_seconds=60.0),
                1,
            )
            failures.append("an interrupted measurement of a command with a slow child returned a result")
        except KeyboardInterrupt:
            pass
        finally:
            reference_run.interval = timing
        expect("a process the command started, given time to end", ([gone(pid) for pid in started], (scratch / "finished").exists()), ([True, True], True))

        # How long that time is, on a clock of the test's. The script's own is put aside while a command that
        # ignores the request is ended, and the stand-in moves one step each time the script waits: a 128th
        # of a second for the times under two seconds, a quarter for the long one. The command is killed
        # when the time asked for has passed on that clock and no step later, whether that is less than the
        # 20 seconds the script has of its own or more, and whether or not it is a round number.
        for asked, step in ((0.04, 1 / 128), (0.3, 1 / 128), (1.7, 1 / 128), (25.0, 1 / 4)):
            passed = [0.0]

            def waited(_seconds, step=step):
                passed[0] += step

            deaf = reference_run.Command([sys.executable, "-c", "import signal, time; signal.signal(signal.SIGTERM, signal.SIG_IGN); print('ready', flush=True); time.sleep(600)"], dict(os.environ), asked)
            own, reference_run.time = reference_run.time, types.SimpleNamespace(monotonic=lambda: passed[0], sleep=waited)
            try:
                # It ignores the request from here on.
                deaf.process.stdout.readline()
                deaf.end()
            finally:
                reference_run.time = own
                deaf.end()
            expect(f"the time a command asked to end had with {asked} seconds asked for", (asked <= passed[0] < asked + step, gone(deaf.process.pid)), (True, True))

        # The time comes from the command line: the one given, and 20 seconds when none is. A run is not
        # started here; what it would be given is taken where the script hands it over.
        handed = []

        class Handed(Exception):
            pass

        def handed_over(given, _number):
            handed.append(given.grace_seconds)
            raise Handed

        running, stopping, command_line = reference_run.run_once, reference_run.stop_on_signals, sys.argv
        reference_run.run_once, reference_run.stop_on_signals = handed_over, lambda: None
        try:
            for extra in ([], ["--grace-seconds", "3"], ["--grace-seconds", "45.5"]):
                sys.argv = [str(SCRIPT), "measure", *constant, *extra, "--", "true"]
                try:
                    reference_run.main()
                    failures.append("the script went on without a run")
                except Handed:
                    pass
        finally:
            reference_run.run_once, reference_run.stop_on_signals, sys.argv = running, stopping, command_line
        expect("the time a run is given from the command line", handed, [20.0, 3.0, 45.5])

        # And a run starts its command with the time it was given.
        with_time = []
        starting = reference_run.Command.__init__

        def started_with(self, command, environment, grace):
            with_time.append(grace)
            starting(self, command, environment, grace)

        reference_run.Command.__init__ = started_with
        try:
            reference_run.run_once(arguments(TWO_RECORDS, grace_seconds=7.5), 1)
        finally:
            reference_run.Command.__init__ = starting
        expect("the time a run's command is started with", with_time, [7.5])

        for name, extra in (
            ("no command", constant),
            ("a variable without a value", [*constant, "--env", "NAME", "--", "true"]),
            ("no run", [*constant, "--runs", "0", "--", "true"]),
            ("no time between readings", ["--source-fps", "60", "--vram-file", str(scratch / "memory"), "--sample-seconds", "0", "--", "true"]),
            ("readings without end apart", ["--source-fps", "60", "--vram-file", str(scratch / "memory"), "--sample-seconds", "inf", "--", "true"]),
            ("a frame rate that is not a number", ["--source-fps", "nan", "--vram-file", str(scratch / "memory"), "--", "true"]),
            ("a frame rate below nothing", ["--source-fps", "-60", "--vram-file", str(scratch / "memory"), "--", "true"]),
        ):
            expect(name, measure(*extra).returncode, 2)

    # The inputs: a hash and a path below the game's directory on every line, each path once,
    # with both cameras' seven chapters among them.
    listed = []
    for number, line in enumerate(INPUTS.read_text().splitlines(), 1):
        match = re.fullmatch(r"[0-9a-f]{64}  ([^/\s][^\s]*)", line)
        if not match or ".." in match.group(1).split("/"):
            failures.append(f"{INPUTS.name}:{number}: not a hash and a path below the game's directory")
        else:
            listed.append(match.group(1))
    expect("each input listed once", len(listed), len(set(listed)))
    chapters = sorted(name for name in listed if "/" not in name)
    expect("the recording's chapters", chapters, [f"GX0{chapter}010{camera}.MP4" for chapter in range(1, 8) for camera in (6, 7)])
    private = [name for name in listed if "/" in name]
    expect("everything else is the game's private state", [name for name in private if not name.startswith("_hockeymon/")], [])
    # These two are rewritten by a run or differ from copy to copy, so no hash of them can hold.
    expect("neither the inventory nor the generation record", [name for name in private if name.endswith(("/manifest.json", "/stitching_generation_id"))], [])

    # The user configuration: the envelope the applications read, with no values.
    settings = [line for line in USER_CONFIGURATION.read_text().splitlines() if line and not line.startswith("#")]
    expect("a user configuration with nothing in it", settings, ["schema: 1", 'source_path: ""', "values: {}"])

    for failure in failures:
        print(failure, file=sys.stderr)
    if failures:
        sys.exit(1)
    print("the reference run's timing, median, noise floor and budget are as documented, and its inputs and user configuration are well formed")


if __name__ == "__main__":
    main()
