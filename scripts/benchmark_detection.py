#!/usr/bin/env python3
"""Measure the detector on stitched frames, for each hockey model and precision."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
from dataclasses import dataclass
import json
import os
from pathlib import Path
import platform
import re
import selectors
import shutil
import statistics
import subprocess
import sys
import time

from rich import box
from rich.live import Live
from rich.progress import BarColumn, Progress, TextColumn
from rich.table import Table
from rich.text import Text

import benchmark_pipeline as pipeline
import benchmark_stitching as bench

REPO = bench.REPO
PRECISIONS = ("fp32", "fp16", "bf16", "int8")
# MIGraphX compiles the detector as FP32 or FP16. BF16 and INT8 are TensorRT engines.
BACKEND_PRECISIONS = {"nvidia": PRECISIONS, "amd": ("fp32", "fp16")}
# The default detector and its distilled variant, by their ids in the baseline's catalog.
DEFAULT_MODELS = ("hockey-roles", "distilled-hockey-roles-s")
NVIDIA_STAGES = {"source0", "source1", "hmstitcher", "primary-gie", "sink0"}
INT8_TARGETS = ("//src/apps/int8-calib-builder:int8-calib-builder", "//src/apps/hstream-assets:hstream-assets")
RECORD = re.compile(r"^HSTREAM_DETECTION_BENCHMARK backend=(\S+) source=(\S+) config=(\S+) precision=(\S+) "
                    r"tiled=([01]) sink=(\S+) (engine|model)=(.+)$", re.M)
# Output that means the run is building its engine or compiled model before video starts.
ENGINE_BUILD = ("Preparing selected BF16 detector engine", "Trying to create engine from model files",
                "Building the TensorRT Engine", "MIGraphX cache miss")
INT8_STAGES = {"sampling": "sampling stitched frames across the recording",
               "quantizing": "quantizing the detector", "building": "building the INT8 engine"}


@dataclass(frozen=True)
class Model:
    id: str
    label: str
    prefix: str


@dataclass(frozen=True)
class Case:
    """One detector model at one precision. No model is the baseline: decode and stitching, no detector."""
    model: Model | None = None
    precision: str = ""

    @property
    def name(self):
        return f"{self.model.id}-{self.precision}" if self.model else "baseline"

    @property
    def title(self):
        return f"{self.model.id} · {self.precision.upper()}" if self.model else "No detector (baseline)"


def catalog(config_root):
    """The detector models the Detection tab offers, from the shared baseline."""
    entries = bench.load_yaml(config_root / "baseline.yaml").get("hstream_ui", {}).get("detector_models")
    if not isinstance(entries, list) or not entries:
        raise ValueError(f"No hstream_ui.detector_models in {config_root / 'baseline.yaml'}")
    models = []
    for entry in entries:
        if not isinstance(entry, dict) or not all(isinstance(entry.get(key), str) and entry[key]
                                                  for key in ("id", "label", "config_prefix")):
            raise ValueError("A detector_models entry needs id, label and config_prefix")
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", entry["id"]) or \
                not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", entry["config_prefix"]):
            raise ValueError(f"Unsafe detector model id or config prefix: {entry['id']!r}")
        models.append(Model(entry["id"], entry["label"], entry["config_prefix"]))
    if len({model.id for model in models}) != len(models):
        raise ValueError("Duplicate detector model id in hstream_ui.detector_models")
    return models


def select(items, requested, kind):
    """Pick catalog entries by a comma-separated list of names, keeping the request's order."""
    if requested == "all":
        return list(items)
    by_name = {getattr(item, "id", item): item for item in items}
    names = [name.strip() for name in requested.split(",") if name.strip()]
    unknown = [name for name in names if name not in by_name]
    if unknown or not names or len(set(names)) != len(names):
        raise ValueError(f"Unknown, empty or repeated {kind}: {requested!r}. Choose from: {', '.join(by_name)}, or all")
    return [by_name[name] for name in names]


def plan(models, precisions, backend, config_root, gpu_id):
    """Every case of the matrix, and why this backend or launch cannot run some of them."""
    cases = [Case()] + [Case(model, precision) for model in models for precision in precisions]
    unavailable = {}
    for case in cases[1:]:
        if case.precision not in BACKEND_PRECISIONS[backend]:
            unavailable[case.name] = "AMD detection runs through MIGraphX, which compiles FP32 or FP16"
        elif not inference_config(config_root, case).is_file():
            unavailable[case.name] = f"no {inference_config(config_root, case).name} for this model"
        elif case.precision == "int8" and gpu_id:
            unavailable[case.name] = "recording INT8 preparation supports CUDA GPU 0 only"
    return cases, unavailable


def inference_config(config_root, case):
    suffix = "" if case.precision == "fp32" else f"_{case.precision}"
    return config_root / f"{case.model.prefix}{suffix}.yaml"


def configured_path(config, key):
    """A path property of a bundled inference file, as the runtime resolves it."""
    value = bench.load_yaml(config).get("property", {}).get(key)
    if not isinstance(value, str) or not value:
        raise ValueError(f"{config} is missing property.{key}")
    path = Path(os.path.expandvars(os.path.expanduser(value)))
    return path if path.is_absolute() else config.parent / path


def source_sha256(config):
    """The declared digest of a bundled detector's ONNX; preparation records the same value."""
    for asset in bench.load_yaml(config).get("pretrained-assets") or []:
        if isinstance(asset, dict) and asset.get("property") == "onnx-file" and isinstance(asset.get("sha256"), str):
            return asset["sha256"]
    raise ValueError(f"{config} declares no ONNX asset digest")


def prepared_int8(cache, source, runtime, game_id):
    """An engine an earlier recording preparation built for this model, TensorRT and GPU.

    The newest one wins, after any prepared from this game. Throughput does not
    depend on which recording calibrated the quantization.
    """
    gpu = re.search(r" gpu_name=([A-Za-z0-9_]+)$", runtime)
    if not gpu:
        return None
    found = []
    for manifest in sorted(cache.glob("*/manifest.json")):
        if manifest.parent.name.startswith("."):
            continue  # A preparation still being staged, an instant before it is published.
        try:
            recipe = json.loads(manifest.read_text())
            engine = manifest.parent / f"detector_{gpu[1]}_int8.engine"
            if (not isinstance(recipe, dict) or recipe.get("schema") != 1 or recipe.get("source_sha256") != source or
                    recipe.get("runtime") != runtime or not engine.is_file() or not engine.stat().st_size or
                    bench.digest(engine) != recipe.get("engine_sha256")):
                continue
            capture = recipe.get("capture")
            game = Path(str(capture.get("game", ""))).name if isinstance(capture, dict) else ""
            found.append((game == game_id, manifest.stat().st_mtime_ns, engine))
        except (OSError, ValueError):
            continue
    return max(found)[2] if found else None


