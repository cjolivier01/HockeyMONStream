#!/usr/bin/env python3
"""The reference run's arithmetic and its budget, on made-up runs: no GPU and no pipeline.

Also what the two files beside the script must stay: a list of inputs that
`sha256sum -c` can read from the game's directory, and a user configuration
with no values in it.
"""

import argparse
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile
import threading
from fractions import Fraction

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import reference_run  # noqa: E402

SCRIPT = pathlib.Path(__file__).with_name("reference_run.py")
INPUTS = pathlib.Path(__file__).with_name("reference_run_inputs.sha256")
USER_CONFIGURATION = pathlib.Path(__file__).with_name("reference_run_user_config.yaml")

# In place of nvidia-smi: 100 MiB the first time it is asked, what LATER holds after that.
NVIDIA_SMI = """#!/bin/sh
count=$(cat "$COUNTER" 2>/dev/null || echo 0)
echo $((count + 1)) > "$COUNTER"
echo "$*" > "$ASKED"
if [ "$count" -eq 0 ]; then echo 100; else printf '%s' "$LATER"; fi
"""
# A command that prints two progress records a second of video and a fifth of a second apart.
TWO_RECORDS = (
    "import os, sys, time;"
    "print('HSTREAM_PROGRESS processed_ns=0', flush=True); time.sleep(0.2);"
    "print('HSTREAM_PROGRESS processed_ns=1000000000', flush=True);"
)


def ticks(times):
    """A clock that reads the next of `times` each time it is asked."""
    remaining = iter(times)
    return lambda: next(remaining)


class Stops:
    """In place of the event that ends memory readings: set on the wait after `waits` of them."""

    def __init__(self, waits):
        self.waits = waits

    def wait(self, _period):
        self.waits -= 1
        return self.waits < 0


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
    return {"runs": [{"run": index + 1, "exit": 0, "fps": rate, "peak_memory_mib": amount} for index, (rate, amount) in enumerate(zip(rates, amounts))]}


