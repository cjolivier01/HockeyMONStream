#!/usr/bin/env python3
"""The reference run's arithmetic and its budget, on made-up runs: no GPU and no pipeline.

Also what the two files beside the script must stay: a list of inputs that
`sha256sum -c` can read from the game's directory, and a user configuration
with no values in it.
"""

import json
import pathlib
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import reference_run  # noqa: E402

SCRIPT = pathlib.Path(__file__).with_name("reference_run.py")
INPUTS = pathlib.Path(__file__).with_name("reference_run_inputs.sha256")
USER_CONFIGURATION = pathlib.Path(__file__).with_name("reference_run_user_config.yaml")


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


def results(rates, memory=5000):
    """Runs at `rates`, each using `memory`, or the amounts listed in it."""
    amounts = memory if isinstance(memory, list) else [memory] * len(rates)
    runs = [{"run": index + 1, "exit": 0, "fps": rate, "peak_memory_mib": amount} for index, (rate, amount) in enumerate(zip(rates, amounts))]
    return {"runs": runs, "result": reference_run.summarise(runs)}


def main():
    failures = []

    def expect(name, found, wanted):
        if found != wanted:
            failures.append(f"{name}: {found!r}, not {wanted!r}")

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
    readings, failed, values = [], [0], iter([100, 300, 200])
    reference_run.watch(lambda: next(values), Stops(2), 1.0, readings, failed)
    expect("a reading at once and one after each wait", (readings, failed), ([100, 300, 200], [0]))
    readings, failed, values = [], [0], iter([100, OSError("gone"), 200])

    def read():
        value = next(values)
        if isinstance(value, Exception):
            raise value
        return value

    reference_run.watch(read, Stops(2), 1.0, readings, failed)
    expect("a reading that cannot be taken", (readings, failed), ([100, 200], [1]))

    # The result is the median, and each noise floor the range over the median.
    measured = reference_run.summarise([{"exit": 0, "fps": rate, "peak_memory_mib": memory} for rate, memory in ((5.263, 5551), (5.236, 5540), (5.253, 5560))])
    expect(
        "the median of three runs",
        measured,
        {"fps": 5.253, "noise_floor": round(0.027 / 5.253, 5), "peak_memory_mib": 5551, "memory_noise_floor": round(20 / 5551, 5)},
    )
    expect("a run that failed", reference_run.summarise([{"exit": 0, "fps": 5.0, "peak_memory_mib": 1}, {"exit": 1, "fps": 5.0, "peak_memory_mib": 1}]), {"error": "a run failed"})
    expect("a run without an interval", reference_run.summarise([{"exit": 0, "peak_memory_mib": 1}]), {"error": "a run printed fewer than two progress records"})
    expect(
        "a run with a memory reading that failed",
        reference_run.summarise([{"exit": 0, "fps": 5.0, "peak_memory_mib": 1, "memory_readings_failed": 1}]),
        {"error": "a GPU memory reading failed"},
    )
    expect("runs that used no memory", reference_run.summarise([{"exit": 0, "fps": 5.0, "peak_memory_mib": 0}])["memory_noise_floor"], 0.0)

    # The budget: the larger of 2% and the two noise floors, for frame rate and for memory apart.
    base = results([100.0, 100.0, 100.0])
    expect("the same result", reference_run.compare(base, results([100.0, 100.0, 100.0])), [])
    expect("faster, with less memory", reference_run.compare(base, results([120.0, 120.0, 120.0], memory=4000)), [])
    expect("2% slower", reference_run.compare(base, results([98.0, 98.0, 98.0])), [])
    expect("more than 2% slower", len(reference_run.compare(base, results([97.9, 97.9, 97.9]))), 1)
    expect("2% more memory", reference_run.compare(base, results([100.0, 100.0, 100.0], memory=5100)), [])
    expect("more than 2% more memory", len(reference_run.compare(base, results([100.0, 100.0, 100.0], memory=5101))), 1)
    expect("slower and larger", len(reference_run.compare(base, results([90.0, 90.0, 90.0], memory=6000))), 2)
    # A noisy base widens the budget to its noise floor: 95, 100, 105 is 10%.
    noisy = results([95.0, 100.0, 105.0])
    expect("within a noisy base's floor", reference_run.compare(noisy, results([91.0, 91.0, 91.0])), [])
    expect("beyond a noisy base's floor", len(reference_run.compare(noisy, results([89.0, 89.0, 89.0]))), 1)
    expect("within a noisy head's floor", reference_run.compare(base, results([86.0, 91.0, 96.0])), [])
    # Each quantity has its own floor: noise in the frame rate allows no more memory, and the other way round.
    expect("more memory beside a noisy frame rate", len(reference_run.compare(noisy, results([100.0, 100.0, 100.0], memory=5101))), 1)
    uneven = results([100.0, 100.0, 100.0], memory=[4750, 5000, 5250])
    expect("within a base's noisy memory", reference_run.compare(uneven, results([100.0, 100.0, 100.0], memory=5500)), [])
    expect("beyond a base's noisy memory", len(reference_run.compare(uneven, results([100.0, 100.0, 100.0], memory=5501))), 1)
    expect("slower beside noisy memory", len(reference_run.compare(uneven, results([97.9, 97.9, 97.9], memory=5000))), 1)
    failed = {"runs": [], "result": {"error": "a run failed"}}
    expect("a base without a result", len(reference_run.compare(failed, base)), 1)
    expect("a head without a result", len(reference_run.compare(base, failed)), 1)

    # The whole of it, on a command that prints two progress records a little apart.
    with tempfile.TemporaryDirectory() as scratch:
        scratch = pathlib.Path(scratch)
        (scratch / "memory").write_text("1048576000\n")
        command = (
            "import os, sys, time;"
            "print('HSTREAM_PROGRESS processed_ns=0', flush=True); time.sleep(0.2);"
            "print('HSTREAM_PROGRESS processed_ns=1000000000', flush=True);"
            "open(os.environ['MARK'], 'w').write(f'{sys.argv[1]}, parent {os.getppid()}, input {sys.stdin.read()!r}')"
        )
        for name in ("base", "head"):
            run = subprocess.run(
                [sys.executable, str(SCRIPT), "measure", "--runs", "2", "--source-fps", "60", "--sample-seconds", "0.05", "--vram-file", str(scratch / "memory")]
                + ["--env", f"MARK={scratch}/mark-{{run}}", "--log-prefix", f"{scratch}/{name}-", "--output", str(scratch / f"{name}.json")]
                + ["--", sys.executable, "-c", command, "run {run} of {pid}"],
                input="not for the command",
                capture_output=True,
                text=True,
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
        expect("a second of video", measured["runs"][0]["video_seconds"], 1.0)
        # How long the two records were apart is the machine's business; the arithmetic is checked above.
        if not measured["result"]["fps"] > 0:
            failures.append(f"the frame rate of a made-up run: {measured['result']['fps']}")
        expect("memory less the reading before", measured["result"]["peak_memory_mib"], 0)
        if not measured["runs"][0]["memory_readings"] >= 1 or measured["runs"][0]["memory_readings_failed"]:
            failures.append(f"the memory readings of a made-up run: {measured['runs'][0]}")
        compared = subprocess.run([sys.executable, str(SCRIPT), "compare", str(scratch / "base.json"), str(scratch / "base.json")], capture_output=True, text=True)
        expect("a result compared with itself", (compared.returncode, compared.stdout.strip()), (0, "within the budget"))
        (scratch / "good.json").write_text(json.dumps(results([100.0, 100.0, 100.0])))
        (scratch / "worse.json").write_text(json.dumps(results([90.0, 90.0, 90.0], memory=6000)))
        compared = subprocess.run([sys.executable, str(SCRIPT), "compare", str(scratch / "good.json"), str(scratch / "worse.json")], capture_output=True, text=True)
        expect("a slower and larger head", (compared.returncode, len(compared.stdout.splitlines())), (1, 2))
        failing = subprocess.run(
            [sys.executable, str(SCRIPT), "measure", "--runs", "1", "--source-fps", "60", "--vram-file", str(scratch / "memory"), "--", sys.executable, "-c", "raise SystemExit(3)"],
            capture_output=True,
            text=True,
        )
        expect("a command that fails", failing.returncode, 1)
        for name, extra in (("no command", []), ("a variable without a value", ["--env", "NAME", "--", "true"]), ("no time between readings", ["--sample-seconds", "0", "--", "true"])):
            refused = subprocess.run(
                [sys.executable, str(SCRIPT), "measure", "--source-fps", "60", "--vram-file", str(scratch / "memory")] + extra, capture_output=True, text=True
            )
            expect(name, refused.returncode, 2)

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