def stages(backend, case=None, preparing=False):
    """The GPU stages of a case, of the INT8 sampling pass, or of the suite as a whole."""
    result = [pipeline.stage("DEC", backend, count=2), pipeline.stage("STITCH", backend)]
    if preparing:
        return result  # The sampling pass stitches the recording with the detector out of the graph.
    if case is not None and case.model is None:
        return result + [pipeline.stage("DETECT", backend, role="off")]
    detail = f"{case.model.id} · {case.precision.upper()}" if case else ""
    return result + [pipeline.stage("DETECT", backend, detail, role="measured")]


class Console(bench.Console):
    """Detection rows on the stitching benchmark's terminal policy and live panel."""

    STYLES = {"1;36": "bold cyan", "32": "green", "1;32": "bold green", "33": "yellow", "1;31": "bold red"}

    def __init__(self, stream=None):
        super().__init__(stream)
        self.preparation = self.recording_fraction = self.recording_eta = None
        self.repetitions = 0
        self.backend = "nvidia"
        # A terminal Rich cannot redraw (TERM=unknown) gets the plain lines, and one that
        # cannot show a character gets "?" for it rather than an error that ends the suite.
        if self.console.is_dumb_terminal:
            self.color = False
        if hasattr(self.stream, "reconfigure"):
            self.stream.reconfigure(errors="replace")

    def drawn(self, draw):
        """Draw, unless the terminal has gone: the signal that came with its loss is then the outcome."""
        try:
            return draw()
        except OSError:
            bench.check_cancelled()
            raise

    def write(self, text="", color=None):
        # One statement per line, however long its engine path or error: logs get searched.
        self.drawn(lambda: self.console.print(Text(text, style=self.STYLES.get(color, "")), soft_wrap=True))

    def tick(self, force=False):
        self.drawn(lambda: bench.Console.tick(self, force))

    @contextmanager
    def watch(self, args, cases):
        self.rows = {case.name: {"case": case, "done": 0, "attempts": 0, "planned": args.repetitions, "fps": None,
                                 "gpu": None, "seconds": 0, "status": "queued"} for case in cases}
        for case in cases:
            if case.name in args.unavailable:
                self.skip(case)
        self.repetitions, self.backend = args.repetitions, args.gpu_type
        self.seconds, self.warmup = args.seconds, args.warmup
        self.suite_started = time.monotonic()
        self.write(f"\nDetection benchmark · {args.game_id} · {platform.node()}", "1;36")
        self.write(f"GPU: {args.gpu_name} ({args.gpu_type}). Models: {', '.join(m.id for m in args.model_list)}.")
        self.write(bench.timing(args))
        self.drawn(lambda: self.console.print(
            Text("Pipeline: ") + pipeline.line(stages(self.backend), encoding=self.encoding), soft_wrap=True))
        self.write(f"          {pipeline.LEGEND}.")
        for name, reason in args.unavailable.items():
            self.write(f"Not run: {self.rows[name]['case'].title}: {reason}", "33")
        # As in the stitching benchmark: manual refresh on the reader thread, at most 2 Hz.
        if self.color:
            self.live = Live(self.render(), console=self.console, auto_refresh=False, transient=True)
            self.drawn(lambda: self.live.start(refresh=True))
        try:
            yield
        finally:
            live, self.live = self.live, None
            if live:
                self.drawn(live.stop)
            runs = sum(row["done"] for row in self.rows.values())
            wanted = sum(args.repetitions for row in self.rows.values() if row["status"] != "unavailable")
            self.write(f"\nCompleted {runs}/{wanted} runs in {bench.duration(time.monotonic() - self.suite_started)}")

    def skip(self, case):
        """A case found to be unavailable after the suite started."""
        self.rows[case.name].update(status="unavailable", planned=0)

    def prepare(self, model, text, quiet=False):
        """Show one step of an engine preparation that runs before the measurements.

        A log gets each stage and the steps that are not `quiet`; the live panel shows all of them.
        """
        if not self.preparation or self.preparation[:2] != (model, text):
            started = self.preparation[2] if self.preparation and self.preparation[0] == model else time.monotonic()
            self.preparation = (model, text, started)
            if not self.live and not quiet:
                self.write(f"  INT8 · {model.id}: {text}")
        self.tick()

    def recording(self, fraction=None, eta=None):
        """How far the preparation's pass over the recording has come."""
        self.recording_fraction, self.recording_eta = fraction, eta
        self.tick()

    def prepared(self, model, engine=None, error=None, built=False):
        self.preparation = None
        self.recording_fraction = self.recording_eta = None
        row = self.rows.get(Case(model, "int8").name)
        if row is not None and error:
            row.update(status="failed", planned=0)
        if error:
            self.write(f"  ✗ INT8 · {model.id}: {error}", "1;31")
        else:
            self.write(f"  ✓ INT8 · {model.id}: {'prepared' if built else 'already prepared'} · {engine}", "32")
        self.tick(force=True)

    def case(self, case, repetition, repetitions):
        self.current = case
        self.case_started = time.monotonic()
        self.first_frame = self.first_frame_at = self.rate = None
        self.phase = "Starting / loading calibration"
        self.telemetry = None
        self.rows[case.name]["status"] = "running"
        if repetition != self.round:
            if not self.live:
                self.write(f"\nRound {repetition} of {repetitions}", "1;36")
            self.round = repetition
        if not self.live:
            self.write(f"    Measuring {case.title}...")
        self.tick(force=True)

    def line(self, line):
        """A run that builds its engine says so long before its first frame."""
        if self.first_frame is None and any(marker in line for marker in ENGINE_BUILD):
            self.phase = "Building the engine (first run for this model, precision and GPU)"

    def finish(self, result):
        row = self.rows[result["case"]]
        row["seconds"] += result["wall_seconds"]
        row["attempts"] += 1
        if result["valid"]:
            row["done"] += 1
            row["fps"] = result["fps"]
            row["gpu"] = result.get("hardware", {}).get("gpu_percent")
            row["status"] = "done" if row["done"] == row["planned"] else "queued"
        else:
            # A failed case is not tried again; its remaining runs leave the plan.
            row.update(status="failed", planned=row["attempts"])
        self.current = None
        self.tick(force=True)
        detail = f"{result['fps']:.2f} FPS" if result["valid"] else result.get("error", "failed")
        self.write(f"  {'✓' if result['valid'] else '✗'} Round {result['repetition']} · {row['case'].title}: "
                   f"{detail} · {bench.duration(result['wall_seconds'])}", "32" if result["valid"] else "1;31")

    def render(self):
        total = sum(row["planned"] for row in self.rows.values())
        attempts = sum(row["attempts"] for row in self.rows.values())
        progress = Progress(TextColumn("{task.description}"), BarColumn(bar_width=None),
                            TextColumn("{task.fields[detail]}"), console=self.console, expand=True)
        progress.add_task("Suite", total=total or 1, completed=attempts,
                          detail=f"{attempts}/{total} runs · {bench.duration(time.monotonic() - self.suite_started)}")
        status = Text("Preparing next run", style="dim")
        if self.preparation:
            model, text, started = self.preparation
            status = Text(f"Preparing INT8 · {model.id}\n", style="bold cyan")
            status.append(text[:1].upper() + text[1:], style="yellow")
            status.append(f" · elapsed {bench.duration(time.monotonic() - started)}")
            if self.recording_fraction is not None:
                detail = f"{100 * self.recording_fraction:.1f}%"
                if self.recording_eta is not None:
                    detail += f" · ETA {bench.duration(self.recording_eta)}"
                progress.add_task("Recording", total=100, completed=100 * self.recording_fraction, detail=detail)
        elif self.current:
            status = Text(f"Round {self.round}/{self.repetitions} · {self.current.title}\n", style="bold cyan")
            status.append(self.phase, style="yellow")
            rate = f" · {self.rate:.2f} FPS" if self.rate is not None else ""
            status.append(f"{rate} · elapsed {bench.duration(time.monotonic() - self.case_started)}")
            self.run_task(progress)
            if self.telemetry and self.telemetry.meters():
                status.append("\n")
                status.append(self.telemetry.meters(), style="dim")
        table = Table(box=box.SIMPLE, expand=True, padding=(0, 1))
        for title, justify in (("Model", "left"), ("Precision", "left"), ("Runs", "right"), ("Last FPS", "right"),
                               ("GPU", "right"), ("Time", "right"), ("Status", "left")):
            table.add_column(title, justify=justify)
        for row in self.rows.values():
            case, state = row["case"], row["status"]
            preparing = self.preparation and case == Case(self.preparation[0], "int8")
            seconds = row["seconds"] + (time.monotonic() - self.case_started if self.current == case else 0)
            style = {"running": "bold cyan", "done": "green", "failed": "bold red", "queued": "dim",
                     "unavailable": "dim"}[state]
            table.add_row(case.model.id if case.model else "No detector (baseline)",
                          case.precision.upper() if case.model else "—", f"{row['done']}/{self.repetitions}",
                          f"{row['fps']:.2f}" if row["fps"] is not None else "—",
                          f"{row['gpu']:.0f}%" if row["gpu"] is not None else "—", bench.duration(seconds),
                          Text("preparing", style="bold cyan") if preparing else Text(state, style=style))
        # What the GPU is doing in this run: the detector's box is coloured as the stage
        # under test, and dimmed and marked off while the baseline runs without it.
        if self.preparation:
            return self.panel("Detection benchmark", stages(self.backend, preparing=True), "INT8 sample stills",
                              status, progress, table)
        return self.panel("Detection benchmark", stages(self.backend, self.current), "discard",
                          status, progress, table)

    def summary(self, summary, report, args):
        precisions = [p for p in PRECISIONS if any(case.precision == p for case in args.cases)]

        def matrix(title, cell):
            # Wide enough for its title, which Rich otherwise wraps to a narrow table.
            table = Table(title=title, box=box.ROUNDED, header_style="bold cyan", min_width=len(title) + 2)
            table.add_column("Model")
            for precision in precisions:
                table.add_column(precision.upper(), justify="right")
            for model in args.model_list:
                rows = [summary.get(Case(model, precision).name) for precision in precisions]
                reference = summary.get(Case(model, "fp32").name)
                table.add_row(model.id, *(cell(row, reference, precision) if row else Text("—", style="dim")
                                          for row, precision in zip(rows, precisions)))
            self.drawn(lambda: self.console.print(table))

        def rate(row, reference, precision):
            cell = Text(f"{row['fps']:.2f}")
            if reference and reference["fps"] and precision != "fp32":
                change = 100 * (row["fps"] / reference["fps"] - 1)
                cell.append(f"\n{change:+.1f}% vs FP32", style="green" if change >= 0 else "yellow")
            return cell

        def load(row, reference, precision):
            gpu = row["hardware"].get("gpu_percent")
            return Text(f"{gpu:.0f}%") if gpu is not None else Text("—", style="dim")

        matrix("Detection results · mean FPS on stitched frames", rate)
        baseline = summary.get("baseline")
        if any("gpu_percent" in row["hardware"] for name, row in summary.items() if name != "baseline"):
            # At one frame rate, the lighter detector is the one that loads the GPU less.
            matrix("GPU utilization while measuring", load)
        if baseline:
            detail = "".join(f" · {label} {baseline['hardware'][key]:.0f}%" for label, key in
                             (("GPU", "gpu_percent"), ("decoder", "decoder_percent")) if key in baseline["hardware"])
            self.write(f"Baseline with no detector (decode and stitching only): {baseline['fps']:.2f} FPS{detail}",
                       "1;32")
        evidence = Table(title="Bottleneck evidence", box=box.SIMPLE, header_style="bold cyan")
        evidence.add_column("Model", no_wrap=True)
        evidence.add_column("Precision")
        evidence.add_column("Evidence", style="yellow")
        for case in args.cases:
            row = summary.get(case.name)
            if case.model and row:
                evidence.add_row(case.model.id, case.precision.upper(), row["bottleneck"])
        self.drawn(lambda: self.console.print(evidence))
        for case in args.cases:
            if case.name in args.unavailable:
                self.write(f"Not run: {case.title}: {args.unavailable[case.name]}", "33")
            elif case.name in args.failed:
                self.write(f"Failed: {case.title}: {args.failed[case.name]}", "1;31")
        self.write(f"Report: {report}", "1;36")


