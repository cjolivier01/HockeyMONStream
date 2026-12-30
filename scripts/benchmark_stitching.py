#!/usr/bin/env python3
"""Measure the current stitching build on a private copy of a calibrated recording."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import csv
import ctypes
from dataclasses import dataclass
from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import re
import selectors
import shlex
import shutil
import signal
import statistics
import struct
import subprocess
import sys
import threading
import time

import yaml
from rich import box
from rich.console import Console as RichConsole, Group
from rich.live import Live
from rich.panel import Panel
from rich.progress import BarColumn, Progress, TextColumn
from rich.table import Table
from rich.text import Text

import benchmark_pipeline as pipeline

REPO = Path(__file__).resolve().parents[1]
MODES = ("laplacian", "alpha", "gpu-hard-seam")
# hstream calibrates and stitches two cameras. hm-cupano has a stitcher written for that
# count, and one for two to eight that blends with its cudaBlendN kernels ("BlendN"). Every
# seam is measured on both. A count with no stitcher of its own would be measured on the
# second alone.
CAMERAS = 2
DEDICATED_STITCHERS = {2: "CudaStitchPano"}
N_CAMERA_STITCHER = "CudaStitchPanoN"
# What a runtime prints when it builds its stitcher: the hm-cupano class, which it reads from
# the stitcher object, and the camera count, which both stitcher stages write as two.
STITCHER = re.compile(r"^HSTREAM_STITCHER class=(\S+) cameras=(\d+)$", re.M)
PERF = re.compile(r"([0-9]+(?:\.[0-9]+)?)\s+\(([0-9]+(?:\.[0-9]+)?)\)")
# The native decode benchmark's records for a camera, which the source baseline of a streaming suite by the
# shared application on AMD is read by (benchmark_decode.py draws the same lines): its playlist, its
# progress, its result, and the summary.
DECODE_PLAYLIST = re.compile(r"Camera (.+?): (\d+) chapter\(s\), starting at .+")
DECODE_PROGRESS = re.compile(r"Camera (.+?): decoded (\d+) frames, (\S+) FPS( \(warmup\))?")
DECODE_RESULT = re.compile(r"^Camera (.+?): (\d+) frames in (\S+) s, (\S+) FPS$", re.M)
DECODE_HEADLINE = re.compile(r"^Simultaneous decode: \S+ FPS \(slowest camera: .+\)$", re.M)
DECODE_TIMING = re.compile(r"Timing: .+")
STATE_PATTERNS = (
    "config.yaml", "*.pto", "mapping_*.tif", "seam_file.png", "stitching_*",
    "left.png", "right.png", "panorama.tif", "s.png", "rink_mask*.png",
)
# The generation receipt rebinds inode/ctime identities after a private copy.
# Compare the actual maps, seam and canvas provenance instead of that receipt.
CALIBRATION_PATTERNS = ("mapping_*.tif", "seam_file.png", "stitching_canvas_provenance")
CANCEL_SIGNAL = None
TELEMETRY_INTERVAL_SECONDS = 2
# The runner ends each run by the wall clock. The runtimes still count against
# a video duration, so they are given one no recording reaches.
NATIVE_TIME_LIMIT_SECONDS = 24 * 3600
# A runtime asked to finish drains its graph and exits within a couple of seconds.
FINISH_SECONDS = 30
# The first quarter of every run is warmup and is not counted, whatever --seconds is.
WARMUP_FRACTION = 0.25
# A sample is stamped when the runner reads its line, a little after the runtime printed
# it. Two stamps that should be a whole number of intervals apart can differ by this much.
STAMP_SLACK_SECONDS = 0.1


class Cancelled(RuntimeError):
    def __init__(self, number):
        self.number = number
        super().__init__(f"Benchmark cancelled by {signal.Signals(number).name}")


def check_cancelled():
    if CANCEL_SIGNAL is not None:
        raise Cancelled(CANCEL_SIGNAL)


@contextmanager
def cancellation_handlers():
    # Defer the exception until the child Popen object is assigned. Raising
    # from the handler itself could strand a just-spawned detached process.
    global CANCEL_SIGNAL
    CANCEL_SIGNAL = None

    def requested(number, _frame):
        global CANCEL_SIGNAL
        CANCEL_SIGNAL = number

    # A hangup the caller already ignores stays ignored: a suite under nohup outlives its terminal.
    previous = {number: signal.signal(number, requested) for number in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP)
                if number != signal.SIGHUP or signal.getsignal(number) is not signal.SIG_IGN}
    try:
        yield
    finally:
        for number, handler in previous.items():
            signal.signal(number, handler)


def duration(seconds):
    minutes, seconds = divmod(int(seconds), 60)
    hours, minutes = divmod(minutes, 60)
    return f"{hours}:{minutes:02}:{seconds:02}" if hours else f"{minutes}:{seconds:02}"


def timing(args):
    """What a run is, for the header."""
    count = "1 repetition" if args.repetitions == 1 else f"{args.repetitions} repetitions"
    return (f"{count} · each run {args.seconds:g} s from its first frame, "
            f"the first quarter ({args.warmup:g} s) warmup")


def run_sentence(args):
    """What a run is and what of it is counted, for the report."""
    return (f"Each run lasts {args.seconds:g} wall seconds from its first FPS sample with frames, however much video "
            f"that is. Its first quarter ({args.warmup:g} s) is warmup: a sample is counted when the interval it "
            "reports began after it. A recording that ends inside the run ends it early, and that run's last sample "
            "is left out.")


def stages(backend, case=None, stitching_only=False):
    """The GPU stages of a case, or of the suite as a whole."""
    decode = pipeline.stage("DEC", backend, count=2)
    if case is not None and case.mode == "decode":
        return [decode, pipeline.stage("STITCH", backend, role="off")]
    source = pipeline.stage("REPEAT", backend, "one GPU pair") if stitching_only else decode
    return [source, pipeline.stage("STITCH", backend, case.title if case else "", role="measured")]


class Console:
    def __init__(self, stream=None):
        self.stream = stream if stream is not None else sys.stdout
        self.color = self.stream.isatty() and "NO_COLOR" not in os.environ and os.environ.get("TERM") != "dumb"
        self.console = RichConsole(file=self.stream, force_terminal=self.color, force_jupyter=False,
                                   color_system="auto" if self.color else None, no_color=not self.color,
                                   markup=False, highlight=False, width=None if self.color else 110)
        self.round = self.mode = self.live = self.current = None
        self.first_frame = self.first_frame_at = None
        self.rows = {}
        self.stitching_only = False
        self.completed = self.total = self.seconds = self.warmup = 0
        self.suite_started = time.monotonic()
        self.last_refresh = 0

    def write(self, text="", color=None):
        styles = {"1;36": "bold cyan", "1": "bold", "32": "green", "1;32": "bold green",
                  "33": "yellow", "1;31": "bold red"}
        self.console.print(Text(text, style=styles.get(color, "")))

    @property
    def encoding(self):
        return getattr(self.stream, "encoding", None) or "utf-8"

    def panel(self, title, stage_list, sink, *parts):
        """The live panel: the run's pipeline above `parts`.

        The pipeline is drawn as boxes where the terminal has the rows for them, and
        on one line where the panel would otherwise not fit and Rich would cut it.
        """
        def build(drawing):
            return Panel(Group(drawing, *parts), title=Text(title, style="bold cyan"), border_style="cyan",
                         subtitle="Ctrl+C stops the active run and saves diagnostics")

        full = build(pipeline.diagram(stage_list, sink, self.console.width - 4, self.encoding))
        if len(self.console.render_lines(full)) < self.console.height:
            return full
        return build(pipeline.line(stage_list, sink, self.encoding))

    @contextmanager
    def watch(self, args):
        self.stitching_only = getattr(args, "stitching_only", False)
        self.rows = {case.name: {"case": case, "done": 0, "fps": None, "status": "queued"}
                     for case in cases(self.stitching_only)}
        self.total = len(self.rows) * args.repetitions
        self.completed, self.repetitions = 0, args.repetitions
        self.seconds, self.warmup = args.seconds, args.warmup
        self.backend = getattr(args, "gpu_type", "nvidia")
        self.suite_started = time.monotonic()
        title = "Stitching only" if self.stitching_only else "Stitching benchmark"
        self.title = f"{title} · {args.game_id} · {platform.node()}"
        self.write(f"\n{self.title}", "1;36")
        self.write(f"GPU: {getattr(args, 'gpu_name', 'unavailable')}. "
                   f"Calibrated overlap: {format_overlap(getattr(args, 'overlap', None))}.")
        self.write(timing(args))
        drawing = stages(self.backend, stitching_only=self.stitching_only)
        label = "Timed pipeline: " if self.stitching_only else "Pipeline: "
        self.console.print(Text(label) + pipeline.line(drawing, encoding=self.encoding), soft_wrap=True)
        self.write("          Decode and conversion run once before timing." if self.stitching_only else
                   f"          {pipeline.LEGEND}.")
        # Manual refresh stays on the reader thread and is capped at 2 Hz. No
        # rendering thread competes with the workload or survives cancellation.
        if self.color:
            self.live = Live(self.render(), console=self.console, auto_refresh=False, transient=True)
            self.live.start(refresh=True)
        try:
            yield
        finally:
            if self.live:
                self.live.stop()
                self.live = None
            self.write(f"\nCompleted {self.completed}/{self.total} runs in {duration(time.monotonic() - self.suite_started)}")

    def case(self, case, repetition, repetitions):
        self.current = case
        self.case_started = time.monotonic()
        self.first_frame = self.first_frame_at = self.rate = None
        self.phase = "Starting / loading calibration"
        self.telemetry = None
        if case.name in self.rows:
            self.rows[case.name]["status"] = "running"
        if repetition != self.round:
            if not self.live:
                self.write(f"\nRound {repetition} of {repetitions}", "1;36")
            self.round, self.mode = repetition, None
        if case.mode != self.mode:
            if not self.live:
                self.write(f"  {mode_title(case.mode)}", "1")
            self.mode = case.mode
        if not self.live:
            self.write("    Measuring source/decode baseline..." if case.mode == "decode" else
                       f"    Measuring {stitcher_title(case.blend_n)}...")
        self.tick(force=True)

    def sample(self, fps, line, elapsed):
        self.rate = min(fps)
        if self.first_frame is None and all(value > 0 for value in fps):
            self.first_frame, self.first_frame_at = elapsed, time.monotonic()
        if self.first_frame is not None:
            remaining = max(0, self.warmup - (elapsed - self.first_frame))
            self.phase = f"Warmup · {remaining:.0f}s left" if remaining else "Measuring steady throughput"
        if not self.rate:
            self.phase = "Waiting for frames" if self.first_frame is None else "No frames in latest sample"

    def run_task(self, progress):
        """The run's own bar: its seconds since the first frame, of the seconds it gets."""
        if self.first_frame_at is None or not self.seconds:
            progress.add_task("Run", total=None, detail="starting")
            return
        ran = min(self.seconds, time.monotonic() - self.first_frame_at)
        progress.add_task("Run", total=self.seconds, completed=ran, detail=f"{ran:.0f}/{self.seconds:g} s")

    def tick(self, force=False):
        now = time.monotonic()
        if self.live and (force or now - self.last_refresh >= 0.5):
            self.live.update(self.render(), refresh=True)
            self.last_refresh = now

    def finish(self, result):
        row = self.rows.get(result["case"])
        if row is not None:
            row["status"] = "done" if result["valid"] else "failed"
            if result["valid"]:
                row["done"] += 1
                row["fps"] = result["fps"]
                self.completed += 1
        self.current = None
        self.tick(force=True)
        label = case_title(result["mode"], result["blend_n"])
        detail = f"{result['fps']:.2f} FPS" if result["valid"] else result.get("error", "failed")
        self.write(f"  {'✓' if result['valid'] else '✗'} Round {result['repetition']} · {label}: "
                   f"{detail} · {duration(result['wall_seconds'])}", "32" if result["valid"] else "1;31")

    def cell(self, case):
        """A case's last rate and its runs so far, in the colour of its state."""
        row = self.rows[case.name]
        state = row["status"]
        style = {"running": "bold cyan", "done": "green", "failed": "bold red", "queued": "dim"}[state]
        runs = f"{row['done']}/{self.repetitions}" + (f" {state}" if state in ("running", "failed") else "")
        return Text(f"{row['fps']:.2f}" if row["fps"] is not None else "—", style=style), Text(runs, style=style)

    def render(self):
        progress = Progress(TextColumn("{task.description}"), BarColumn(bar_width=None),
                            TextColumn("{task.fields[detail]}"), console=self.console, expand=True)
        progress.add_task("Suite", total=self.total, completed=self.completed,
                          detail=f"{self.completed}/{self.total} runs · {duration(time.monotonic() - self.suite_started)}")
        status = Text("Preparing next run", style="dim")
        if self.current:
            status = Text(f"Round {self.round}/{self.repetitions} · {self.current.title}\n", style="bold cyan")
            status.append(self.phase, style="yellow")
            rate = f" · {self.rate:.2f} FPS" if self.rate is not None else ""
            status.append(f"{rate} · elapsed {duration(time.monotonic() - self.case_started)}", style="")
            self.run_task(progress)
        telemetry = getattr(self, "telemetry", None)
        if telemetry:
            meters = telemetry.meters()
            if meters:
                status.append("\n")
                status.append(meters, style="dim")
        # A row per seam, with the stitchers side by side. The source baseline runs no stitcher
        # and has a line of its own.
        baseline = Text("  " + mode_title("decode"))
        table = Table(box=box.SIMPLE, expand=True, padding=(0, 1))
        table.add_column("Seam")
        for blend_n in stitchers():
            table.add_column(f"{stitcher_title(blend_n)} FPS", justify="right")
            table.add_column("Runs")
        if self.rows:
            if "decode" in self.rows:
                rate, runs = self.cell(Case("decode"))
                baseline = Text.assemble(baseline, " · ", rate, " FPS · " if rate.plain != "—" else " · ", runs)
            for mode in MODES:
                table.add_row(mode_title(mode),
                              *(text for blend_n in stitchers() for text in self.cell(Case(mode, blend_n))))
        # What the GPU is doing in this run: the stitcher's box is coloured as the stage
        # under test, and dimmed and marked off while the source baseline runs without it.
        drawing = stages(getattr(self, "backend", "nvidia"), self.current, self.stitching_only)
        if self.stitching_only:
            return self.panel("Stitching only", drawing, "discard", status, progress, table)
        return self.panel("Stitching Calibration", drawing, "discard", status, progress, baseline, table)

    def summary(self, summary, report):
        def rate(case):
            row = summary.get(case.name)
            return f"{row['fps']:.2f}" if row else "—"

        # A row per seam: each stitcher's rate, and the N-camera stitcher against the dedicated one.
        compared = len(stitchers()) == 2
        table = Table(title="Stitching results · mean FPS", box=box.ROUNDED, header_style="bold cyan")
        table.add_column("Seam")
        for blend_n in stitchers():
            table.add_column(stitcher_title(blend_n), justify="right")
        if compared:
            table.add_column(COMPARISON, justify="right")
        for mode in MODES:
            cells = [rate(Case(mode, blend_n)) for blend_n in stitchers()]
            if compared:
                value = change(summary.get(Case(mode, True).name), summary.get(Case(mode).name))
                cells.append(Text(f"{value:+.1f}%", style="green" if value >= 0 else "yellow")
                             if value is not None else Text("—"))
            table.add_row(mode_title(mode), *cells)
        self.console.print(table)
        if "decode" in summary:
            busy = gpu_load(summary["decode"])
            self.write(f"Source/decode baseline: {summary['decode']['fps']:.2f} FPS per camera" +
                       (f" · GPU busy {busy}" if busy != "—" else ""), "1;32")
        # Cases at one rate, as those that decoding limits, are told apart by how busy they kept the GPU.
        evidence = Table(title="GPU load" if self.stitching_only else "GPU load and bottleneck evidence",
                         box=box.SIMPLE, header_style="bold cyan")
        evidence.add_column("Seam", no_wrap=True)
        evidence.add_column("Stitcher", no_wrap=True)
        evidence.add_column("GPU busy", no_wrap=True, justify="right")
        evidence.add_column("Run range", no_wrap=True, justify="right")
        if not self.stitching_only:
            evidence.add_column("Evidence", style="yellow")
        for case in cases(stitching_only=True):
            row = summary.get(case.name)
            if row:
                evidence.add_row(mode_title(case.mode), stitcher_title(case.blend_n), gpu_load(row),
                                 gpu_load_range(row), *([] if self.stitching_only else [row["bottleneck"]]))
        self.console.print(evidence)
        self.write(f"Report: {report}", "1;36")


