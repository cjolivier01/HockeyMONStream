#!/usr/bin/env python3
"""Measure the current stitching build on a private copy of a calibrated recording."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import csv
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
import subprocess
import sys
import threading
import time

import yaml

REPO = Path(__file__).resolve().parents[1]
MODES = ("laplacian", "alpha", "gpu-hard-seam")
PERF = re.compile(r"([0-9]+(?:\.[0-9]+)?)\s+\(([0-9]+(?:\.[0-9]+)?)\)")
STATE_PATTERNS = (
    "config.yaml", "*.pto", "mapping_*.tif", "seam_file.png", "stitching_*",
    "left.png", "right.png", "panorama.tif", "s.png", "rink_mask*.png",
)
# The generation receipt rebinds inode/ctime identities after a private copy.
# Compare the actual maps, seam and canvas provenance instead of that receipt.
CALIBRATION_PATTERNS = ("mapping_*.tif", "seam_file.png", "stitching_canvas_provenance")
CANCEL_SIGNAL = None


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

    previous = {number: signal.signal(number, requested) for number in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP)}
    try:
        yield
    finally:
        for number, handler in previous.items():
            signal.signal(number, handler)


class Console:
    def __init__(self, stream=None):
        self.stream = stream if stream is not None else sys.stdout
        self.color = self.stream.isatty() and "NO_COLOR" not in os.environ and os.environ.get("TERM") != "dumb"
        self.round = self.mode = None

    def styled(self, text, color):
        return f"\033[{color}m{text}\033[0m" if self.color else text

    def write(self, text="", color=None):
        print(self.styled(text, color) if color else text, file=self.stream, flush=True)

    def case(self, case, repetition, repetitions):
        if repetition != self.round:
            self.write(f"\nRound {repetition} of {repetitions}", "1;36")
            self.round, self.mode = repetition, None
        if case.mode != self.mode:
            self.write(f"  {mode_title(case.mode)}", "1")
            self.mode = case.mode
        self.write("    Measuring source/decode baseline..." if case.mode == "decode" else
                   f"    Measuring minimize blend {'on' if case.minimize else 'off'}...")

    def summary(self, summary, report):
        self.write("\nStitching results", "1;36")
        self.write("  " + f"{'Seam':<15}{'Minimize off':>16}{'Minimize on':>16}{'On vs off':>13}", "1")
        for mode in MODES:
            off = summary.get(Case(mode, False).name)
            on = summary.get(Case(mode, True).name)
            def rate(row):
                return f"{row['fps']:.2f} FPS" if row else "—"
            change = f"{100 * (on['fps'] / off['fps'] - 1):+.1f}%" if off and on and off['fps'] else "—"
            self.write("  " + f"{mode_title(mode):<15}{rate(off):>16}{rate(on):>16}{change:>13}")
        if "decode" in summary:
            self.write(f"\n  Source/decode baseline: {summary['decode']['fps']:.2f} FPS per camera", "1;32")
        self.write("\nBottleneck evidence", "1;36")
        for mode in MODES:
            for minimize in (False, True):
                row = summary.get(Case(mode, minimize).name)
                if row:
                    self.write(f"  {mode_title(mode)}, minimize {'on' if minimize else 'off'}: {row['bottleneck']}", "33")
        self.write(f"\nReport: {report}", "1;36")


def mode_title(mode):
    return {"laplacian": "Laplacian", "alpha": "Alpha", "gpu-hard-seam": "Hard seam", "decode": "Source baseline"}[mode]


CONSOLE = Console()


@dataclass(frozen=True)
class Case:
    mode: str
    minimize: bool = False

    @property
    def name(self):
        return "decode" if self.mode == "decode" else f"{self.mode}-minimize-{'on' if self.minimize else 'off'}"


def cases():
    return [Case("decode")] + [Case(mode, minimize) for mode in MODES for minimize in (False, True)]


def digest(path):
    value = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(chunk)
    return value.hexdigest()


def fingerprints(directory, patterns):
    return {p.name: {"sha256": digest(p), "size": p.stat().st_size, "mtime_ns": p.stat().st_mtime_ns}
            for p in sorted({p for pattern in patterns for p in directory.glob(pattern) if p.is_file()})}


def query(command, timeout=10):
    try:
        result = subprocess.run(command, capture_output=True, text=True, timeout=timeout)
        return result.stdout.strip() if result.returncode == 0 else None
    except (OSError, subprocess.TimeoutExpired):
        return None


def build_runtime(args):
    """Keep host-specific binaries and launch links out of a shared checkout."""
    key = hashlib.sha256(str(REPO).encode()).hexdigest()[:16]
    root = args.build_root.expanduser().resolve()
    runtime = root / "runtimes" / key
    runtime.mkdir(parents=True, exist_ok=True)
    flags = ["--config=opt"]
    if Path("/etc/nv_tegra_release").exists():
        flags.append("--config=jetson")
    elif platform.machine() in ("aarch64", "arm64"):
        flags.append("--config=arm64")
    else:
        flags.append("--cpu=k8")
    jobs = os.environ.get("BAZEL_JOBS", "")
    if jobs:
        flags.append(f"--jobs={jobs}")
    argv = shlex.split(args.bazel) + [f"--output_user_root={root}", "build"] + flags
    argv += [f"--symlink_prefix={runtime}/bazel-", "//src/apps/hstream-cli:hstream-cli"]
    CONSOLE.write("Building the native release CLI", "1;36")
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
    shutil.copy2(REPO / "run.sh", runtime / "run.sh")
    for name in ("configs", "scripts"):
        link = runtime / name
        if link.is_symlink() and link.resolve() == (REPO / name).resolve():
            continue
        link.symlink_to(REPO / name, target_is_directory=True)
    (runtime / "build-command.json").write_text(json.dumps(argv, indent=2) + "\n")
    return runtime / "run.sh"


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
    if output is None:
        raise ValueError(f"ffprobe failed: {path}")
    streams = json.loads(output).get("streams", [])
    if not streams:
        raise ValueError(f"No video stream: {path}")
    return streams[0]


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
            "stitch-input-width": sizes[index][0], "stitch-input-height": sizes[index][1],
            "camera-fps-n": rate.numerator, "camera-fps-d": rate.denominator,
        }
    return {"pipeline": pipeline, "stitching": {"enabled": False}}


def command(args, case, overlay):
    result = [str(args.runner), f"--game-id={args.game_id}", "--stitching-calibration-only",
              "--enable-sinks=FAKE", f"--time-limit={args.seconds}", f"--gpu-id={args.gpu_id}",
              "--options=playback.realtime=false", "--options=telemetry.enabled=false",
              "--options=pipeline.hmaudio.enable=0,pipeline.hmaudio0.enable=0",
              "--options=pipeline.application.enable-perf-measurement=1,pipeline.application.perf-measurement-interval-sec=1",
              "--options=pipeline.hmstitcher.show=0"]
    if args.start_time is not None:
        result.append(f"--start-time={args.start_time}")
    if case.mode == "decode":
        result += [f"--settings-overlay={overlay}", "--options=stitching.enabled=false"]
    else:
        result += [f"--stitcher-blend-mode={case.mode}", "--options=stitching.enabled=true",
                   f"--options=stitching.minimize_blend={'true' if case.minimize else 'false'}"]
    return result


def parse_perf(line):
    if "**PERF:" not in line:
        return []
    # Progress, speed and ETA fields are deliberately outside the PERF columns.
    return [float(match[0]) for match in PERF.findall(line.split("|", 1)[0])]


def steady_samples(samples, warmup):
    first = next((i for i, r in enumerate(samples) if r["fps"] and all(v > 0 for v in r["fps"])), None)
    if first is None:
        return []
    start = samples[first]["elapsed"] + warmup
    # Only startup zeros are discarded. Zeros inside the window represent
    # decoder/I/O stalls and must remain part of the throughput measurement.
    return [r for r in samples[first:-1] if r["elapsed"] >= start]


def validate_log(text, case):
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


def stop_group(process):
    # The benchmark created this session. Never signal other games or launches.
    try:
        os.killpg(process.pid, signal.SIGINT)
    except ProcessLookupError:
        pass
    try:
        process.wait(timeout=30)
    except subprocess.TimeoutExpired:
        pass
    try:
        os.killpg(process.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    process.wait(timeout=5)


class Telemetry:
    def __init__(self, directory, gpu_id):
        self.directory, self.gpu_id = directory, gpu_id
        self.samples, self.process, self.thread = [], None, None

    def start(self):
        if Path("/etc/nv_tegra_release").exists() and shutil.which("tegrastats"):
            self.kind = "tegrastats"
            argv = ["tegrastats", "--interval", "500"]
        elif shutil.which("nvidia-smi"):
            self.kind = "nvidia-smi"
            fields = "utilization.gpu,utilization.decoder,utilization.memory,power.draw,clocks.current.sm,clocks.current.video,temperature.gpu"
            argv = ["nvidia-smi", f"--id={self.gpu_id}", f"--query-gpu={fields}",
                    "--format=csv,noheader,nounits", "--loop-ms=500"]
        else:
            self.kind = "unavailable"
            return
        self.process = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.thread = threading.Thread(target=self.read, daemon=True)
        self.thread.start()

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
                self.samples.append(sample)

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
        (self.directory / "hardware.json").write_text(json.dumps({"provider": self.kind, "samples": self.samples}, indent=2))


def run_case(args, case, repetition, env, overlay, calibration):
    out = args.output / f"{case.name}-r{repetition}"
    out.mkdir()
    argv = command(args, case, overlay)
    run_env = dict(env, GST_DEBUG_DUMP_DOT_DIR=str(out))
    CONSOLE.case(case, repetition, args.repetitions)
    result = {"case": case.name, "mode": case.mode, "minimize_blend": case.minimize,
              "repetition": repetition, "command": argv, "samples": [], "valid": False}
    telemetry = Telemetry(out, args.gpu_id)
    process = None
    began = time.monotonic()
    error = None
    try:
        telemetry.start()
        with (out / "stdout.log").open("w") as log, (out / "events.jsonl").open("w") as events:
            process = subprocess.Popen(argv, cwd=args.runner.parent, env=run_env, stdout=subprocess.PIPE,
                                       stderr=subprocess.STDOUT, start_new_session=True)
            with selectors.DefaultSelector() as selector:
                selector.register(process.stdout, selectors.EVENT_READ)
                pending = b""
                while selector.get_map():
                    check_cancelled()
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
                            fps = parse_perf(line)
                            if fps:
                                result["samples"].append({"elapsed": elapsed, "fps": fps})
                        log.flush()
                        events.flush()
            result["returncode"] = process.wait(timeout=30)
        check_cancelled()
        if result["returncode"]:
            raise ValueError(f"Runtime exited with status {result['returncode']}")
        text = (out / "stdout.log").read_text()
        validate_log(text, case)
        steady = steady_samples(result["samples"], args.warmup)
        if len(steady) < 3:
            raise ValueError("Fewer than three steady FPS samples; increase --seconds or reduce --warmup")
        columns = 2 if case.mode == "decode" else 1
        if any(len(r["fps"]) != columns for r in steady):
            raise ValueError(f"Expected {columns} FPS columns")
        result["steady_samples"] = steady
        result["fps_per_source"] = [statistics.mean(r["fps"][i] for r in steady) for i in range(columns)]
        result["fps"] = min(result["fps_per_source"])
        low, high = began + steady[0]["elapsed"], began + steady[-1]["elapsed"]
        hardware = [r for r in telemetry.samples if low <= r["timestamp"] <= high]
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
            stop_group(process)
            process.stdout.close()
        telemetry.close()
        result["wall_seconds"] = time.monotonic() - began
        (out / "result.json").write_text(json.dumps(result, indent=2) + "\n")
    if error is not None:
        raise error
    CONSOLE.write(f"    Result: {result['fps']:.2f} FPS", "32")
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
    for case in cases():
        measured = [r for r in runs if r["case"] == case.name and r["valid"]]
        if not measured:
            continue
        fps = [r["fps"] for r in measured]
        keys = set().union(*(r["hardware"].keys() for r in measured))
        summary[case.name] = {"fps": statistics.mean(fps), "min_fps": min(fps), "max_fps": max(fps),
                              "runs": len(measured), "hardware": {
                                  k: statistics.mean(r["hardware"][k] for r in measured if k in r["hardware"])
                                  for k in sorted(keys)}}
    ceiling = summary.get("decode", {}).get("fps", 0)
    lines = ["# Stitching benchmark", "", f"Game: `{args.game_id}`. Host: `{platform.node()}`. Status: **{metadata.get('status', 'running')}**.", "",
             f"Source/decode baseline: **{ceiling:.2f} FPS per camera** (slower camera, never the sum).", "",
             "| Seam | Minimize blend | FPS | Run range | % of source baseline | Evidence |",
             "|---|---|---:|---:|---:|---|"]
    for case in cases()[1:]:
        if case.name not in summary:
            continue
        row = summary[case.name]
        same_rate = len({Fraction(f["r_frame_rate"]) for f in metadata["source_formats"]}) == 1
        row["bottleneck"] = (bottleneck(row["fps"], ceiling, row["hardware"]) if same_rate else
                             "Mixed source clocks: compare per-camera rates separately")
        percentage = 100 * row["fps"] / ceiling if ceiling else 0
        lines.append(f"| {case.mode} | {'on' if case.minimize else 'off'} | {row['fps']:.2f} | "
                     f"{row['min_fps']:.2f}–{row['max_fps']:.2f} | {percentage:.1f}% | {row['bottleneck']} |")
    lines += ["", f"Each run processes {args.seconds} seconds of video; the first {args.warmup:g} wall seconds "
              "after the first positive FPS sample and the final sample are excluded. Case order reverses on alternate repetitions.", "",
              "Only Stitching Calibration runs, with unpaced fake sinks and audio/telemetry disabled. "
              "Precision, panorama geometry, blend levels and feather width inherit the saved game and normal configuration layers.", "",
              "The source baseline retains decoding, source conversion and muxing. It uses complete camera playlists "
              "but omits stereo alignment trims. Mixed frame rates require interpreting per-camera rates separately. "
              "It is not an isolated decoder microbenchmark. High GPU utilization does not distinguish compute from memory bandwidth; "
              "missing counters are unknown, not zero. Jetson decoder clocks alone do not prove decoder saturation.", "",
              "`metadata.json` records hardware, build/config fingerprints and source formats. Each run retains its command, "
              "log, timestamped FPS, hardware samples and pipeline DOT graphs. The recording is linked into a private snapshot; "
              "original calibration files are copied with timestamps. No source recording or calibration is intentionally modified."]
    (args.output / "summary.json").write_text(json.dumps({"metadata": metadata, "summary": summary, "runs": runs}, indent=2) + "\n")
    (args.output / "REPORT.md").write_text("\n".join(lines) + "\n")
    return summary


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game-id", required=True)
    parser.add_argument("--games-root", type=Path, default=Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos"))))
    parser.add_argument("--runner", type=Path, help="run.sh beside this build's bazel-bin")
    parser.add_argument("--build", action="store_true", help="build in a host-specific cache before running")
    parser.add_argument("--bazel", default=os.environ.get("BAZEL", "bazelisk"))
    cache = Path(os.environ.get("XDG_CACHE_HOME", str(Path.home() / ".cache")))
    parser.add_argument("--build-root", type=Path, default=cache / "hstream-stitching-benchmark" / platform.node())
    parser.add_argument("--output", type=Path, help="new directory for the private snapshot and reports")
    parser.add_argument("--seconds", type=int, default=60, help="video seconds per case (default: 60)")
    parser.add_argument("--repetitions", type=int, default=3)
    parser.add_argument("--warmup", type=float, default=5, help="wall seconds discarded after first output")
    parser.add_argument("--timeout", type=float, default=3600, help="maximum wall seconds per run")
    parser.add_argument("--start-time", help="HH:MM:SS[.mmm]; otherwise inherit the game's playback start")
    parser.add_argument("--gpu-id", type=int, default=0)
    args = parser.parse_args(argv)
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", args.game_id):
        parser.error("GAME_ID must be a single game directory name")
    if args.seconds < 1 or args.repetitions < 1 or not 0 <= args.warmup < args.timeout or args.gpu_id < 0:
        parser.error("seconds/repetitions/timeout must be positive, warmup below timeout, and GPU ID nonnegative")
    if args.build and args.runner:
        parser.error("Use either --build or --runner")
    args.runner = (build_runtime(args) if args.build else args.runner or REPO / "run.sh").resolve()
    binary = args.runner.parent / "bazel-bin/src/apps/hstream-cli/hstream-cli"
    if not binary.is_file():
        parser.error(f"Build hstream-cli first: missing {binary}")
    help_text = query([str(binary), "--help"], 30) or ""
    if "--stitching-calibration-only" not in help_text:
        parser.error("This CLI lacks Stitching Calibration mode; the AMD Program CLI is not supported")
    source = (args.games_root / args.game_id).resolve()
    args.output = (args.output or Path.home() / "benchmarks" /
                   f"stitching-{args.game_id}-{platform.node()}-{time.strftime('%Y%m%d-%H%M%S')}").resolve()
    if args.output == source or source in args.output.parents:
        parser.error("Place benchmark output outside the source game")
    args.output.mkdir(parents=True, exist_ok=False)
    args.game = args.output / "games" / args.game_id
    playlists, original = snapshot_game(source, args.game)
    formats = [video_info(args.game / playlist[0]) for playlist in playlists]
    overlay = args.output / "decode.yaml"
    overlay.write_text(yaml.safe_dump(decode_config(args.game, playlists, formats)))
    env = os.environ.copy()
    for name in ("HSTREAM_CLI_BIN", "GST_PLUGIN_PATH", "GST_PLUGIN_PATH_1_0", "LD_LIBRARY_PATH"):
        env.pop(name, None)
    env["HM_GAME_DIR"] = str(args.output / "games")
    env["HM_CONFIG_ROOT"] = env.get("HM_CONFIG_ROOT", str(args.runner.parent / "configs"))
    metadata = {"status": "running", "host": platform.node(), "platform": platform.platform(), "runner": str(args.runner),
                "binary": str(binary.resolve()), "binary_sha256": digest(binary), "source_game": str(source),
                "source_formats": formats, "original_state": original,
                "git_head": query(["git", "-C", str(REPO), "rev-parse", "HEAD"]),
                "git_diff": query(["git", "-C", str(REPO), "diff", "--", "WORKSPACE.bazel"]),
                "nvidia": query(["nvidia-smi", "-q"]), "power_mode": query(["nvpmodel", "-q"]),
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
    plugin = args.runner.parent / "bazel-bin/src/gst-plugins/gst-videoprep/libnvdsgst_videoprep.so"
    metadata["plugin_sha256"] = digest(plugin) if plugin.is_file() else None
    runtime_files = {str(p): digest(p) for p in (binary, plugin, args.runner) if p.is_file()}
    metadata["runtime_hashes"] = runtime_files
    (args.output / "metadata.json").write_text(json.dumps(metadata, indent=2) + "\n")
    calibration = fingerprints(args.game / "_hockeymon", CALIBRATION_PATTERNS)
    runs = []
    CONSOLE.write(f"\nStitching benchmark · {args.game_id} · {platform.node()}", "1;36")
    CONSOLE.write(f"{args.repetitions} repetitions · {args.seconds} video seconds per case · {args.warmup:g}s warmup")
    try:
        for repetition in range(1, args.repetitions + 1):
            order = cases() if repetition % 2 else list(reversed(cases()))
            for case in order:
                check_cancelled()
                if {str(p): digest(p) for p in configs if p.is_file()} != metadata["config_hashes"]:
                    raise ValueError("Configuration changed during the benchmark; rerun with stable settings")
                if {p: digest(Path(p)) for p in runtime_files} != runtime_files:
                    raise ValueError("Runtime build changed during the benchmark")
                runs.append(run_case(args, case, repetition, env, overlay, calibration))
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