CONSOLE = Console()


def run_options(args):
    # The runner ends each run by the wall clock. Stitching is stated on every launch:
    # the detector runs on stitched frames, whatever the game saved.
    result = [f"--game-id={args.game_id}", "--enable-sinks=FAKE", f"--time-limit={bench.NATIVE_TIME_LIMIT_SECONDS}",
              "--options=stitching.enabled=true"]
    if args.start_time is not None:
        result.append(f"--start-time={args.start_time}")
    if args.gpu_type == "amd":
        return result + [f"--options=runtime.amd.gpu_id={args.gpu_id}",
                         f"--options=pipeline.application.perf-measurement-interval-sec={args.perf_interval}"]
    return result + [f"--gpu-id={args.gpu_id}", "--options=playback.realtime=false",
                     "--options=telemetry.enabled=false",
                     "--options=pipeline.application.enable-perf-measurement=1,"
                     f"pipeline.application.perf-measurement-interval-sec={args.perf_interval}"]


def command(args, case, engine=None):
    """The measured launch. A detector case states its inference file, and on NVIDIA
    its engine too, so a detector the game saved cannot stand in for the one being measured."""
    if case.model is None:
        # The saved seam setting, as Program stitches this game.
        if args.gpu_type == "amd":
            return [str(args.binary), "--benchmark-stitching"] + run_options(args)
        return [str(args.runner), "--stitching-calibration-only",
                "--options=pipeline.hmaudio.enable=0,pipeline.hmaudio0.enable=0",
                "--options=pipeline.hmstitcher.show=0"] + run_options(args)
    config = inference_config(args.config_root, case)
    selection = [f"--options=pipeline.primary-gie.config-file={config}"]
    if args.gpu_type == "amd":
        return [str(args.binary), "--benchmark-detection"] + run_options(args) + selection
    engine = engine or configured_path(config, "model-engine-file")
    return [str(args.runner), "--benchmark-detection"] + run_options(args) + selection + [
        f"--options=pipeline.primary-gie.model-engine-file={engine}"]