def mode_title(mode):
    return {"laplacian": "Laplacian", "alpha": "Alpha", "gpu-hard-seam": "Hard seam", "decode": "Source baseline"}[mode]


def stitchers():
    """Whether each stitcher a seam is measured on is the N-camera one: the dedicated one first, where there is one."""
    return ([False] if CAMERAS in DEDICATED_STITCHERS else []) + [True]


def stitcher_title(blend_n):
    return "BlendN" if blend_n else f"{CAMERAS}-camera"


# The N-camera stitcher's rate against the dedicated one's, for the same seam.
COMPARISON = f"{stitcher_title(True)} vs {stitcher_title(False)}"


def case_title(mode, blend_n):
    """`Alpha · BlendN`. The source baseline runs no stitcher and has only its name."""
    if mode == "decode":
        return mode_title(mode)
    return f"{mode_title(mode)} · {stitcher_title(blend_n)}"


def change(row, reference):
    """How much faster `row` was than `reference`, in percent, where both were measured."""
    return 100 * (row["fps"] / reference["fps"] - 1) if row and reference and reference["fps"] else None


def gpu_load(row):
    """How busy a case kept the GPU: `49.3%`, with `· SM 27.6%` where the GPU has an SM occupancy
    counter, or a dash where no counter was read.

    Two cases at one rate differ in this, as two that decoding limits do: the lower figure is
    the cheaper stitcher.
    """
    hardware = (row or {}).get("hardware", {})
    if "gpu_percent" not in hardware:
        return "—"
    occupancy = hardware.get("sm_occupancy_percent")
    return f"{hardware['gpu_percent']:.1f}%" + (f" · SM {occupancy:.1f}%" if occupancy is not None else "")


def gpu_load_range(row):
    """The lowest and highest GPU busy among a case's runs, as its rate's run range: `45.1–96.7`, or a dash.

    A range much wider than another case's is a run during which something else used the GPU.
    """
    span = (row or {}).get("gpu_busy_range")
    return f"{span[0]:.1f}–{span[1]:.1f}" if span else "—"


CONSOLE = Console()


@dataclass(frozen=True)
class Case:
    mode: str
    # hm-cupano's N-camera stitcher, in place of the one written for this camera count.
    blend_n: bool = False

    @property
    def name(self):
        """The key of the case's results and of its run directories. The dedicated stitcher keeps the seam's name."""
        return f"{self.mode}-blend-n" if self.blend_n else self.mode

    @property
    def title(self):
        return case_title(self.mode, self.blend_n)

    @property
    def stitcher(self):
        """The hm-cupano class a run of this case builds. The source baseline builds none."""
        if self.mode == "decode":
            return None
        return N_CAMERA_STITCHER if self.blend_n else DEDICATED_STITCHERS[CAMERAS]


def cases(stitching_only=False):
    # The stitchers of one seam run one after the other, so that the two rates compared are
    # measured close together.
    stitching = [Case(mode, blend_n) for mode in MODES for blend_n in stitchers()]
    return stitching if stitching_only else [Case("decode"), *stitching]


def digest(path):
    value = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(chunk)
    return value.hexdigest()


def format_overlap(overlap):
    return f"{overlap:.1f}% mapping-extent overlap" if overlap is not None else "unavailable"


def calibrated_overlap(state):
    """Return the overlap of the two calibrated mapping extents.

    Read only the placement headers: this keeps a benchmark setup independent
    of optional Python image packages and avoids decoding its large mapping
    images before the timed runs.
    """
    try:
        first, second = (tiff_placement(state / f"mapping_{camera:04d}.tif") for camera in range(2))
        left = max(first[0], second[0])
        top = max(first[1], second[1])
        right = min(first[0] + first[2], second[0] + second[2])
        bottom = min(first[1] + first[3], second[1] + second[3])
        overlap = max(0, right - left) * max(0, bottom - top)
        union = first[2] * first[3] + second[2] * second[3] - overlap
        return 100 * overlap / union if union else None
    except (OSError, OverflowError, ValueError):
        return None