def main():
    failures = []

    def expect(name, found, wanted):
        if found != wanted:
            failures.append(f"{name}: {found!r}, not {wanted!r}")

    def measure(*arguments, **how):
        return subprocess.run([sys.executable, str(SCRIPT), "measure", *arguments], capture_output=True, text=True, **how)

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

    # Memory is read as the command starts and after each wait, until the wait that finds it over.
    readings, failed = [], [0]
    reference_run.watch(reader([100, 300, 200]), Stops(2), 1.0, readings, failed)
    expect("a reading at once and one after each wait", (readings, failed), ([100, 300, 200], [0]))
    # Whatever a reading raises, it is a reading that failed, and the ones after it are still taken.
    for error in (OSError("gone"), ValueError("not a number"), IndexError("nothing printed"), subprocess.TimeoutExpired("nvidia-smi", 10)):
        readings, failed = [], [0]
        reference_run.watch(reader([100, error, 200]), Stops(2), 1.0, readings, failed)
        expect(f"a reading that raises {type(error).__name__}", (readings, failed), ([100, 200], [1]))

    # The result is the median of what the runs recorded, and each noise floor the range over the median, exactly.
    three = [{"exit": 0, "fps": rate, "peak_memory_mib": memory} for rate, memory in ((5.263, 5551), (5.236, 5540), (5.253, 5560))]
    expect(
        "the median of three runs",
        reference_run.summarise(three),
        {"fps": Fraction("5.253"), "noise_floor": Fraction(27, 5253), "peak_memory_mib": Fraction(5551), "memory_noise_floor": Fraction(20, 5551)},
    )
    expect("as it is shown", reference_run.shown(reference_run.summarise(three))["fps"], 5.253)
    two = reference_run.summarise([{"exit": 0, "fps": 5.0, "peak_memory_mib": memory} for memory in (4999, 5000)])
    expect("the median of two runs", (two["peak_memory_mib"], two["memory_noise_floor"]), (Fraction(9999, 2), Fraction(2, 9999)))
    run = {"exit": 0, "fps": 5.0, "peak_memory_mib": 1}
    for name, runs, error in (
        ("no runs", [], "there are no runs"),
        ("a run that failed", [run, dict(run, exit=1)], "a run failed"),
        ("a run without an interval", [{"exit": 0, "peak_memory_mib": 1}], "a run printed fewer than two progress records"),
        ("a memory reading that failed", [dict(run, memory_readings_failed=1)], "a GPU memory reading failed"),
        ("a frame rate that is not a number", [dict(run, fps=float("nan"))], "a run's frame rate is not a positive number"),
        ("a frame rate without end", [dict(run, fps=float("inf"))], "a run's frame rate is not a positive number"),
        ("a frame rate of nothing", [dict(run, fps=0.0)], "a run's frame rate is not a positive number"),
        ("memory that is not a number", [dict(run, peak_memory_mib=float("nan"))], "a run's GPU memory is not a number"),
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
    expect("within a noisy head's floor", reference_run.compare(base, results([86.0, 91.0, 96.0])), [])
    # Each quantity has its own floor: noise in the frame rate allows no more memory, and the other way round.
    expect("more memory beside a noisy frame rate", len(reference_run.compare(noisy, results([100.0, 100.0, 100.0], memory=5101))), 1)
    uneven = results([100.0, 100.0, 100.0], memory=[4750, 5000, 5250])
    expect("at a base's noisy memory", reference_run.compare(uneven, results([100.0, 100.0, 100.0], memory=5500)), [])
    expect("beyond a base's noisy memory", len(reference_run.compare(uneven, results([100.0, 100.0, 100.0], memory=5501))), 1)
    expect("slower beside noisy memory", len(reference_run.compare(uneven, results([97.9, 97.9, 97.9], memory=5000))), 1)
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

        # The whole of it, on a command that prints two progress records a little apart.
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
            expect(f"measuring the {name}", run.returncode, 0)
        measured = json.loads((scratch / "base.json").read_text())
        expect("two runs measured", [run["run"] for run in measured["runs"]], [1, 2])
        # The command names the process that started it, as the applications require of
        # HSTREAM_UI_PARENT_PID, and reads nothing.
        for number in (1, 2):
            mark = (scratch / f"mark-{number}").read_text()
            starter = mark.partition(" of ")[2].partition(",")[0]
            expect(f"run {number}'s number, the starting process and an empty input", mark, f"run {number} of {starter}, parent {starter}, input ''")
        expect("each run's output kept", (scratch / "base-1.log").read_text().count("HSTREAM_PROGRESS"), 2)
        for run in measured["runs"]:
            expect("a second of video", run["video_seconds"], 1.0)
            # How long the records were apart is the machine's business. What is made of it is not:
            # speed is video over wall, and frame rate that times the recording's 60.
            if not (run["wall_seconds"] > 0 and abs(run["speed"] * run["wall_seconds"] - 1.0) <= 0.02):
                failures.append(f"the speed of a made-up run: {run}")
            if not abs(run["fps"] - 60 / run["wall_seconds"]) <= 0.02 * run["fps"]:
                failures.append(f"the frame rate of a made-up run: {run}")
            if not run["memory_readings"] >= 1 or run["memory_readings_failed"]:
                failures.append(f"the memory readings of a made-up run: {run}")
        if not abs(measured["result"]["fps"] - sum(run["fps"] for run in measured["runs"]) / 2) < 1e-6:
            failures.append(f"the result written is not the two runs' median: {measured}")
        expect("memory less the reading before", measured["result"]["peak_memory_mib"], 0)

        def compared(base, head):
            done = subprocess.run([sys.executable, str(SCRIPT), "compare", str(scratch / base), str(scratch / head)], capture_output=True, text=True)
            return done.returncode, done.stdout.strip().splitlines()

        expect("a result compared with itself", compared("base.json", "base.json"), (0, ["within the budget"]))
        (scratch / "good.json").write_text(json.dumps(results([100.0, 100.0, 100.0])))
        (scratch / "worse.json").write_text(json.dumps(results([90.0, 90.0, 90.0], memory=6000)))
        status, reasons = compared("good.json", "worse.json")
        expect("a slower and larger head", (status, len(reasons)), (1, 2))

        # Memory from nvidia-smi: MiB as it prints them, asked of the GPU that was named.
        (scratch / "bin").mkdir()
        (scratch / "bin" / "nvidia-smi").write_text(NVIDIA_SMI)
        (scratch / "bin" / "nvidia-smi").chmod(0o755)
        nvidia = ["--runs", "1", "--source-fps", "60", "--sample-seconds", "0.05", "--nvidia-gpu", "7", "--", sys.executable, "-c", TWO_RECORDS]
        for name, later, status, wanted in (
            ("memory that rose by 300 MiB", "400\n", 0, {"exit": 0, "memory_before_mib": 100, "peak_memory_mib": 300, "memory_readings_failed": 0}),
            ("a reading that printed nothing", "", 1, {"exit": 0, "memory_before_mib": 100, "peak_memory_mib": 0}),
            ("a reading that is not a number", "N/A\n", 1, {"exit": 0, "memory_before_mib": 100, "peak_memory_mib": 0}),
        ):
            (scratch / "counter").unlink(missing_ok=True)
            environment = dict(os.environ, PATH=f"{scratch}/bin:{os.environ['PATH']}", COUNTER=str(scratch / "counter"), ASKED=str(scratch / "asked"), LATER=later)
            run = measure(*nvidia, env=environment)
            first, summary = (json.loads(line) for line in run.stdout.splitlines()[:2])
            expect(name, (run.returncode, {key: first[key] for key in wanted}), (status, wanted))
            if status:
                expect(f"{name}: why there is no result", (summary, first["memory_readings_failed"] >= 1), ({"error": "a GPU memory reading failed"}, True))
        expect("what nvidia-smi is asked", (scratch / "asked").read_text().split(), ["--id=7", "--query-gpu=memory.used", "--format=csv,noheader,nounits"])

        # The command's environment: the caller's, less what would make the run depend on the caller, and what --env sets.
        told = "import json, os; json.dump({name: value for name, value in os.environ.items() if name.startswith(('HSTREAM_', 'HM_', 'GST_', 'KEPT')) or name == 'LD_LIBRARY_PATH'}, open(os.environ['KEPT_AT'], 'w'));"
        caller = dict(os.environ, HSTREAM_UI_PREVIEW_OVERLAYS="players", HM_CONFIG_ROOT="/elsewhere", GST_DEBUG="9", LD_LIBRARY_PATH="/elsewhere", KEPT_AT=str(scratch / "environment"))
        measure("--runs", "1", *constant, "--env", "HM_GAME_DIR=/games", "--env", "HSTREAM_UI_PARENT_PID={pid}", "--", sys.executable, "-c", told + TWO_RECORDS, env=caller)
        seen = json.loads((scratch / "environment").read_text())
        expect("the variables the command is given", sorted(seen), ["HM_GAME_DIR", "HSTREAM_UI_PARENT_PID", "KEPT_AT"])
        expect("the games it is told of", seen["HM_GAME_DIR"], "/games")

        # A command that fails after printing its records fails the measurement, and its status is recorded.
        failing = measure("--runs", "1", *constant, "--", sys.executable, "-c", TWO_RECORDS + "sys.exit(3)")
        first, summary = (json.loads(line) for line in failing.stdout.splitlines()[:2])
        expect("a command that fails", (failing.returncode, first["exit"], "fps" in first, summary), (1, 3, True, {"error": "a run failed"}))
        # Output that is not text does not stop the measuring.
        noisy_output = "import os; os.write(1, b'\\xff\\xfe not text\\n');" + TWO_RECORDS
        garbled = measure("--runs", "1", *constant, "--log-prefix", f"{scratch}/garbled-", "--", sys.executable, "-c", noisy_output)
        expect("a command whose output is not all text", (garbled.returncode, (scratch / "garbled-1.log").read_text().count("HSTREAM_PROGRESS")), (0, 2))
        # A measurement that is cut short leaves neither the command nor the memory readings running.
        cut_short = argparse.Namespace(
            command=[sys.executable, "-c", "import os, time; print(os.getpid(), flush=True); time.sleep(600)"],
            env=[],
            vram_file=str(scratch / "memory"),
            nvidia_gpu=None,
            log_prefix=None,
            sample_seconds=0.05,
            source_fps=60.0,
        )
        started = []

        def interrupted(lines, clock=None):
            started.append(int(next(iter(lines))))
            raise KeyboardInterrupt

        measuring, reference_run.interval = reference_run.interval, interrupted
        try:
            reference_run.run_once(cut_short, 1)
            failures.append("a measurement that was interrupted returned a result")
        except KeyboardInterrupt:
            pass
        finally:
            reference_run.interval = measuring
        try:
            os.kill(started[0], 0)
            failures.append("the command of an interrupted measurement is still running")
        except ProcessLookupError:
            pass
        expect("the threads left by an interrupted measurement", [thread.name for thread in threading.enumerate() if thread is not threading.main_thread()], [])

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