def one_run_options(args):
    """What every launch of the shared application on AMD is given: NVIDIA's options with AMD's keys.

    The cameras are named, as the application's table asks, and every setting is a word of its own. The
    stitching's own switch is not named: the application's benchmark refuses a game that is not stitched.
    """
    result = [f"--game-id={args.game_id}", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
              f"--time-limit={bench.NATIVE_TIME_LIMIT_SECONDS}"]
    if args.start_time is not None:
        result.append(f"--start-time={args.start_time}")
    return result + [f"--options=runtime.amd.gpu_id={args.gpu_id}", "--options=playback.realtime=false",
                     "--options=telemetry.enabled=false",
                     "--options=pipeline.application.enable-perf-measurement=1",
                     f"--options=pipeline.application.perf-measurement-interval-sec={args.perf_interval}"]


def one_command(args, case):
    """The measured launch by the shared application on AMD (`--shared-graph`). The program is started itself.

    A detector case is the application's detection benchmark with its inference file stated; the baseline is
    the application's stitched playback, the same graph without the detector, with the saved seam setting
    and no sound branch.
    """
    if case.model is None:
        return [str(args.binary), "--stitching-calibration-only", "--options=pipeline.hmaudio.enable=0",
                "--options=pipeline.hmaudio0.enable=0"] + one_run_options(args)
    config = inference_config(args.config_root, case)
    return [str(args.binary), "--benchmark-detection"] + one_run_options(args) + [
        f"--options=pipeline.primary-gie.config-file={config}"]


def one_validate_log(text, case, config):
    """The shared application on AMD: its record and its count, and the application's account of its graph.

    The record of what was measured and the count at the run's end are the AMD launcher's lines, and are read
    as the launcher's are. The graph is the application's, and says of itself what NVIDIA's says: the
    benchmark's mode, its enabled stages and that the run ended well.
    """
    detector = validate_log(text, case, "amd", config)
    if "HSTREAM_PIPELINE_MODE mode=detection-benchmark" not in text:
        raise ValueError("Runtime did not confirm the detection benchmark graph")
    blocks = re.findall(r"Enabled bins:\s*\n((?:  [\w-]+\n)+)", text)
    if not blocks:
        raise ValueError("Runtime did not report its enabled stages")
    if any(set(block.split()) != NVIDIA_STAGES for block in blocks):
        raise ValueError(f"Unexpected stages in benchmark graph: {blocks}")
    if "App run successful" not in text:
        raise ValueError("Runtime did not report successful completion")
    return detector


def validate_baseline(text, backend):
    if backend == "amd":
        if not re.search(r"^HSTREAM_STITCH_BENCHMARK backend=amd source=va-stereo mode=(?!decode )\S+ "
                         r"sink=discard$", text, re.M) or \
                not re.search(r"^HSTREAM_STITCH_BENCHMARK_COMPLETE frames=[1-9]\d*$", text, re.M):
            raise ValueError("AMD runtime did not complete the no-detector baseline")
        return
    # The same graph check as a stitching case; the seam and the stitcher are whatever the game saved.
    bench.validate_graph(text, bench.Case("laplacian"), backend)


def validate_log(text, case, backend, config, engine=None):
    """Require the run's own account of what it measured to match the case."""
    records = set(RECORD.findall(text))
    if len(records) != 1:
        raise ValueError(f"Expected one detector record, found {len(records)}")
    said_backend, _, said_config, said_precision, tiled, _, _, target = records.pop()
    if (said_backend, said_config, said_precision) != (backend, config.name, case.precision):
        raise ValueError(f"Runtime measured {said_backend} {said_config} at {said_precision}, "
                         f"not {backend} {config.name} at {case.precision}")
    if backend == "amd":
        done = re.search(r"^HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=([1-9]\d*) detections=(\d+)$", text, re.M)
        if not done:
            raise ValueError("AMD runtime did not complete the detection case")
        return {"model": target, "tiled": tiled == "1", "frames": int(done[1]), "detections": int(done[2])}
    if "HSTREAM_PIPELINE_MODE mode=detection-benchmark" not in text:
        raise ValueError("Runtime did not confirm the detection benchmark graph")
    blocks = re.findall(r"Enabled bins:\s*\n((?:  [\w-]+\n)+)", text)
    if not blocks:
        raise ValueError("Runtime did not report its enabled stages")
    if any(set(block.split()) != NVIDIA_STAGES for block in blocks):
        raise ValueError(f"Unexpected stages in benchmark graph: {blocks}")
    if engine is not None:
        if os.path.realpath(target) != os.path.realpath(engine):
            raise ValueError(f"Runtime loaded {target}, not the prepared engine {engine}")
    elif not target.endswith(f"_{case.precision}.engine"):
        raise ValueError(f"Runtime engine is not a {case.precision} engine: {target}")
    if "FP16 not supported by platform" in text:
        raise ValueError("TensorRT fell back to FP32; the result would be mislabeled")
    if "App run successful" not in text:
        raise ValueError("Runtime did not report successful completion")
    return {"engine": target, "tiled": tiled == "1"}