def tiff_placement(path):
    """Read width, height and X/Y position from the first TIFF/BigTIFF IFD."""
    with path.open("rb") as stream:
        header = stream.read(16)
        if len(header) < 8 or header[:2] not in (b"II", b"MM"):
            raise ValueError("not a TIFF")
        byteorder = "little" if header[:2] == b"II" else "big"
        integer = lambda value: int.from_bytes(value, byteorder)
        magic = integer(header[2:4])
        if magic == 42:
            directory, count_size, entry_size, inline_size = integer(header[4:8]), 2, 12, 4
        elif magic == 43 and len(header) == 16 and integer(header[4:6]) == 8 and not integer(header[6:8]):
            directory, count_size, entry_size, inline_size = integer(header[8:16]), 8, 20, 8
        else:
            raise ValueError("unsupported TIFF")
        stream.seek(directory)
        count_bytes = stream.read(count_size)
        if len(count_bytes) != count_size:
            raise ValueError("truncated TIFF directory")
        count = integer(count_bytes)
        if count > 1024:
            raise ValueError("oversized TIFF directory")
        entries = stream.read(entry_size * count)
        if len(entries) != entry_size * count:
            raise ValueError("truncated TIFF directory")
        kinds = {3: (2, "integer"), 4: (4, "integer"), 5: (8, "rational"), 11: (4, "float"),
                 12: (8, "double"), 16: (8, "integer")}
        tags = {}
        for index in range(count):
            entry = entries[entry_size * index:entry_size * (index + 1)]
            tag, kind = integer(entry[:2]), integer(entry[2:4])
            values = integer(entry[4:8 if magic == 42 else 12])
            offset = 8 if magic == 42 else 12
            if tag not in (256, 257, 282, 283, 286, 287) or kind not in kinds or values != 1:
                continue
            size, encoding = kinds[kind]
            raw = entry[offset:offset + size] if size <= inline_size else b""
            if not raw:
                stream.seek(integer(entry[offset:offset + inline_size]))
                raw = stream.read(size)
            if len(raw) != size:
                raise ValueError("truncated TIFF value")
            if encoding == "integer":
                tags[tag] = integer(raw)
            elif encoding == "rational":
                denominator = integer(raw[4:])
                # BigTIFF permits an 8-byte rational inline, but libtiff may
                # also store it out-of-line. A zero inline denominator is the
                # unambiguous latter form because valid rationals cannot use it.
                if not denominator and size == inline_size:
                    stream.seek(integer(entry[offset:offset + inline_size]))
                    raw = stream.read(size)
                    denominator = integer(raw[4:]) if len(raw) == size else 0
                if not denominator:
                    raise ValueError("invalid TIFF rational")
                tags[tag] = integer(raw[:4]) / denominator
            else:
                tags[tag] = struct.unpack(("<" if byteorder == "little" else ">") +
                                          ("f" if encoding == "float" else "d"), raw)[0]
    if not all(tag in tags for tag in (256, 257, 282, 283, 286, 287)):
        raise ValueError("TIFF placement missing")
    if (not all(math.isfinite(tags[tag]) for tag in (256, 257, 282, 283, 286, 287)) or
            tags[256] <= 0 or tags[257] <= 0 or tags[282] <= 0 or tags[283] <= 0):
        raise ValueError("invalid TIFF placement")
    return (int(round(tags[286] * tags[282])), int(round(tags[287] * tags[283])),
            int(round(tags[256])), int(round(tags[257])))


def gpu_name(gpu_id):
    name = query(["nvidia-smi", f"--id={gpu_id}", "--query-gpu=name", "--format=csv,noheader"], 10)
    if name:
        return name.splitlines()[0].strip()
    if Path("/etc/nv_tegra_release").exists():
        return "NVIDIA Jetson integrated GPU"
    return f"GPU {gpu_id} (type unavailable)"


def fingerprints(directory, patterns):
    return {p.name: {"sha256": digest(p), "size": p.stat().st_size, "mtime_ns": p.stat().st_mtime_ns}
            for p in sorted({p for pattern in patterns for p in directory.glob(pattern) if p.is_file()})}


def query(command, timeout=10, env=None):
    try:
        result = subprocess.run(command, capture_output=True, text=True, timeout=timeout, env=env)
        return result.stdout.strip() if result.returncode == 0 else None
    except (OSError, subprocess.TimeoutExpired):
        return None


def gpu_type(override=None, pci=Path("/sys/bus/pci/devices"), tegra=Path("/etc/nv_tegra_release")):
    if override:
        if override not in ("amd", "nvidia"):
            raise ValueError("GPU_TYPE must be amd or nvidia")
        return override
    if tegra.exists():
        return "nvidia"
    vendors = set()
    for device in pci.glob("*"):
        try:
            if (device / "class").read_text().strip().startswith("0x03"):
                vendors.add((device / "vendor").read_text().strip())
        except OSError:
            continue
    if "0x10de" in vendors:
        return "nvidia"
    if "0x1002" in vendors:
        return "amd"
    raise ValueError("No NVIDIA or AMD GPU detected. Set GPU_TYPE=amd or GPU_TYPE=nvidia to select a build.")


def run_build_command(argv):
    process = subprocess.Popen(argv, cwd=REPO, start_new_session=True)
    try:
        while process.poll() is None:
            check_cancelled()
            time.sleep(0.1)
        check_cancelled()
        if process.returncode:
            raise subprocess.CalledProcessError(process.returncode, argv)
    finally:
        stop_group(process)


def cli_name(args):
    # The shared GStreamer graph is built separately on AMD until the launcher cutover: this is the one place
    # the cutover changes. The repeated-pair suite always runs that graph; `--shared-graph` asks for it in a
    # suite that would otherwise run the AMD launcher.
    shared = getattr(args, "stitching_only", False) or getattr(args, "shared_graph", False)
    return "hstream-cli-one" if args.gpu_type == "amd" and shared else "hstream-cli"


def add_shared_graph_option(parser):
    parser.add_argument("--shared-graph", action="store_true",
                        help="on AMD, measure the shared application (hstream-cli-one until the launcher cutover) "
                             "where the suite would run the AMD launcher; NVIDIA's program is that application")


def streams_shared_graph(args):
    """Whether a suite's streaming runs are the shared application's on AMD, as `--shared-graph` asks.

    Such a run is the application's graph, as NVIDIA's is, and says the application's lines: the FPS column,
    the pipeline's mode, the enabled stages and the stitcher's class. It is launched with the application's
    options and read as NVIDIA's runs are. The repeated-pair suite is that application's by itself.
    """
    return (args.gpu_type == "amd" and getattr(args, "shared_graph", False) and
            not getattr(args, "stitching_only", False))


def build_runtime(args, *, prepare_stitching=False, prepare_detection=False, targets=()):
    """Keep host-specific binaries and launch links out of a shared checkout."""
    key = hashlib.sha256(str(REPO).encode()).hexdigest()[:16]
    root = args.build_root.expanduser().resolve()
    runtime = root / "runtimes" / key / args.gpu_type
    runtime.mkdir(parents=True, exist_ok=True)
    flags = ["--config=opt"]
    flags += [f"--color={'yes' if CONSOLE.color else 'no'}", f"--curses={'yes' if CONSOLE.color else 'no'}"]
    if args.gpu_type == "amd":
        if prepare_stitching and not os.environ.get("HSTREAM_AMD_VA_RUNTIME"):
            # Synchronized VA readers need the same linear P010 DMA-BUF export as Program.
            make = ["make", "--no-print-directory"]
            prefix = subprocess.check_output(make + ["-s", "print-amd-gstreamer-prefix"], cwd=REPO, text=True).rstrip("\n")
            run_build_command(make + [f"AMD_GSTREAMER_PREFIX={prefix}", "private-amd-gstreamer"])
            os.environ["HSTREAM_AMD_VA_RUNTIME"] = prefix
        if prepare_detection and not os.environ.get("HSTREAM_AMD_MIGRAPHX_RUNTIME"):
            # Decoding and inferring in one process needs the private MIGraphX core
            # on the SDK release its recipe covers; elsewhere this does nothing.
            run_build_command(["make", "--no-print-directory", "private-amd-migraphx"])
        flags.append("--config=rocm")
        for variable in ("ROCM_PATH", "MIGRAPHX_PATH"):
            if os.environ.get(variable):
                flags.append(f"--repo_env={variable}={os.environ[variable]}")
    elif Path("/etc/nv_tegra_release").exists():
        flags.append("--config=jetson")
    elif platform.machine() in ("aarch64", "arm64"):
        flags.append("--config=arm64")
    else:
        flags.append("--cpu=k8")
    jobs = os.environ.get("BAZEL_JOBS", "")
    if jobs:
        flags.append(f"--jobs={jobs}")
    argv = shlex.split(args.bazel) + [f"--output_user_root={root}", "build"] + flags
    argv += [f"--symlink_prefix={runtime}/bazel-", f"//src/apps/hstream-cli:{cli_name(args)}", *targets]
    CONSOLE.write("Building the native release CLI", "1;36")
    run_build_command(argv)
    shutil.copy2(REPO / "run.sh", runtime / "run.sh")
    for name in ("configs", "scripts"):
        link = runtime / name
        if link.is_symlink() and link.resolve() == (REPO / name).resolve():
            continue
        link.symlink_to(REPO / name, target_is_directory=True)
    (runtime / "build-command.json").write_text(json.dumps(argv, indent=2) + "\n")
    return runtime / "run.sh"


def check_backend(binary, backend):
    actual = query([str(binary), "--benchmark-backend"], 30)
    if actual != backend:
        raise ValueError(f"Expected a {backend} benchmark CLI at {binary}, got {actual or 'no backend response'}")


def host_amd_device(gpu_id, pci=Path("/sys/bus/pci/devices")):
    """The host's AMD display device, as its PCI directory says it: a name for the report and the directory.

    A benchmark's launch says which card it runs on (HSTREAM_BENCHMARK_DEVICE). A streaming run of the shared
    application on AMD that is a plain stitched playback says no such record, as NVIDIA's says none, and
    its card is found on the host, as NVIDIA's is by its index. The directory is the card's own in sysfs: it
    holds the driver's busy counters. With one AMD display device on the host that device is the card, named
    by its PCI identity and address. With none, or with more than one, which of them the runtime calls
    `gpu_id` cannot be told from here: the name is the index alone and there is no directory, so no counters.
    """
    found = []
    for device in sorted(pci.glob("*")):
        try:
            if ((device / "class").read_text().strip().startswith("0x03") and
                    (device / "vendor").read_text().strip() == "0x1002"):
                found.append((device, (device / "device").read_text().strip()))
        except OSError:
            continue
    if len(found) != 1:
        return f"AMD GPU {gpu_id}", None
    device, identity = found[0]
    return f"AMD GPU {gpu_id} (1002:{identity.removeprefix('0x')} at {device.name})", device


def load_yaml(path):
    value = yaml.safe_load(path.read_text())
    if not isinstance(value, dict):
        raise ValueError(f"Expected a YAML mapping: {path}")
    return value


def source_playlists(source, config):
    videos = config.get("game", {}).get("videos", {})
    result = []
    for side in ("left", "right"):
        names = videos.get(side)
        if not isinstance(names, list) or not names:
            raise ValueError(f"Save stitching calibration first: game.videos.{side} is missing")
        playlist = []
        for name in names:
            if not isinstance(name, str):
                raise ValueError(f"Invalid {side} chapter path")
            path = Path(name)
            if path.is_absolute():
                try:
                    path = path.relative_to(source)
                except ValueError:
                    raise ValueError(f"Chapter is outside the game: {name}") from None
            if path == Path(".") or ".." in path.parts or path.parts[0] == "_hockeymon":
                raise ValueError(f"Invalid chapter path: {name}")
            if not (source / path).is_file():
                raise ValueError(f"Missing chapter: {source / path}")
            playlist.append(path)
        result.append(playlist)
    return result


def snapshot_game(source, destination):
    state = source / "_hockeymon"
    config = load_yaml(state / "config.yaml")
    playlists = source_playlists(source, config)
    for name in ("seam_file.png", "stitching_canvas_provenance", "mapping_0000_x.tif",
                 "mapping_0000_y.tif", "mapping_0001_x.tif", "mapping_0001_y.tif"):
        if not (state / name).is_file():
            raise ValueError(f"Save stitching calibration first: missing {state / name}")
    before = fingerprints(state, STATE_PATTERNS)
    target = destination / "_hockeymon"
    target.mkdir(parents=True, exist_ok=False)
    for name in before:
        check_cancelled()
        shutil.copy2(state / name, target / name)
    # This directory contains saved UI calibration inputs, not ownership records.
    if (state / "hstream-ui").is_dir():
        shutil.copytree(state / "hstream-ui", target / "hstream-ui", copy_function=shutil.copy2)
    for relative in {p for playlist in playlists for p in playlist}:
        path = destination / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.symlink_to((source / relative).resolve())
    if fingerprints(state, STATE_PATTERNS) != before:
        raise ValueError("Game calibration changed while taking the snapshot; retry after saving finishes")
    return playlists, before


def video_info(path):
    output = query(["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries",
                    "stream=codec_name,width,height,pix_fmt,r_frame_rate,avg_frame_rate:stream_side_data=side_data_type,rotation,displaymatrix",
                    "-of", "json", str(path)], 60)
    if output:
        try:
            streams = json.loads(output).get("streams", [])
            if streams:
                return dict(streams[0], metadata_probe="ffprobe")
        except json.JSONDecodeError:
            pass
    # Some Jetson FFmpeg packages select a desktop CUVID decoder even for
    # header inspection. GStreamer's discovery tool uses the installed native
    # decoder. This happens before any timed run and never invokes analytics.
    check_cancelled()
    output = query(["gst-discoverer-1.0", "-v", path.as_uri()], 60, dict(os.environ, LC_ALL="C"))
    if output:
        return discoverer_info(output)
    raise ValueError(f"Video metadata probe failed: {path}; install a working ffprobe or gst-discoverer-1.0")


def discoverer_info(text):
    match = re.search(r"^\s*video #\d+: ([^\n]+)\n(.*?)(?=^\s*(?:video|audio|unknown|container) #|\Z)", text, re.M | re.S)
    if not match:
        raise ValueError("GStreamer discovery did not report a video stream")
    caps, block = match.groups()
    values = {}
    for key, title in (("width", "Width"), ("height", "Height"), ("r_frame_rate", "Frame rate")):
        value = re.search(rf"^\s*{title}:\s*(\d+(?:/\d+)?)\s*$", block, re.M)
        if not value:
            raise ValueError(f"GStreamer discovery omitted {title}")
        values[key] = value[1] if key == "r_frame_rate" else int(value[1])
    media_type = caps.split(",", 1)[0]
    values.update(codec_name={"video/x-h265": "hevc", "video/x-h264": "h264"}.get(media_type, media_type),
                  metadata_probe="gst-discoverer-1.0", caps=caps)
    orientation = re.search(r"image orientation:\s*(\S+)", block)
    if orientation:
        angle = re.fullmatch(r"(?:flip-)?rotate-(0|90|180|270)", orientation[1])
        if not angle:
            raise ValueError(f"Unsupported video orientation: {orientation[1]}")
        values["side_data_list"] = [{"rotation": int(angle[1])}]
    return values


def display_size(fmt):
    width, height = fmt["width"], fmt["height"]
    for side in fmt.get("side_data_list", []):
        if "displaymatrix" in side:
            matrix = [int(value) for line in side["displaymatrix"].splitlines() if ":" in line
                      for value in line.split(":", 1)[1].split()]
            if len(matrix) == 9 and not matrix[2] and not matrix[5] and matrix[8] > 0:
                if not matrix[1] and not matrix[3] and matrix[0] and matrix[4]:
                    return width, height
                if not matrix[0] and not matrix[4] and matrix[1] and matrix[3]:
                    return height, width
            raise ValueError("Camera display matrix requires a non-orthogonal transform")
        if "rotation" in side:
            angle = float(side["rotation"]) % 360
            quarter = round(angle / 90)
            if not math.isclose(angle, quarter * 90, abs_tol=0.01):
                raise ValueError("Camera display matrix requires a non-orthogonal transform")
            return (height, width) if quarter % 2 else (width, height)
    return width, height


def decode_config(game, playlists, formats):
    # Keep complete playlists and native camera geometry. This diagnostic omits
    # stereo alignment trims and measures each source's independent output rate.
    sizes = [display_size(fmt) for fmt in formats]
    pipeline = {"streammux": {"width": max(size[0] for size in sizes), "height": max(size[1] for size in sizes)}}
    for index, (playlist, fmt) in enumerate(zip(playlists, formats)):
        rate = Fraction(fmt["r_frame_rate"])
        uris = [(game / path).as_uri() for path in playlist]
        pipeline[f"source{index}"] = {
            "enable": 1, "uri": uris[0], "uri-list": uris,
            # Nonzero stitch geometry makes the native configurator force RGBA
            # even with stitching disabled. Let sources negotiate native caps;
            # only the mux needs the display-oriented canvas dimensions above.
            "stitch-input-width": 0, "stitch-input-height": 0,
            "camera-fps-n": rate.numerator, "camera-fps-d": rate.denominator,
        }
    return {"pipeline": pipeline, "stitching": {"enabled": False}}


def command(args, case, overlay):
    repeat = getattr(args, "stitching_only", False)
    if args.gpu_type == "amd" and not repeat:
        result = [str(args.binary), "--benchmark-stitching", f"--game-id={args.game_id}",
                  "--enable-sinks=FAKE", f"--time-limit={NATIVE_TIME_LIMIT_SECONDS}",
                  f"--options=runtime.amd.gpu_id={args.gpu_id}",
                  f"--options=pipeline.application.perf-measurement-interval-sec={args.perf_interval}",
                  f"--options=stitching.enabled={'false' if case.mode == 'decode' else 'true'}"]
        if case.mode != "decode":
            result += [f"--options=stitching.blend_mode={case.mode}",
                       f"--options=stitching.use_cuda_pano_n={'true' if case.blend_n else 'false'}"]
        if args.start_time is not None:
            result.append(f"--start-time={args.start_time}")
        return result
    amd = args.gpu_type == "amd"
    result = [str(args.binary if amd else args.runner), f"--game-id={args.game_id}",
              "--benchmark-stitching-only" if repeat else "--stitching-calibration-only",
              "--enable-sinks=FAKE", f"--time-limit={NATIVE_TIME_LIMIT_SECONDS}"]
    if amd:
        result += ["--enable-sources=URI-MULTIPLE", f"--options=runtime.amd.gpu_id={args.gpu_id}"]
    else:
        result.append(f"--gpu-id={args.gpu_id}")
    result += ["--options=playback.realtime=false", "--options=telemetry.enabled=false",
               "--options=pipeline.hmaudio.enable=0,pipeline.hmaudio0.enable=0",
               "--options=pipeline.application.enable-perf-measurement=1,"
               f"pipeline.application.perf-measurement-interval-sec={args.perf_interval}"]
    if not amd:
        result.append("--options=pipeline.hmstitcher.show=0")
    if args.start_time is not None:
        result.append(f"--start-time={args.start_time}")
    if case.mode == "decode":
        result += [f"--settings-overlay={overlay}", "--options=stitching.enabled=false"]
    else:
        blend = "--options=stitching.blend_mode" if amd else "--stitcher-blend-mode"
        result.append(f"{blend}={case.mode}")
        if not amd:
            result.append("--options=stitching.enabled=true")
        result.append(f"--options=stitching.use_cuda_pano_n={'true' if case.blend_n else 'false'}")
    return result


def streaming_command(args, case, overlay):
    """The launch of a streaming case by the shared application on AMD (`--shared-graph`).

    A stitching case is the line `command` writes for that application's repeated-pair suite, with the stitched
    playback's stage in place of the repeat: unpaced, into the sink that discards, with no recording and no
    sound branch, the seam and the stitcher stated. The source baseline is the native decode benchmark for the
    run's seconds: each camera's decoder by itself, where NVIDIA's baseline keeps conversion and muxing; the
    application builds no graph without a stitcher on AMD.
    """
    if case.mode == "decode":
        return [str(args.binary), "--benchmark-decode", args.game_id, "--seconds=" + decode_seconds(args.seconds)]
    repeated = command(argparse.Namespace(**dict(vars(args), stitching_only=True)), case, overlay)
    return ["--stitching-calibration-only" if word == "--benchmark-stitching-only" else word for word in repeated]


def decode_seconds(seconds):
    """A run's length as the native decode benchmark reads one: written in full, without an exponent."""
    return f"{seconds:.6f}".rstrip("0").rstrip(".")


def decode_rates(text):
    """Each camera's rate in a decode benchmark's log, which has to be a complete run that built no stitcher."""
    results = DECODE_RESULT.findall(text)
    if len(results) != CAMERAS or len({name for name, _, _, _ in results}) != CAMERAS:
        raise ValueError(f"Decode benchmark did not report {CAMERAS} cameras: "
                         f"{', '.join(name for name, _, _, _ in results) or 'none'}")
    if not DECODE_HEADLINE.search(text):
        raise ValueError("Decode benchmark did not report its result")
    built = set(STITCHER.findall(text))
    if built:
        raise ValueError("Runtime built " + ", ".join(f"{name} for {count} cameras" for name, count in sorted(built)) +
                         ", not no stitcher")
    rates = [float(rate) for _, _, _, rate in results]
    if any(not math.isfinite(rate) or rate <= 0 for rate in rates):
        raise ValueError("Decode benchmark reported a camera that decoded nothing")
    return rates


def parse_perf(line):
    if "**PERF:" not in line:
        return []
    # Progress, speed and ETA fields are deliberately outside the PERF columns.
    return [float(match[0]) for match in PERF.findall(line.split("|", 1)[0])]


def perf_sample(line, elapsed, backend):
    fps = parse_perf(line)
    if not fps:
        return None
    sample = {"elapsed": elapsed, "fps": fps}
    if backend == "amd":
        timing = re.search(r"\| pairs=(\d+) interval-ns=(\d+)$", line)
        if not timing:
            raise ValueError("AMD FPS record is missing native pair count or elapsed time")
        sample.update(pairs=int(timing[1]), interval_ns=int(timing[2]))
    return sample


class RateLines:
    """A run's lines as its rates are read from them, where a record cut a rate line in two.

    The shared application writes its rate line in pieces, and a record starts on a new line. A record that
    another thread says between the line's beginning and its rates leaves `**PERF:` on a line by itself,
    then the record, or several with the empty line a record leaves, and then the rates. `whole(line)` gives
    each line as it is to be read: the rates that stand behind such a beginning as the one rate line they
    are, and every other line as it came. A beginning that no rates follow is no rate line.
    """

    def __init__(self):
        self.beginning = None

    def whole(self, line):
        if self.beginning is not None:
            if line.startswith("HSTREAM_") or not line:
                return line
            beginning, self.beginning = self.beginning, None
            if PERF.match(line):
                return beginning + line
        if line.strip() == "**PERF:":
            self.beginning = line
        return line


def first_frame(sample):
    """Whether this sample shows every camera producing frames: a run's clock starts at the first one."""
    return bool(sample["fps"]) and all(value > 0 for value in sample["fps"])


def run_end(started, seconds):
    """When a run whose first sample with frames was stamped at `started` is over.

    Its length later, plus the slack that lets the sample that ends the run be
    read and counted before the runtime is asked to finish.
    """
    return started + seconds + STAMP_SLACK_SECONDS