def run_case(args, case, repetition, env, calibration):
    out = args.output / f"{case.name}-r{repetition}"
    out.mkdir()
    engine = args.int8_engines.get(case.model.id) if case.precision == "int8" else None
    one = bench.streams_shared_graph(args)
    argv = one_command(args, case) if one else command(args, case, engine)
    CONSOLE.case(case, repetition, args.repetitions)
    result = {"case": case.name, "model": case.model.id if case.model else None, "precision": case.precision,
              "repetition": repetition, "command": argv, "samples": [], "valid": False}

    def validate(text):
        if case.model is None:
            # The shared application's stitched playback on AMD is read as NVIDIA's.
            validate_baseline(text, "nvidia" if one else args.gpu_type)
        elif one:
            result["detector"] = one_validate_log(text, case, inference_config(args.config_root, case))
        else:
            result["detector"] = validate_log(text, case, args.gpu_type, inference_config(args.config_root, case),
                                              engine)
        return 1

    return bench.measure(args, out, argv, env, result, calibration, CONSOLE, validate, CONSOLE.line)


def run_logged(argv, log, env, on_line, silence):
    """Run an owned child to completion, keeping its output and following cancellation.

    A child that writes nothing for `silence` seconds is taken to be stuck and is stopped.
    """
    with log.open("w") as stream:
        process = subprocess.Popen(argv, cwd=REPO, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT, start_new_session=True)
        try:
            with selectors.DefaultSelector() as selector:
                selector.register(process.stdout, selectors.EVENT_READ)
                pending = b""
                heard = time.monotonic()
                while selector.get_map():
                    bench.check_cancelled()
                    CONSOLE.tick()
                    if time.monotonic() - heard > silence:
                        raise ValueError(f"INT8 preparation wrote nothing for {silence:g} seconds")
                    for key, _ in selector.select(timeout=0.25):
                        data = os.read(key.fileobj.fileno(), 65536)
                        heard = time.monotonic()
                        if not data:
                            selector.unregister(key.fileobj)
                        pending += data
                        while b"\n" in pending or (not data and pending):
                            line, _, pending = pending.partition(b"\n")
                            line = line.decode("utf-8", errors="replace")
                            stream.write(line + "\n")
                            on_line(line)
                        stream.flush()
            code = process.wait(timeout=30)
        finally:
            bench.stop_group(process)
            process.stdout.close()
    bench.check_cancelled()
    return code