def steady_samples(samples, warmup, finish=None):
    """The samples a run is measured on.

    A sample reports the frames since the sample before it. It is counted when
    that earlier sample was stamped at or after the end of the warmup, `warmup`
    seconds after the first sample with frames, so that what it reports began
    after the warmup. The stamps are the runner's, so the comparison allows
    STAMP_SLACK_SECONDS. With `finish`, the end of a run the runner ended
    (`run_end`), samples stamped later are left out. A run that ends by itself
    can cut its last sample short, and that one is left out instead.
    """
    first = next((i for i, r in enumerate(samples) if first_frame(r)), None)
    if first is None:
        return []
    start = samples[first]["elapsed"] + warmup - STAMP_SLACK_SECONDS
    end = len(samples) if finish is not None else len(samples) - 1
    # Keep mid-window zeros so the validator rejects interrupted measurements.
    # Native FPS after a stall already spans that gap; averaging the zero too
    # would count the stall twice, while dropping it would hide the interruption.
    return [r for previous, r in zip(samples[first:end], samples[first + 1:end])
            if previous["elapsed"] >= start and (finish is None or r["elapsed"] <= finish)]


def measured_rates(steady, columns, interval, backend="nvidia"):
    if len(steady) < 3:
        raise ValueError("Fewer than three steady FPS samples; use more --seconds, a smaller --perf-interval "
                         "or a longer recording")
    if any(len(r["fps"]) != columns for r in steady):
        raise ValueError(f"Expected {columns} FPS columns")
    if any(not math.isfinite(v) or v <= 0 for r in steady for v in r["fps"]):
        raise ValueError("Stalled FPS window: native rates span the gap and cannot be averaged; inspect the log or increase --perf-interval")
    if backend == "amd":
        if any(r["pairs"] <= 0 or not 0 < r["interval_ns"] <= 2 * interval * 10**9 for r in steady):
            raise ValueError("Sampling gap in native AMD throughput window")
        return [sum(r["pairs"] for r in steady) * 10**9 / sum(r["interval_ns"] for r in steady)]
    if any(b["elapsed"] - a["elapsed"] > 2 * interval for a, b in zip(steady, steady[1:])):
        raise ValueError("Sampling gap in FPS window; inspect CPU/I/O contention before comparing throughput")
    return [statistics.mean(r["fps"][i] for r in steady) for i in range(columns)]


def validate_log(text, case, backend="nvidia", stitching_only=False):
    """Require the run's own account of what it ran to be the case: its stages and its stitcher."""
    validate_graph(text, case, backend, stitching_only)
    repeats = [line for line in text.splitlines() if line.startswith("HSTREAM_BATCH_REPEAT ")]
    if stitching_only:
        record = re.fullmatch(r"HSTREAM_BATCH_REPEAT inputs=1 sources=2 outputs=(\d+)",
                              repeats[0] if len(repeats) == 1 else "")
        if not record or int(record[1]) < 2:
            raise ValueError("Runtime did not repeat exactly one camera pair")
        # build_stitcher announces only the two non-Laplacian modes.
        modes = set(re.findall(r"^hmstitcher: blend mode (\S+)$", text, re.M))
        if (modes or {"laplacian"}) != {case.mode}:
            raise ValueError(f"Runtime did not confirm the requested seam: {case.mode}")
    elif repeats:
        raise ValueError("Unexpected repeated input in the streaming benchmark")
    # The stitcher is stated on every stitching launch, and the runtime says which class it
    # built. A stitching run that built the other one, or none, measured something else, and
    # so did a baseline run that built one.
    built = set(STITCHER.findall(text))
    expected = {(case.stitcher, str(CAMERAS))} if case.stitcher else set()
    if built != expected:
        def named(records):
            return ", ".join(f"{name} for {count} cameras" for name, count in sorted(records)) or "no stitcher"
        raise ValueError(f"Runtime built {named(built)}, not {named(expected)}")


def validate_graph(text, case, backend="nvidia", stitching_only=False):
    """Require the stages of `case`, and no others, in a run that completed.

    On AMD that is the benchmark's record of its seam. Either stitcher passes: a caller
    that leaves that choice to the game's saved configuration checks only this.
    """
    if backend == "amd" and not stitching_only:
        expected = f"HSTREAM_STITCH_BENCHMARK backend=amd source=va-stereo mode={case.mode} sink=discard"
        if expected not in text.splitlines() or not re.search(r"^HSTREAM_STITCH_BENCHMARK_COMPLETE frames=[1-9]\d*$", text, re.M):
            raise ValueError(f"AMD runtime did not complete the requested case: {expected}")
        return
    if "HSTREAM_PIPELINE_MODE mode=stitching-calibration-only" not in text:
        raise ValueError("Runtime did not confirm Stitching Calibration mode")
    blocks = re.findall(r"Enabled bins:\s*\n((?:  [\w-]+\n)+)", text)
    if not blocks:
        raise ValueError("Runtime did not report its enabled stages")
    expected = {"source0", "source1", "sink0"} | ({"hmstitcher"} if case.mode != "decode" else set())
    if any(set(block.split()) != expected for block in blocks):
        raise ValueError(f"Unexpected stages in benchmark graph: {blocks}")
    if "App run successful" not in text:
        raise ValueError("Runtime did not report successful completion")


def run_environment(games, config_root):
    """What every launch of a suite runs with: its private games, its configuration and its own build."""
    env = os.environ.copy()
    for name in ("HSTREAM_CLI_BIN", "GST_PLUGIN_PATH", "GST_PLUGIN_PATH_1_0", "LD_LIBRARY_PATH"):
        env.pop(name, None)
    env["HM_GAME_DIR"] = str(games)
    env["HM_CONFIG_ROOT"] = str(config_root)
    # The suite owns its runs: they read the account's preferences and never create them.
    # A first-run preferences file appearing mid-suite would read as a changed configuration.
    env["HSTREAM_JOB_MANAGED_RUNTIME"] = "1"
    return env


def exit_reason(code, text):
    """Why a runtime ended badly: its status, the signal behind it and the last thing it said."""
    number = -code if code < 0 else code - 128
    try:
        name = f" ({signal.Signals(number).name})" if number > 0 else ""
    except ValueError:
        name = ""
    reason = f"Runtime was ended by signal {number}{name}" if code < 0 else f"Runtime exited with status {code}{name}"
    said = [line.strip() for line in text.splitlines() if line.strip() and "**PERF:" not in line]
    return f"{reason}: {said[-1][:300]}" if said else reason


def release_private_copy(game):
    """Drop the claim a dead run left on the suite's private copy of the game.

    A runtime that crashes or is killed cannot release the game, and every later
    run would be refused as long as its claim stood. Nothing else uses this
    copy: the suite made it, and has retired the run's whole session by now.
    """
    (game / "_hockeymon/game-operation.yaml").unlink(missing_ok=True)