def prepare_int8(args, model, env):
    """Build this model's INT8 engine from the recording, as Prepare INT8 from recording does."""
    out = args.output / f"int8-{model.id}"
    out.mkdir()
    config = inference_config(args.config_root, Case(model, "int8"))
    argv = [os.environ.get("HSTREAM_INT8_PYTHON") or sys.executable,
            os.environ.get("HSTREAM_INT8_PREPARER") or str(REPO / "scripts/prepare_recording_int8.py"),
            "--cli", str(args.binary), "--builder", str(args.int8_builder), "--assets", str(args.int8_assets),
            "--app-config", str(args.config_root / "ds_hockey_app_config.yaml"), "--detector-config", str(config),
            "--game-id", args.game_id, "--samples", str(args.int8_samples), "--cache", str(args.int8_cache)]
    (out / "command.json").write_text(json.dumps(argv, indent=2) + "\n")
    ready = []

    def on_line(line):
        stage = re.fullmatch(r"HSTREAM_INT8_PREPARATION stage=(\w+)", line)
        sample = re.match(r"HSTREAM_INT8_SAMPLE completed=(\d+) total=(\d+)", line)
        played = re.match(r"HSTREAM_PROGRESS .*\beta_ns=(\d+) .*\bfraction=([0-9.]+)", line)
        if stage:
            CONSOLE.recording()
            CONSOLE.prepare(model, INT8_STAGES.get(stage[1], stage[1]))
        elif sample:
            # The pass takes as long as the recording; a log gets every eighth of it.
            done, total = int(sample[1]), int(sample[2])
            CONSOLE.prepare(model, f"{INT8_STAGES['sampling']}: {done}/{total}",
                            quiet=done != total and done % max(1, total // 8) != 0)
        elif played:
            CONSOLE.recording(min(1.0, float(played[2])), int(played[1]) / 1e9)
        elif line.startswith("HSTREAM_INT8_READY "):
            ready.append(json.loads(line.split(" ", 1)[1]))

    CONSOLE.prepare(model, "starting")
    try:
        code = run_logged(argv, out / "prepare.log", env, on_line, args.prepare_timeout)
    finally:
        # The sampling pass claims the private copy as a measured run does.
        bench.release_private_copy(args.game)
    if code or len(ready) != 1:
        lines = (out / "prepare.log").read_text().splitlines()
        detail = next((line for line in reversed(lines) if line.startswith("INT8 preparation failed")),
                      f"INT8 preparation exited with status {code}")
        if "No module named" in detail:
            detail += " (install onnx, onnxruntime, numpy and opencv-python-headless, or set HSTREAM_INT8_PYTHON)"
        raise ValueError(f"{detail}; see {out / 'prepare.log'}")
    engine = Path(str(ready[0].get("engine", ""))) if isinstance(ready[0], dict) else Path()
    if not engine.is_file() or not engine.stat().st_size:
        raise ValueError(f"INT8 preparation published no engine: {engine}")
    return engine


def resolve_int8(args, env):
    """Find each model's INT8 engine, preparing the ones that do not exist yet."""
    models = [case.model for case in args.cases if case.precision == "int8" and case.name not in args.unavailable]
    if not models:
        return
    runtime = bench.query([str(args.binary), "--tensorrt-runtime-info"], 120, env) or ""
    runtime = next((line for line in runtime.splitlines() if line.startswith("HSTREAM_TENSORRT_RUNTIME ")), "")
    if not runtime:
        # Not a missing engine: the build cannot say what it would load one for.
        for model in models:
            error = "the CLI did not report its TensorRT runtime and GPU"
            args.failed[Case(model, "int8").name] = f"INT8 preparation: {error}"
            CONSOLE.prepared(model, error=error)
        return
    args.tensorrt_runtime = runtime
    for model in models:
        bench.check_cancelled()
        name = Case(model, "int8").name
        config = inference_config(args.config_root, Case(model, "int8"))
        try:
            engine = prepared_int8(args.int8_cache, source_sha256(config), runtime, args.game_id)
            if engine is None:
                # An engine built at the bundled path, by legacy calibration or by hand.
                bundled = bench.query([str(args.binary), "--resolve-engine-path",
                                       str(configured_path(config, "model-engine-file"))], 120, env)
                if bundled and Path(bundled).is_file() and Path(bundled).stat().st_size:
                    engine = Path(bundled)
            built = engine is None
            if built:
                if not args.prepare_int8:
                    args.unavailable[name] = "no prepared INT8 engine for this model and GPU (--no-prepare-int8)"
                    CONSOLE.skip(Case(model, "int8"))
                    continue
                missing = [str(p) for p in (args.int8_builder, args.int8_assets) if not p.is_file()]
                if missing:
                    raise ValueError(f"INT8 preparation needs {' and '.join(missing)}; run with --build")
                engine = prepare_int8(args, model, env)
            args.int8_engines[model.id] = str(engine)
            CONSOLE.prepared(model, engine, built=built)
        except bench.Cancelled:
            raise
        except (ValueError, OSError, subprocess.SubprocessError) as error:
            args.failed[name] = f"INT8 preparation: {error}"
            CONSOLE.prepared(model, error=error)


def bottleneck(fps, ceiling, hardware, baseline=None):
    gpu = hardware.get("gpu_percent")
    if ceiling <= 0:
        return "Unknown: no valid no-detector baseline"
    if fps >= ceiling * 0.95:
        text = "At the no-detector baseline: decode and stitching limit this case, not the detector"
        idle = (baseline or {}).get("gpu_percent")
        # The frame rate cannot rank detectors here; the load they add can.
        return text + (f"; GPU {gpu:.0f}% against {idle:.0f}% without it" if gpu is not None and idle is not None
                       else "")
    if gpu is None:
        return "Below the no-detector baseline; GPU utilization was not measured, so the limit is unresolved"
    if gpu >= 90:
        return "GPU limited with the detector added; compute vs memory bandwidth unresolved"
    return "Below the no-detector baseline with GPU headroom; CPU, parsing or synchronization needs profiling"


def write_report(args, runs, metadata):
    summary = {}
    for case in args.cases:
        measured = [r for r in runs if r["case"] == case.name and r["valid"]]
        if not measured:
            continue
        fps = [r["fps"] for r in measured]
        keys = set().union(*(r["hardware"].keys() for r in measured))
        summary[case.name] = {"fps": statistics.mean(fps), "min_fps": min(fps), "max_fps": max(fps),
                              "runs": len(measured), "detector": measured[-1].get("detector"), "hardware": {
                                  k: statistics.mean(r["hardware"][k] for r in measured if k in r["hardware"])
                                  for k in sorted(keys)}}
    baseline = summary.get("baseline", {})
    ceiling = baseline.get("fps", 0)

    def counter(row, key, unit=""):
        return f"{row['hardware'][key]:.0f}{unit}" if key in row.get("hardware", {}) else "—"

    lines = ["# Detection benchmark", "",
             f"Game: `{args.game_id}`. Host: `{platform.node()}`. Status: **{metadata.get('status', 'running')}**.",
             f"GPU: **{metadata.get('gpu_name', 'unavailable')}** ({args.gpu_type}). "
             f"Baseline with no detector (decode and stitching only): **{ceiling:.2f} FPS**, "
             f"GPU {counter(baseline, 'gpu_percent', '%')}, "
             f"decoder {counter(baseline, 'decoder_percent', '%')}, {counter(baseline, 'power_w', ' W')}.", "",
             f"Pipeline: `{pipeline.line(stages(args.gpu_type)).plain}`. {pipeline.LEGEND[:1].upper()}"
             f"{pipeline.LEGEND[1:]}.", "",
             "| Model | Precision | FPS | Run range | % of baseline | vs FP32 | GPU | Power | "
             "Added ms/frame | Evidence |",
             "|---|---|---:|---:|---:|---:|---:|---:|---:|---|"]
    for case in args.cases:
        row = summary.get(case.name)
        if not case.model or not row:
            continue
        row["bottleneck"] = bottleneck(row["fps"], ceiling, row["hardware"], baseline.get("hardware"))
        reference = summary.get(Case(case.model, "fp32").name)
        versus = f"{100 * (row['fps'] / reference['fps'] - 1):+.1f}%" if reference and reference["fps"] else "—"
        # The difference of the two frame periods, not an isolated inference time.
        added = f"{1000 / row['fps'] - 1000 / ceiling:.2f}" if ceiling else "—"
        percentage = f"{100 * row['fps'] / ceiling:.1f}%" if ceiling else "—"
        lines.append(f"| {case.model.id} | {case.precision.upper()} | {row['fps']:.2f} | "
                     f"{row['min_fps']:.2f}–{row['max_fps']:.2f} | {percentage} | {versus} | "
                     f"{counter(row, 'gpu_percent', '%')} | {counter(row, 'power_w', ' W')} | {added} | "
                     f"{row['bottleneck']} |")
    lines.append("")
    lines += [f"- `{model.id}`: {model.label}" for model in args.model_list]
    skipped = [f"- Not run: {case.title}: {args.unavailable[case.name]}" for case in args.cases
               if case.name in args.unavailable]
    skipped += [f"- Failed: {case.title}: {args.failed[case.name]}" for case in args.cases if case.name in args.failed]
    if skipped:
        lines += [""] + skipped
    if args.int8_engines:
        lines += [""] + [f"- INT8 engine for `{model}`: `{engine}`" for model, engine in args.int8_engines.items()]
    one = bench.streams_shared_graph(args)
    amd = args.gpu_type == "amd" and not one
    lines += ["", bench.run_sentence(args) + " Engine or model compilation happens before the first frame and is "
              "outside the measurement. Case order reverses on alternate repetitions.", "",
              ("AMD reads synchronized camera pairs through the Program VA readers, stitches each with the saved HIP "
               "stitcher and runs the MIGraphX detector on every panorama; the detections are discarded. "
               "MIGraphX compiles FP32 or FP16 only." if amd else
               "The shared application on AMD (`hstream-cli-one`) runs its unpaced stitched playback with the "
               "MIGraphX detector on every stitched frame, into the sink that discards. The rink filter, tracker, "
               "play tracker and crop are off. MIGraphX compiles FP32 or FP16 only. This is another graph than the "
               "AMD launcher's benchmark, which is a loop of its own over raw pairs: the two programs' numbers are "
               "not comparable." if one else
               "NVIDIA runs the unpaced stitching-only graph with primary inference on every stitched frame and a "
               "fake sink. The rink filter, tracker, play tracker, crop and analytics are off."),
              "Every case decodes both cameras and stitches them, because the detector runs on the stitched "
              "panorama. The baseline is that same graph without the detector, with the saved seam "
              "setting. A case at the baseline is limited by decode and stitching: its frame rate says nothing about "
              "how much faster the detector could run, and the GPU utilization and power columns are what separate "
              "such cases. Those are means over the measured window, where the platform reports them. Added "
              "ms/frame is the difference of the two frame periods; stages overlap on the GPU, so it is not an "
              "isolated inference time.", "",
              "`metadata.json` records hardware, build and configuration fingerprints, source formats and the "
              "inference files measured. Each run retains its command, log, timestamped FPS and the detector record "
              "the runtime printed. The recording is linked into a private snapshot; original calibration files are "
              "copied with timestamps. No source recording or calibration is intentionally modified."]
    (args.output / "summary.json").write_text(json.dumps({"metadata": metadata, "summary": summary, "runs": runs},
                                                         indent=2) + "\n")
    (args.output / "REPORT.md").write_text("\n".join(lines) + "\n")
    return summary


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game-id", required=True)
    parser.add_argument("--games-root", type=Path,
                        default=Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos"))))
    parser.add_argument("--runner", type=Path, help="run.sh beside this build's bazel-bin")
    bench.add_shared_graph_option(parser)
    parser.add_argument("--build", action="store_true", help="build in a host-specific cache before running")
    parser.add_argument("--bazel", default=os.environ.get("BAZEL", "bazelisk"))
    cache = Path(os.environ.get("XDG_CACHE_HOME", str(Path.home() / ".cache")))
    parser.add_argument("--build-root", type=Path, default=cache / "hstream-stitching-benchmark" / platform.node())
    parser.add_argument("--output", type=Path, help="new directory for the private snapshot and reports")
    parser.add_argument("--models", default=",".join(DEFAULT_MODELS),
                        help="comma-separated hstream_ui.detector_models ids, or all (default: %(default)s)")
    parser.add_argument("--precisions", default=",".join(PRECISIONS),
                        help="comma-separated subset of %(default)s")
    parser.add_argument("--seconds", type=float, default=60,
                        help="wall seconds per run, from its first frame; the first quarter is warmup (default: 60)")
    parser.add_argument("--repetitions", type=int, default=3)
    parser.add_argument("--perf-interval", type=int, default=1, help="FPS sampling interval")
    parser.add_argument("--timeout", type=float, default=3600,
                        help="maximum wall seconds per run, engine building included")
    parser.add_argument("--prepare-timeout", type=float, default=3600,
                        help="seconds an INT8 preparation may go without writing anything (default: 3600)")
    parser.add_argument("--start-time", help="HH:MM:SS[.mmm]; otherwise inherit the game's playback start")
    parser.add_argument("--gpu-id", type=int, default=0)
    parser.add_argument("--no-prepare-int8", dest="prepare_int8", action="store_false",
                        help="measure INT8 only where an engine is already prepared")
    parser.add_argument("--int8-samples", type=int, help="stitched frames for a new INT8 preparation "
                        "(default: hstream_ui.int8_preparation.samples)")
    tensorrt = Path(os.environ.get("HSTREAM_TENSORRT_CACHE_DIR", str(Path.home() / ".hstream/tensorrt")))
    parser.add_argument("--int8-cache", type=Path, default=tensorrt / "recording-int8",
                        help="where recording INT8 preparations are kept")
    args = parser.parse_args(argv)
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", args.game_id):
        parser.error("GAME_ID must be a single game directory name")
    if (args.repetitions < 1 or args.perf_interval < 1 or not 0 < args.seconds < args.timeout or
            args.prepare_timeout <= 0 or args.gpu_id < 0):
        parser.error("repetitions and prepare-timeout must be positive, seconds positive and below timeout, and "
                     "GPU ID nonnegative")
    args.warmup = bench.WARMUP_FRACTION * args.seconds
    if args.build and args.runner:
        parser.error("Use either --build or --runner")
    args.gpu_type = bench.gpu_type(os.environ.get("GPU_TYPE"))
    # A --build runtime links this checkout's configs, so the catalog can be read before building.
    args.config_root = Path(os.environ.get("HM_CONFIG_ROOT") or
                            (args.runner.resolve().parent if args.runner else REPO) / "configs").resolve()
    args.model_list = select(catalog(args.config_root), args.models, "detector model")
    precisions = select(PRECISIONS, args.precisions, "precision")
    if args.int8_samples is None:
        preparation = bench.load_yaml(args.config_root / "baseline.yaml").get("hstream_ui", {}).get("int8_preparation")
        args.int8_samples = preparation.get("samples") if isinstance(preparation, dict) else None
    if not isinstance(args.int8_samples, int) or not 16 <= args.int8_samples <= 256:
        parser.error("--int8-samples, or the baseline's hstream_ui.int8_preparation.samples, must be 16..256")
    args.cases, args.unavailable = plan(args.model_list, precisions, args.gpu_type, args.config_root, args.gpu_id)
    args.failed, args.int8_engines = {}, {}
    int8 = args.gpu_type == "nvidia" and args.prepare_int8 and any(
        case.precision == "int8" and case.name not in args.unavailable for case in args.cases)
    args.runner = (bench.build_runtime(args, prepare_stitching=True, prepare_detection=True,
                                       targets=INT8_TARGETS if int8 else ())
                   if args.build else args.runner or REPO / "run.sh").resolve()
    bin_root = args.runner.parent / "bazel-bin"
    binary = bin_root / "src/apps/hstream-cli" / bench.cli_name(args)
    if not binary.is_file():
        parser.error(f"Build {bench.cli_name(args)} first: missing {binary}")
    args.binary = binary
    args.int8_builder = Path(os.environ.get("HSTREAM_INT8_BUILDER") or
                             bin_root / "src/apps/int8-calib-builder/int8-calib-builder")
    args.int8_assets = bin_root / "src/apps/hstream-assets/hstream-assets"
    bench.check_backend(binary, args.gpu_type)
    source = (args.games_root / args.game_id).resolve()
    args.output = (args.output or Path.home() / "benchmarks" /
                   f"detection-{args.game_id}-{platform.node()}-{time.strftime('%Y%m%d-%H%M%S')}").resolve()
    if args.output == source or source in args.output.parents:
        parser.error("Place benchmark output outside the source game")
    args.output.mkdir(parents=True, exist_ok=False)
    args.game = args.output / "games" / args.game_id
    playlists, original = bench.snapshot_game(source, args.game)
    args.gpu_name = bench.gpu_name(args.gpu_id) if args.gpu_type == "nvidia" else f"AMD GPU {args.gpu_id}"
    if bench.streams_shared_graph(args):
        # The baseline, a plain stitched playback, says no device record: the host's one AMD display device.
        args.gpu_name, args.amd_device = bench.host_amd_device(args.gpu_id)
    formats = [bench.video_info(args.game / playlist[0]) for playlist in playlists]
    env = bench.run_environment(args.output / "games", args.config_root)
    measured = {case.name: inference_config(args.config_root, case) for case in args.cases[1:]
                if case.name not in args.unavailable}
    metadata = {"status": "running", "host": platform.node(), "platform": platform.platform(),
                "runner": str(args.runner), "binary": str(binary.resolve()), "binary_sha256": bench.digest(binary),
                "source_game": str(source), "source_formats": formats, "original_state": original,
                "gpu_name": args.gpu_name, "gpu_type": args.gpu_type,
                "models": [vars(model) for model in args.model_list],
                "inference_configs": {name: str(path) for name, path in measured.items()},
                "git_head": bench.query(["git", "-C", str(REPO), "rev-parse", "HEAD"]),
                "git_diff": bench.query(["git", "-C", str(REPO), "diff", "--", "MODULE.bazel"]),
                "nvidia": bench.query(["nvidia-smi", "-q"]) if args.gpu_type == "nvidia" else None,
                "power_mode": bench.query(["nvpmodel", "-q"]) if args.gpu_type == "nvidia" else None,
                "config_root": str(args.config_root),
                "settings": {k: str(v) if isinstance(v, Path) else v for k, v in vars(args).items()
                             if k not in ("cases", "model_list")}}
    configs = [args.config_root / "baseline.yaml", args.config_root / "ds_hockey_app_config.yaml",
               Path.home() / ".config/hstream-ui/defaults.yaml", Path.home() / ".hstream/hstream.yaml",
               *sorted(set(measured.values()))]
    metadata["config_hashes"] = {str(p): bench.digest(p) for p in configs if p.is_file()}
    saved_configs = args.output / "configuration"
    saved_configs.mkdir()
    for index, p in enumerate(configs):
        if p.is_file():
            shutil.copy2(p, saved_configs / f"{index}-{p.name}")
    metadata["canvas_provenance"] = (args.game / "_hockeymon/stitching_canvas_provenance").read_text()
    plugin = bin_root / "src/gst-plugins/gst-videoprep/libnvdsgst_videoprep.so"
    runtime_files = {str(p): bench.digest(p) for p in ((binary,) if args.gpu_type == "amd" else
                                                       (binary, plugin, args.runner)) if p.is_file()}
    metadata["runtime_hashes"] = runtime_files
    (args.output / "metadata.json").write_text(json.dumps(metadata, indent=2) + "\n")
    calibration = bench.fingerprints(args.game / "_hockeymon", bench.CALIBRATION_PATTERNS)

    def unchanged():
        if {str(p): bench.digest(p) for p in configs if p.is_file()} != metadata["config_hashes"]:
            raise ValueError("Configuration changed during the benchmark; rerun with stable settings")
        if {p: bench.digest(Path(p)) for p in runtime_files} != runtime_files:
            raise ValueError("Runtime build changed during the benchmark")

    runs = []
    try:
        with CONSOLE.watch(args, args.cases):
            resolve_int8(args, env)
            metadata["int8_engines"] = dict(args.int8_engines)
            metadata["tensorrt_runtime"] = getattr(args, "tensorrt_runtime", None)
            for repetition in range(1, args.repetitions + 1):
                for case in args.cases if repetition % 2 else list(reversed(args.cases)):
                    bench.check_cancelled()
                    if case.name in args.unavailable or case.name in args.failed:
                        continue
                    unchanged()
                    try:
                        runs.append(run_case(args, case, repetition, env, calibration))
                    except bench.Cancelled:
                        raise
                    except (ValueError, OSError, subprocess.SubprocessError) as error:
                        # One engine that cannot be built or loaded does not end the other cases.
                        args.failed[case.name] = str(error) or type(error).__name__
                        saved = args.output / f"{case.name}-r{repetition}/result.json"
                        runs.append(json.loads(saved.read_text()) if saved.is_file() else {
                            "case": case.name, "repetition": repetition, "valid": False,
                            "error": args.failed[case.name]})
                    if "gpu_name" in runs[-1]:
                        metadata["gpu_name"] = args.gpu_name = runs[-1]["gpu_name"]
                    unchanged()
                    write_report(args, runs, metadata)
            metadata["status"] = "failed" if args.failed else "complete"
    except BaseException as error:
        metadata["status"] = "failed"
        metadata["error"] = str(error) or type(error).__name__
        write_report(args, runs, metadata)
        raise
    finally:
        metadata["unavailable"], metadata["failed"] = dict(args.unavailable), dict(args.failed)
        (args.output / "metadata.json").write_text(json.dumps(metadata, indent=2) + "\n")
        same = bench.fingerprints(source / "_hockeymon", bench.STATE_PATTERNS) == original
        (args.output / "original-state-check.json").write_text(json.dumps({"unchanged": same}) + "\n")
        if not same:
            print("Source calibration changed during the suite; inspect original-state-check.json", file=sys.stderr)
    CONSOLE.summary(write_report(args, runs, metadata), args.output / "REPORT.md", args)
    return 1 if args.failed else 0


def cli(argv=None):
    """Run the suite under the cancellation handlers and return the command's exit status."""
    try:
        with bench.cancellation_handlers():
            return main(argv)
    except bench.Cancelled as error:
        status, notice = 128 + error.number, str(error)
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        status, notice = 1, str(error)
    try:
        Console(sys.stderr).write(notice, "1;31")
    except (OSError, bench.Cancelled):
        pass
    # A terminal that has gone cannot take what is still buffered for it. Left alone,
    # the interpreter's last flush fails and replaces the status with 120.
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.flush()
        except (AttributeError, OSError, ValueError):
            try:
                os.dup2(os.open(os.devnull, os.O_WRONLY), stream.fileno())
            except (AttributeError, OSError, ValueError):
                pass
    return status


if __name__ == "__main__":
    raise SystemExit(cli())