def stop_group(process, grace=None):
    """Interrupt the session the benchmark created, give it `grace` seconds (FINISH_SECONDS), then kill it."""
    # Never signal other games or launches: this is the benchmark's own session.
    try:
        os.killpg(process.pid, signal.SIGINT)
    except ProcessLookupError:
        pass
    try:
        process.wait(timeout=FINISH_SECONDS if grace is None else grace)
    except subprocess.TimeoutExpired:
        pass
    try:
        os.killpg(process.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    process.wait(timeout=5)


class Telemetry:
    def __init__(self, directory, gpu_id, backend="nvidia"):
        self.backend = backend
        self.directory, self.gpu_id = directory, gpu_id
        self.samples, self.process, self.thread = [], None, None
        self.lock = threading.Lock()
        self.gpm = None
        self.amd_device = None
        self.next_sample = 0

    def start(self):
        if self.backend == "amd":
            self.kind = "unavailable"
            return
        if Path("/etc/nv_tegra_release").exists() and shutil.which("tegrastats"):
            self.kind = "tegrastats"
            argv = ["tegrastats", "--interval", str(TELEMETRY_INTERVAL_SECONDS * 1000)]
        elif shutil.which("nvidia-smi"):
            self.kind = "nvidia-smi"
            fields = "utilization.gpu,utilization.decoder,utilization.memory,power.draw,clocks.current.sm,clocks.current.video,temperature.gpu"
            argv = ["nvidia-smi", f"--id={self.gpu_id}", f"--query-gpu={fields}",
                    "--format=csv,noheader,nounits", f"--loop-ms={TELEMETRY_INTERVAL_SECONDS * 1000}"]
            self.gpm = NvmlGpmOccupancy(self.gpu_id)
        else:
            self.kind = "unavailable"
            return
        self.process = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.thread = threading.Thread(target=self.read, daemon=True)
        self.thread.start()

    def amd_sample(self, now):
        if self.amd_device is None or now < self.next_sample:
            return
        self.next_sample = now + TELEMETRY_INTERVAL_SECONDS
        sample = {"timestamp": now}
        for filename, field in (("gpu_busy_percent", "gpu_percent"), ("mem_busy_percent", "memory_busy_percent")):
            try:
                sample[field] = float((self.amd_device / filename).read_text())
            except (OSError, ValueError):
                pass
        if len(sample) > 1:
            self.kind = "amdgpu-sysfs"
            self.samples.append(sample)

    def read(self):
        with (self.directory / "hardware.log").open("w") as raw:
            for line in self.process.stdout:
                raw.write(line)
                raw.flush()
                sample = {"timestamp": time.monotonic()}
                if self.kind == "nvidia-smi":
                    keys = ("gpu_percent", "decoder_percent", "memory_busy_percent", "power_w", "gpu_mhz", "video_mhz", "gpu_c")
                    for key, value in zip(keys, next(csv.reader([line]))):
                        try:
                            sample[key] = float(value)
                        except ValueError:
                            pass
                else:
                    for key, pattern in (("gpu_percent", r"GR3D_FREQ (\d+)%"),
                                         ("memory_busy_percent", r"EMC_FREQ (\d+)%"),
                                         ("gpu_c", r"gpu@([\d.]+)C")):
                        match = re.search(pattern, line)
                        if match:
                            sample[key] = float(match[1])
                    for name, device in (("gpu_mhz", "17000000.gpu"), ("video_mhz", "15480000.nvdec"),
                                         ("memory_mhz", "bwmgr")):
                        try:
                            sample[name] = int(Path(f"/sys/class/devfreq/{device}/cur_freq").read_text()) / 1e6
                        except (OSError, ValueError):
                            pass
                if self.gpm:
                    occupancy = self.gpm.sample()
                    if occupancy is not None:
                        sample["sm_occupancy_percent"] = occupancy
                with self.lock:
                    self.samples.append(sample)

    def meters(self):
        with self.lock:
            samples = self.samples[-20:]
        if not samples:
            return "GPU telemetry: waiting for 2 s sample"
        labels = [("GPU", "gpu_percent"), ("SM", "sm_occupancy_percent")]
        rendered = [meter(label, samples, key) for label, key in labels if any(key in item for item in samples)]
        return "  ".join(rendered) or "GPU telemetry unavailable"

    def close(self):
        if self.process:
            self.process.terminate()
            try:
                self.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
            self.thread.join(timeout=5)
            self.process.stdout.close()
        if self.gpm:
            self.gpm.close()
        with self.lock:
            samples = list(self.samples)
        (self.directory / "hardware.json").write_text(json.dumps({"provider": self.kind,
                                                                     "sample_interval_seconds": TELEMETRY_INTERVAL_SECONDS,
                                                                     "samples": samples}, indent=2))


def meter(label, samples, key, width=20):
    values = [sample[key] for sample in samples if key in sample]
    current = values[-1]
    levels = "▁▂▃▄▅▆▇█"
    graph = "".join(
        levels[min(len(levels) - 1, max(0, round(value * (len(levels) - 1) / 100)))] for value in values[-width:])
    return f"{label} {current:4.0f}% {graph}"


class GpmMetricInfo(ctypes.Structure):
    _fields_ = [("short_name", ctypes.c_char_p), ("long_name", ctypes.c_char_p), ("unit", ctypes.c_char_p)]


class GpmMetric(ctypes.Structure):
    _fields_ = [("metric_id", ctypes.c_uint), ("nvml_return", ctypes.c_int), ("value", ctypes.c_double),
                ("info", GpmMetricInfo)]


class GpmMetricsGet(ctypes.Structure):
    _fields_ = [("version", ctypes.c_uint), ("num_metrics", ctypes.c_uint),
                ("sample1", ctypes.c_void_p), ("sample2", ctypes.c_void_p),
                ("metrics", GpmMetric * 333)]


class GpmSupport(ctypes.Structure):
    _fields_ = [("version", ctypes.c_uint), ("is_supported_device", ctypes.c_uint)]


class NvmlGpmOccupancy:
    """Best-effort NVML GPM SM occupancy sampler, matching nvtop's metric."""
    METRIC_SM_OCCUPANCY = 3
    SUCCESS = 0

    def __init__(self, gpu_id):
        self.library = self.device = self.previous = None
        try:
            self.library = ctypes.CDLL("libnvidia-ml.so.1")
            self.library.nvmlInit_v2.restype = ctypes.c_int
            self.library.nvmlDeviceGetHandleByIndex_v2.argtypes = (ctypes.c_uint, ctypes.POINTER(ctypes.c_void_p))
            self.library.nvmlDeviceGetHandleByIndex_v2.restype = ctypes.c_int
            for name in ("nvmlGpmSampleAlloc", "nvmlGpmSampleFree", "nvmlGpmSampleGet", "nvmlGpmMetricsGet",
                         "nvmlGpmQueryDeviceSupport"):
                getattr(self.library, name)
            if self.library.nvmlInit_v2() != self.SUCCESS:
                self.library = None
                return
            self.device = ctypes.c_void_p()
            if self.library.nvmlDeviceGetHandleByIndex_v2(gpu_id, ctypes.byref(self.device)) != self.SUCCESS:
                self.close()
                return
            self.library.nvmlGpmSampleAlloc.argtypes = (ctypes.POINTER(ctypes.c_void_p),)
            self.library.nvmlGpmSampleAlloc.restype = ctypes.c_int
            self.library.nvmlGpmSampleFree.argtypes = (ctypes.c_void_p,)
            self.library.nvmlGpmSampleFree.restype = ctypes.c_int
            self.library.nvmlGpmSampleGet.argtypes = (ctypes.c_void_p, ctypes.c_void_p)
            self.library.nvmlGpmSampleGet.restype = ctypes.c_int
            self.library.nvmlGpmMetricsGet.argtypes = (ctypes.POINTER(GpmMetricsGet),)
            self.library.nvmlGpmMetricsGet.restype = ctypes.c_int
            self.library.nvmlGpmQueryDeviceSupport.argtypes = (ctypes.c_void_p, ctypes.POINTER(GpmSupport))
            self.library.nvmlGpmQueryDeviceSupport.restype = ctypes.c_int
            support = GpmSupport(version=1)
            if (self.library.nvmlGpmQueryDeviceSupport(self.device, ctypes.byref(support)) != self.SUCCESS or
                    not support.is_supported_device):
                self.close()
        except (AttributeError, OSError):
            self.library = None

    def sample(self):
        if not self.library or not self.device:
            return None
        current = ctypes.c_void_p()
        if self.library.nvmlGpmSampleAlloc(ctypes.byref(current)) != self.SUCCESS:
            return None
        if self.library.nvmlGpmSampleGet(self.device, current) != self.SUCCESS:
            self.library.nvmlGpmSampleFree(current)
            return None
        previous, self.previous = self.previous, current
        if not previous:
            return None
        metrics = GpmMetricsGet()
        metrics.version, metrics.num_metrics = 1, 1
        metrics.sample1, metrics.sample2 = previous, current
        metrics.metrics[0].metric_id = self.METRIC_SM_OCCUPANCY
        result = self.library.nvmlGpmMetricsGet(ctypes.byref(metrics))
        self.library.nvmlGpmSampleFree(previous)
        if result != self.SUCCESS or metrics.metrics[0].nvml_return != self.SUCCESS:
            return None
        return max(0.0, min(100.0, metrics.metrics[0].value))

    def close(self):
        if self.library and self.previous:
            self.library.nvmlGpmSampleFree(self.previous)
            self.previous = None
        if self.library:
            self.library.nvmlShutdown()
        self.library = self.device = None


def run_case(args, case, repetition, env, overlay, calibration):
    out = args.output / f"{case.name}-r{repetition}"
    out.mkdir()
    streaming = streams_shared_graph(args)
    argv = streaming_command(args, case, overlay) if streaming else command(args, case, overlay)
    CONSOLE.case(case, repetition, args.repetitions)
    result = {"case": case.name, "mode": case.mode, "blend_n": case.blend_n, "stitcher": case.stitcher,
              "repetition": repetition, "command": argv, "samples": [], "valid": False}
    if streaming and case.mode == "decode":
        return measure_decode(args, out, argv, env, result, calibration, CONSOLE)

    repeat = getattr(args, "stitching_only", False)

    def check_end(line):
        # The element reports its count when its task stops. Teardown can
        # keep stdout open until after the deadline even on an early EOS.
        if line.startswith("HSTREAM_BATCH_REPEAT ") and "finish_requested" not in result:
            raise ValueError("Repeated input stopped before the timed run finished")

    def validate(text):
        # A streaming run of the shared application on AMD is the application's log, read as NVIDIA's is.
        validate_log(text, case, "nvidia" if streaming else args.gpu_type, repeat)
        return 2 if case.mode == "decode" and args.gpu_type == "nvidia" else 1

    return measure(args, out, argv, env, result, calibration, CONSOLE, validate, check_end if repeat else None)


def measure(args, out, argv, env, result, calibration, console, validate, on_line=None):
    """Run one benchmark process into `out` and add its steady throughput to `result`.

    `validate(text)` checks the complete log and returns its FPS column count.
    `on_line(line)` sees every output line as it arrives. The console is told
    of samples and of the finished result; the caller announces the case.

    A run lasts `args.seconds` of wall time from its first sample with frames,
    however much video that is. The runner then interrupts the runtime, which
    finishes as it does at the end of a recording: it drains, reports and
    exits with status 0. The request goes out at `run_end`, a little after the
    run's length, so that the sample that ends the run is read first; nothing
    stamped after that end is counted, whenever the request itself went out. A
    recording that ends sooner ends the run sooner.
    """
    run_env = dict(env, GST_DEBUG_DUMP_DOT_DIR=str(out), GST_DEBUG_NO_COLOR="1")
    telemetry = Telemetry(out, args.gpu_id, args.gpu_type)
    # A run that says no device record is read by the host's one AMD display device, where the suite found
    # one (host_amd_device); a record the run says takes its place.
    telemetry.amd_device = getattr(args, "amd_device", None)
    # Both builds of the shared graph report completed output FPS. Only the AMD
    # launcher's reader loop reports native pairs and interval-ns.
    shared = getattr(args, "stitching_only", False) or streams_shared_graph(args)
    rates_source = "shared" if shared else args.gpu_type
    console.telemetry = telemetry
    process = None
    began = time.monotonic()
    error = None
    started = finish = None  # Seconds into the launch of the run's first frame and of the run's end.
    rates = RateLines()
    grace = None  # How long a stop waits; nothing more once the runtime has had its time to finish.
    try:
        telemetry.start()
        with (out / "stdout.log").open("w") as log, (out / "events.jsonl").open("w") as events:
            # The CLI treats single letters on stdin as playback controls. A piped shell script
            # must not pause the timed graph or have its next command consumed by the player.
            process = subprocess.Popen(argv, cwd=args.runner.parent, env=run_env, stdin=subprocess.DEVNULL,
                                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True)
            with selectors.DefaultSelector() as selector:
                selector.register(process.stdout, selectors.EVENT_READ)
                pending = b""
                while selector.get_map():
                    check_cancelled()
                    telemetry.amd_sample(time.monotonic())
                    console.tick()
                    now = time.monotonic() - began
                    if now > args.timeout:
                        raise ValueError(f"Run exceeded {args.timeout:g} seconds of wall time")
                    if finish is None and started is not None and now >= run_end(started, args.seconds):
                        finish = result["run_end"] = run_end(started, args.seconds)
                        result["finish_requested"] = now
                        try:
                            os.killpg(process.pid, signal.SIGINT)
                        except ProcessLookupError:
                            pass  # It ended by itself in this instant.
                    if finish is not None and now - result["finish_requested"] > FINISH_SECONDS:
                        grace = 0
                        raise ValueError(f"Runtime did not finish within {FINISH_SECONDS} seconds of being asked to")
                    for key, _ in selector.select(timeout=0.25):
                        data = os.read(key.fileobj.fileno(), 65536)
                        if not data:
                            selector.unregister(key.fileobj)
                        pending += data
                        while b"\n" in pending or (not data and pending):
                            line, separator, pending = pending.partition(b"\n")
                            line = line.decode("utf-8", errors="replace")
                            elapsed = time.monotonic() - began
                            log.write(line + "\n")
                            events.write(json.dumps({"elapsed": elapsed, "line": line}) + "\n")
                            if args.gpu_type == "amd" and line.startswith("HSTREAM_BENCHMARK_DEVICE "):
                                device = re.fullmatch(r"HSTREAM_BENCHMARK_DEVICE name=(.+) node=(/dev/dri/\S+)", line)
                                if device:
                                    result["gpu_name"] = device[1]
                                    telemetry.amd_device = Path("/sys/class/drm") / Path(device[2]).resolve().name / "device"
                            if on_line:
                                on_line(line)
                            sample = perf_sample(rates.whole(line), elapsed, rates_source)
                            if sample:
                                result["samples"].append(sample)
                                if started is None and first_frame(sample):
                                    started = result["first_frame"] = elapsed
                                console.sample(sample["fps"], line, elapsed)
                        log.flush()
                        events.flush()
            result["returncode"] = process.wait(timeout=30)
        check_cancelled()
        text = (out / "stdout.log").read_text()
        if result["returncode"]:
            raise ValueError(exit_reason(result["returncode"], text))
        columns = validate(text)
        steady = steady_samples(result["samples"], args.warmup, finish)
        result["steady_samples"] = steady
        rates = measured_rates(steady, columns, args.perf_interval, rates_source)
        result["fps"] = min(rates)
        if args.gpu_type == "amd" or getattr(args, "stitching_only", False):
            result["fps_per_pair"] = rates[0]
        else:
            result["fps_per_source"] = rates
        # The hardware counters of the same span: from the end of the warmup to the last counted sample.
        low, high = began + started + args.warmup, began + steady[-1]["elapsed"]
        with telemetry.lock:
            all_hardware = list(telemetry.samples)
        hardware = [r for r in all_hardware if low <= r["timestamp"] <= high]
        keys = set().union(*(r.keys() for r in hardware)) - {"timestamp"}
        result["hardware"] = {k: statistics.mean(r[k] for r in hardware if k in r) for k in sorted(keys)}
        result["canvas"] = re.findall(r"Stitched canvas size: (\d+) x (\d+)", text)
        result["compute"] = re.findall(r"hmstitcher: using [^\n]+", text)
        if fingerprints(args.game / "_hockeymon", CALIBRATION_PATTERNS) != calibration:
            raise ValueError("Calibration changed during the run; measurements cannot be compared")
        result["valid"] = True
    except BaseException as exc:
        error = exc
        result["error"] = str(exc) or type(exc).__name__
    finally:
        if process is not None:
            stop_group(process, grace)
            process.stdout.close()
            release_private_copy(args.game)
        telemetry.close()
        result["wall_seconds"] = time.monotonic() - began
        (out / "result.json").write_text(json.dumps(result, indent=2) + "\n")
        console.finish(result)
    if error is not None:
        raise error
    return result


def measure_decode(args, out, argv, env, result, calibration, console):
    """Run the native decode benchmark into `out` as a source baseline and add its rates to `result`.

    The baseline of a streaming suite by the shared application on AMD. The benchmark decodes each camera by
    itself, from the camera's first frame, for `args.seconds` of wall time from the moment its decoders start,
    leaves its own first quarter out as warmup, and ends by itself: nothing is interrupted. Its result lines
    are the measurement: each camera's rate over what the benchmark counted, and the slower camera's is the
    run's. The lines it prints on the way are shown and kept as samples, and are not what is counted. It claims
    no game.
    """
    run_env = dict(env, GST_DEBUG_NO_COLOR="1")
    telemetry = Telemetry(out, args.gpu_id, args.gpu_type)
    telemetry.amd_device = getattr(args, "amd_device", None)
    console.telemetry = telemetry
    process = None
    began = time.monotonic()
    error = None
    timed = None  # Seconds into the launch at which the benchmark said its decoders start.
    latest = {}  # Each camera's last reported rate, in the order the cameras were named.
    try:
        telemetry.start()
        with (out / "stdout.log").open("w") as log, (out / "events.jsonl").open("w") as events:
            process = subprocess.Popen(argv, cwd=args.runner.parent, env=run_env, stdin=subprocess.DEVNULL,
                                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True)
            with selectors.DefaultSelector() as selector:
                selector.register(process.stdout, selectors.EVENT_READ)
                pending = b""
                while selector.get_map():
                    check_cancelled()
                    telemetry.amd_sample(time.monotonic())
                    console.tick()
                    if time.monotonic() - began > args.timeout:
                        raise ValueError(f"Run exceeded {args.timeout:g} seconds of wall time")
                    for key, _ in selector.select(timeout=0.25):
                        data = os.read(key.fileobj.fileno(), 65536)
                        if not data:
                            selector.unregister(key.fileobj)
                        pending += data
                        while b"\n" in pending or (not data and pending):
                            line, separator, pending = pending.partition(b"\n")
                            line = line.decode("utf-8", errors="replace")
                            elapsed = time.monotonic() - began
                            log.write(line + "\n")
                            events.write(json.dumps({"elapsed": elapsed, "line": line}) + "\n")
                            camera = DECODE_PLAYLIST.fullmatch(line)
                            if camera:
                                latest.setdefault(camera[1], 0.0)
                            if timed is None and DECODE_TIMING.fullmatch(line):
                                timed = result["first_frame"] = elapsed
                            progress = DECODE_PROGRESS.fullmatch(line)
                            if progress:
                                latest[progress[1]] = float(progress[3])
                                sample = {"elapsed": elapsed, "fps": list(latest.values())}
                                result["samples"].append(sample)
                                console.sample(sample["fps"], line, elapsed)
                        log.flush()
                        events.flush()
            result["returncode"] = process.wait(timeout=30)
        check_cancelled()
        text = (out / "stdout.log").read_text()
        if result["returncode"]:
            raise ValueError(exit_reason(result["returncode"], text))
        rates = decode_rates(text)
        if timed is None:
            raise ValueError("Decode benchmark did not say when its timed run began")
        result["fps"] = min(rates)
        result["fps_per_source"] = rates
        # The hardware counters of the span the benchmark counted: from the end of its warmup to its end.
        low, high = began + timed + args.warmup, began + timed + args.seconds
        with telemetry.lock:
            all_hardware = list(telemetry.samples)
        hardware = [r for r in all_hardware if low <= r["timestamp"] <= high]
        keys = set().union(*(r.keys() for r in hardware)) - {"timestamp"}
        result["hardware"] = {k: statistics.mean(r[k] for r in hardware if k in r) for k in sorted(keys)}
        result["canvas"], result["compute"] = [], []
        if fingerprints(args.game / "_hockeymon", CALIBRATION_PATTERNS) != calibration:
            raise ValueError("Calibration changed during the run; measurements cannot be compared")
        result["valid"] = True
    except BaseException as exc:
        error = exc
        result["error"] = str(exc) or type(exc).__name__
    finally:
        if process is not None:
            stop_group(process, 0 if process.poll() is not None else None)
            process.stdout.close()
        telemetry.close()
        result["wall_seconds"] = time.monotonic() - began
        (out / "result.json").write_text(json.dumps(result, indent=2) + "\n")
        console.finish(result)
    if error is not None:
        raise error
    return result


def bottleneck(fps, ceiling, hardware):
    gpu = hardware.get("gpu_percent")
    decoder = hardware.get("decoder_percent")
    if ceiling <= 0:
        return "Unknown: no valid source/decode baseline"
    if fps >= ceiling * 0.95:
        if decoder is not None and decoder >= 90:
            return "Near hardware decode ceiling"
        return "Near source/decode baseline; decoder saturation not established"
    if gpu is not None and gpu >= 90:
        return "GPU stitching/conversion limited; compute vs memory bandwidth unresolved"
    if decoder is not None and decoder >= 90:
        return "Decoder pressure; extra pipeline overhead remains"
    return "Below source baseline; CPU, I/O or synchronization needs profiling"


def write_report(args, runs, metadata):
    summary = {}
    repeat = getattr(args, "stitching_only", False)
    # The shared application's streaming suite on AMD (`--shared-graph`). The suite's build is its metadata's here.
    streaming = metadata.get("gpu_type") == "amd" and getattr(args, "shared_graph", False) and not repeat
    for case in cases(repeat):
        measured = [r for r in runs if r["case"] == case.name and r["valid"]]
        if not measured:
            continue
        fps = [r["fps"] for r in measured]
        keys = set().union(*(r["hardware"].keys() for r in measured))
        summary[case.name] = {"fps": statistics.mean(fps), "min_fps": min(fps), "max_fps": max(fps),
                              "runs": len(measured), "hardware": {
                                  k: statistics.mean(r["hardware"][k] for r in measured if k in r["hardware"])
                                  for k in sorted(keys)}}
        busy = [r["hardware"]["gpu_percent"] for r in measured if "gpu_percent" in r["hardware"]]
        if busy:
            summary[case.name]["gpu_busy_range"] = [min(busy), max(busy)]
    ceiling = summary.get("decode", {}).get("fps", 0)
    baseline_load = gpu_load(summary.get("decode"))
    title = "Stitching only" if repeat else "Stitching benchmark"
    graph = stages(metadata.get("gpu_type", "nvidia"), stitching_only=repeat)
    lines = [f"# {title}", "", f"Game: `{args.game_id}`. Host: `{platform.node()}`. Status: **{metadata.get('status', 'running')}**.",
             f"GPU: **{metadata.get('gpu_name', 'unavailable')}**. Calibrated overlap: **{format_overlap(metadata.get('overlap_percent'))}**.", ""]
    if repeat:
        lines += [f"Timed pipeline: `{pipeline.line(graph).plain}`.", "",
                  "Each run decodes and converts one synchronized pair before timing. The stitcher reads the same "
                  "GPU surfaces for every panorama. FPS counts completed output, including pipeline overhead. "
                  "The repeated input can benefit from cache reuse.", "",
                  f"| Seam | Stitcher | FPS | Run range | {COMPARISON} | GPU busy | GPU busy range |",
                  "|---|---|---:|---:|---:|---:|---:|"]
    else:
        lines += [f"Pipeline: `{pipeline.line(graph).plain}`. "
                  f"{pipeline.LEGEND[:1].upper()}{pipeline.LEGEND[1:]}.", "",
                  f"Source/decode baseline: **{ceiling:.2f} FPS per camera** " +
                  ("(synchronized VA pairs)." if metadata.get("gpu_type") == "amd" and not streaming
                   else "(slower camera, never the sum).") +
                  (f" GPU busy: {baseline_load}." if baseline_load != "—" else ""), "",
                  f"| Seam | Stitcher | FPS | Run range | % of source baseline | {COMPARISON} | GPU busy | "
                  "GPU busy range | Evidence |",
                  "|---|---|---:|---:|---:|---:|---:|---:|---|"]
    for case in cases(stitching_only=True):
        if case.name not in summary:
            continue
        row = summary[case.name]
        faster = change(row, summary.get(Case(case.mode).name)) if case.blend_n else None
        line = (f"| {case.mode} | {stitcher_title(case.blend_n)} | "
                f"{row['fps']:.2f} | {row['min_fps']:.2f}–{row['max_fps']:.2f} | ")
        if not repeat:
            same_rate = len({Fraction(f["r_frame_rate"]) for f in metadata["source_formats"]}) == 1
            row["bottleneck"] = (bottleneck(row["fps"], ceiling, row["hardware"]) if same_rate else
                                 "Mixed source clocks: compare per-camera rates separately")
            percentage = 100 * row["fps"] / ceiling if ceiling else 0
            line += f"{percentage:.1f}% | "
        line += f"{f'{faster:+.1f}%' if faster is not None else '—'} | {gpu_load(row)} | {gpu_load_range(row)} |"
        lines.append(line if repeat else line + f" {row['bottleneck']} |")
    if repeat:
        lines += ["", f"Each run lasts {args.seconds:g} wall seconds from its first FPS sample with frames. "
                  f"Only intervals that start after the {args.warmup:g} s warmup count. "
                  "Case order reverses on alternate repetitions.", ""]
    else:
        amd = metadata.get("gpu_type") == "amd" and not streaming
        dedicated = DEDICATED_STITCHERS.get(CAMERAS)
        lines += ["", (f"Each seam is measured on two of hm-cupano's stitchers, on the same {CAMERAS} "
                       f"cameras: `{dedicated}` ({stitcher_title(False)}), which is written for that count, and "
                       if dedicated else
                       f"hm-cupano has no stitcher written for {CAMERAS} cameras. Each seam is measured on ") +
                  f"`{N_CAMERA_STITCHER}` ({stitcher_title(True)}), which takes two to eight and blends with the "
                  "`cudaBlendN` kernels. `stitching.use_cuda_pano_n` chooses between them: a stitching run counts "
                  "only when its log names the class it was asked for, and a run of the source baseline only when its "
                  "log names none. Two cases that both run at the source baseline are limited by decoding, and their "
                  "rates say nothing about the stitchers. GPU busy then does: it is the share of the measured time the "
                  "GPU was working, as its driver reports it, with SM occupancy where the GPU has that counter, and at "
                  "one rate the lower figure is the cheaper stitcher. Its range over a stitching case's runs is beside "
                  "it: one much wider than another case's is a run during which something else used the GPU.", "",
                  run_sentence(args) + " Case order reverses on alternate repetitions.", "",
                  ("AMD reads synchronized camera pairs through the Program VA readers. The baseline discards each pair "
                   "after VA conversion. Each stitching case also runs the saved HIP FP16 stitcher and releases its "
                   "completed panorama. All cases use the same camera alignment, geometry and start. "
                   "The AMD driver supplies GPU and memory busy counters when available." if amd else
                   "The shared application on AMD (`hstream-cli-one`) runs its unpaced stitched playback into the "
                   "sink that discards: both cameras through VA decoding and conversion, the shared stitcher and "
                   "that sink, measured by the application's own FPS column. The source baseline is the native "
                   "decode benchmark: each camera's decoder by itself, from the camera's first frame, with no "
                   "conversion and no pairing, and the slower camera's rate. This is another graph than the AMD "
                   "launcher's benchmark, which is a loop of its own over raw pairs: the two programs' numbers are "
                   "not comparable. These runs say no device record. " +
                   ("The busy counters are read from the directory in sysfs of the host's one AMD display device."
                    if getattr(args, "amd_device", None) else
                    "The host has no single AMD display device to take for the GPU that ran them, so they have no "
                    "busy counters.") if streaming else
                   "NVIDIA runs unpaced Stitching Calibration with fake sinks. The source baseline retains decoding, "
                   "conversion and muxing and omits stereo alignment trims. Mixed clocks require per-camera interpretation. "
                   "High GPU utilization alone cannot distinguish compute from memory bandwidth."), ""]
    lines += [
              "`metadata.json` records hardware, build/config fingerprints and source formats. Each run retains its command, "
              "log and timestamped FPS. NVIDIA runs also retain available hardware samples and pipeline DOT graphs. The recording is linked into a private snapshot; "
              "original calibration files are copied with timestamps. GPU and SM occupancy are sampled every "
              f"{TELEMETRY_INTERVAL_SECONDS} seconds; SM occupancy appears only on NVIDIA GPUs whose NVML GPM counters support it. "
              "No source recording or calibration is intentionally modified."]
    (args.output / "summary.json").write_text(json.dumps({"metadata": metadata, "summary": summary, "runs": runs}, indent=2) + "\n")
    (args.output / "REPORT.md").write_text("\n".join(lines) + "\n")
    return summary


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game-id", required=True)
    parser.add_argument("--stitching-only", action="store_true",
                        help="repeat one converted camera pair and omit the source/decode baseline")
    add_shared_graph_option(parser)
    parser.add_argument("--games-root", type=Path, default=Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos"))))
    parser.add_argument("--runner", type=Path, help="run.sh beside this build's bazel-bin")
    parser.add_argument("--build", action="store_true", help="build in a host-specific cache before running")
    parser.add_argument("--bazel", default=os.environ.get("BAZEL", "bazelisk"))
    cache = Path(os.environ.get("XDG_CACHE_HOME", str(Path.home() / ".cache")))
    parser.add_argument("--build-root", type=Path, default=cache / "hstream-stitching-benchmark" / platform.node())
    parser.add_argument("--output", type=Path, help="new directory for the private snapshot and reports")
    parser.add_argument("--seconds", type=float, default=60,
                        help="wall seconds per run, from its first frame; the first quarter is warmup (default: 60)")
    parser.add_argument("--repetitions", type=int, default=3)
    parser.add_argument("--perf-interval", type=int, default=1, help="FPS sampling interval; increase for very slow sources")
    parser.add_argument("--timeout", type=float, default=3600, help="maximum wall seconds per run, startup included")
    parser.add_argument("--start-time", help="HH:MM:SS[.mmm]; otherwise inherit the game's playback start")
    parser.add_argument("--gpu-id", type=int, default=0)
    args = parser.parse_args(argv)
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", args.game_id):
        parser.error("GAME_ID must be a single game directory name")
    if args.repetitions < 1 or args.perf_interval < 1 or not 0 < args.seconds < args.timeout or args.gpu_id < 0:
        parser.error("repetitions must be positive, seconds positive and below timeout, and GPU ID nonnegative")
    args.warmup = WARMUP_FRACTION * args.seconds
    if args.build and args.runner:
        parser.error("Use either --build or --runner")
    args.gpu_type = gpu_type(os.environ.get("GPU_TYPE"))
    args.runner = (build_runtime(args, prepare_stitching=True) if args.build else args.runner or REPO / "run.sh").resolve()
    binary = args.runner.parent / "bazel-bin/src/apps/hstream-cli" / cli_name(args)
    if not binary.is_file():
        parser.error(f"Build {cli_name(args)} first: missing {binary}")
    args.binary = binary
    check_backend(binary, args.gpu_type)
    source = (args.games_root / args.game_id).resolve()
    suite = "stitching-only" if args.stitching_only else "stitching"
    args.output = (args.output or Path.home() / "benchmarks" /
                   f"{suite}-{args.game_id}-{platform.node()}-{time.strftime('%Y%m%d-%H%M%S')}").resolve()
    if args.output == source or source in args.output.parents:
        parser.error("Place benchmark output outside the source game")
    args.output.mkdir(parents=True, exist_ok=False)
    args.game = args.output / "games" / args.game_id
    playlists, original = snapshot_game(source, args.game)
    args.overlap = calibrated_overlap(args.game / "_hockeymon")
    args.gpu_name = gpu_name(args.gpu_id) if args.gpu_type == "nvidia" else f"AMD GPU {args.gpu_id}"
    if streams_shared_graph(args):
        # These runs say no device record: the host's one AMD display device, where it has one.
        args.gpu_name, args.amd_device = host_amd_device(args.gpu_id)
    formats = [video_info(args.game / playlist[0]) for playlist in playlists]
    overlay = args.output / "decode.yaml"
    if args.gpu_type == "nvidia" and not args.stitching_only:
        overlay.write_text(yaml.safe_dump(decode_config(args.game, playlists, formats)))
    env = run_environment(args.output / "games",
                          os.environ.get("HM_CONFIG_ROOT", str(args.runner.parent / "configs")))
    metadata = {"status": "running", "host": platform.node(), "platform": platform.platform(), "runner": str(args.runner),
                "binary": str(binary.resolve()), "binary_sha256": digest(binary), "source_game": str(source),
                "source_formats": formats, "original_state": original, "gpu_name": args.gpu_name,
                "overlap_percent": args.overlap,
                "git_head": query(["git", "-C", str(REPO), "rev-parse", "HEAD"]),
                "git_diff": query(["git", "-C", str(REPO), "diff", "--", "MODULE.bazel"]),
                "gpu_type": args.gpu_type,
                "nvidia": query(["nvidia-smi", "-q"]) if args.gpu_type == "nvidia" else None,
                "power_mode": query(["nvpmodel", "-q"]) if args.gpu_type == "nvidia" else None,
                "config_root": env["HM_CONFIG_ROOT"], "settings": {k: str(v) if isinstance(v, Path) else v for k, v in vars(args).items()}}
    configs = [Path(env["HM_CONFIG_ROOT"]) / "baseline.yaml", Path(env["HM_CONFIG_ROOT"]) / "ds_hockey_app_config.yaml",
               Path.home() / ".config/hstream-ui/defaults.yaml",
               Path.home() / ".hstream/hstream.yaml"]
    metadata["config_hashes"] = {str(p): digest(p) for p in configs if p.is_file()}
    saved_configs = args.output / "configuration"
    saved_configs.mkdir()
    for index, p in enumerate(configs):
        if p.is_file():
            shutil.copy2(p, saved_configs / f"{index}-{p.name}")
    metadata["canvas_provenance"] = (args.game / "_hockeymon/stitching_canvas_provenance").read_text()
    plugin_name = "libgsthstreamvideoprep.so" if args.gpu_type == "amd" else "libnvdsgst_videoprep.so"
    plugin = args.runner.parent / "bazel-bin/src/gst-plugins/gst-videoprep" / plugin_name
    files = [binary]
    if args.gpu_type == "nvidia":
        files.extend([plugin, args.runner])
    elif args.stitching_only or streams_shared_graph(args):
        files.append(plugin)
    runtime_files = {str(p): digest(p) for p in files if p.is_file()}
    metadata["plugin_sha256"] = runtime_files.get(str(plugin))
    metadata["runtime_hashes"] = runtime_files
    (args.output / "metadata.json").write_text(json.dumps(metadata, indent=2) + "\n")
    calibration = fingerprints(args.game / "_hockeymon", CALIBRATION_PATTERNS)
    runs = []
    try:
        with CONSOLE.watch(args):
            selected = cases(args.stitching_only)
            for repetition in range(1, args.repetitions + 1):
                order = selected if repetition % 2 else reversed(selected)
                for case in order:
                    check_cancelled()
                    if {str(p): digest(p) for p in configs if p.is_file()} != metadata["config_hashes"]:
                        raise ValueError("Configuration changed during the benchmark; rerun with stable settings")
                    if {p: digest(Path(p)) for p in runtime_files} != runtime_files:
                        raise ValueError("Runtime build changed during the benchmark")
                    runs.append(run_case(args, case, repetition, env, overlay, calibration))
                    if "gpu_name" in runs[-1]:
                        metadata["gpu_name"] = args.gpu_name = runs[-1]["gpu_name"]
                    if {p: digest(Path(p)) for p in runtime_files} != runtime_files:
                        raise ValueError("Runtime build changed during the benchmark")
                    write_report(args, runs, metadata)
            if {str(p): digest(p) for p in configs if p.is_file()} != metadata["config_hashes"]:
                raise ValueError("Configuration changed during the benchmark; rerun with stable settings")
            metadata["status"] = "complete"
    except BaseException as error:
        metadata["status"] = "failed"
        metadata["error"] = str(error) or type(error).__name__
        write_report(args, runs, metadata)
        raise
    finally:
        (args.output / "metadata.json").write_text(json.dumps(metadata, indent=2) + "\n")
        unchanged = fingerprints(source / "_hockeymon", STATE_PATTERNS) == original
        (args.output / "original-state-check.json").write_text(json.dumps({"unchanged": unchanged}) + "\n")
        if not unchanged:
            print("Source calibration changed during the suite; inspect original-state-check.json", file=sys.stderr)
    CONSOLE.summary(write_report(args, runs, metadata), args.output / "REPORT.md")


if __name__ == "__main__":
    try:
        with cancellation_handlers():
            main()
    except Cancelled as error:
        Console(sys.stderr).write(str(error), "1;31")
        raise SystemExit(128 + error.number) from None
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        Console(sys.stderr).write(str(error), "1;31")
        raise SystemExit(1) from None
