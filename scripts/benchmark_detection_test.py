#!/usr/bin/env python3
import errno
import hashlib
import io
import json
import os
from pathlib import Path
import pty
import select
import signal
import site
import subprocess
import sys
import tempfile
import time
import unittest
from types import SimpleNamespace
from unittest import mock

import yaml

import benchmark_detection as detection
import benchmark_stitching as bench

RUNTIME = "HSTREAM_TENSORRT_RUNTIME version=101601 gpu_uuid=abc gpu_name=Test_GPU"
MODELS = [detection.Model("hockey-roles", "Hockey roles (YOLOv8-m)", "config_infer_m"),
          detection.Model("distilled-hockey-roles-s", "Hockey roles, distilled (YOLOv8-s)", "config_infer_s")]

# One program stands in for run.sh and for hstream-cli on both backends. It
# answers the questions the benchmark asks and prints the records a real run
# prints; RATES decides the FPS it reports for each precision.
RUNTIME_FIXTURE = '''#!/usr/bin/env python3
import os, sys, time
args = sys.argv[1:]
backend = os.environ["FIXTURE_BACKEND"]
RATES = {"fp32": 40, "fp16": 60, "bf16": 62, "int8": 80}
if args == ["--benchmark-backend"]:
    print(backend); sys.exit(0)
if args == ["--tensorrt-runtime-info"]:
    if os.environ.get("FIXTURE_NO_RUNTIME_INFO"):
        sys.exit(3)
    print("%(runtime)s"); sys.exit(0)
if args[:1] == ["--resolve-engine-path"]:
    print(args[1].replace("{gpu}", "Test_GPU")); sys.exit(0)
def option(key):
    return next((a.split("=", 2)[2] for a in args if a.startswith("--options=" + key + "=")), None)
config = option("pipeline.primary-gie.config-file")
assert os.environ["GST_DEBUG_NO_COLOR"] == "1" and "--enable-sinks=FAKE" in args
# Every launch runs on the suite's private copy, states stitching, leaves the end of the
# run to the runner and may not create the account's preferences.
claim = os.path.join(os.environ["HM_GAME_DIR"], "game/_hockeymon/game-operation.yaml")
assert os.environ["HM_GAME_DIR"] == os.environ["FIXTURE_GAMES"], os.environ["HM_GAME_DIR"]
assert os.environ["HSTREAM_JOB_MANAGED_RUNTIME"] == "1"
assert "--options=stitching.enabled=true" in args and "--time-limit=86400" in args, args
# Each repetition of a case is 1 FPS faster than the one before, so a mean, a
# minimum and a maximum are three different numbers.
launches = os.environ["FIXTURE_LOG"]
again = open(launches).read().splitlines().count(" ".join(args)) if os.path.exists(launches) else 0
with open(launches, "a") as log:
    log.write(" ".join(args) + "\\n")
if os.environ.get("FIXTURE_CREATE_PREFERENCES"):
    # What a first run on an account does without the managed-runtime marker.
    os.makedirs(os.path.join(os.environ["HOME"], ".hstream"), exist_ok=True)
    open(os.path.join(os.environ["HOME"], ".hstream/hstream.yaml"), "w").write("paths: {}\\n")
if os.path.exists(claim):
    # As the native runtimes refuse a game another pipeline still claims.
    print("FAILED_PRECONDITION: Game is owned by pipeline 3820", flush=True); sys.exit(9)
misreport = os.environ.get("FIXTURE_MISREPORT")
if config is None:
    rate, precision = 100 + again, None
    if backend == "amd":
        assert "--benchmark-stitching" in args
        print("HSTREAM_STITCH_BENCHMARK backend=amd source=va-stereo mode=laplacian sink=discard")
    else:
        assert "--stitching-calibration-only" in args
        print("HSTREAM_PIPELINE_MODE mode=stitching-calibration-only downstream-video-stages=disabled")
        print("Enabled bins: \\n  hmstitcher\\n%%s  sink0\\n  source0\\n  source1" %% (
            "  primary-gie\\n" if misreport == "baseline" else ""))
else:
    assert "--benchmark-detection" in args
    name = os.path.basename(config)
    precision = next((p for p in ("fp16", "bf16", "int8") if name.endswith("_" + p + ".yaml")), "fp32")
    rate = RATES[precision] + (5 if "_s" in name else 0) + again
    if os.environ.get("FIXTURE_FAIL") == precision:
        print("TensorRT cannot build this engine", flush=True); sys.exit(4)
    if os.environ.get("FIXTURE_CRASH") == precision and not os.path.exists(os.environ["FIXTURE_LOG"] + ".crashed"):
        # Dies once, as a runtime taken down by a library does, with the game still claimed.
        open(os.environ["FIXTURE_LOG"] + ".crashed", "w").close()
        open(claim, "w").write("kind: pipeline")
        print("decoder library aborted", flush=True)
        os.kill(os.getpid(), 9)
    if backend == "amd":
        print("\\nHSTREAM_DETECTION_BENCHMARK backend=amd source=va-stereo config=%%s precision=%%s tiled=0 "
              "sink=discard model=/models/detector.onnx" %% (name, precision))
    else:
        engine = option("pipeline.primary-gie.model-engine-file").replace("{gpu}", "Test_GPU")
        if misreport == "engine":
            engine = "/somewhere/else/another-detector.onnx_b1_gpu0_%%s.engine" %% precision
        print("HSTREAM_PIPELINE_MODE mode=detection-benchmark downstream-video-stages=disabled")
        print("Enabled bins: \\n  hmstitcher\\n  primary-gie\\n  sink0\\n  source0\\n  source1")
        print("\\nHSTREAM_DETECTION_BENCHMARK backend=nvidia source=uri-playlists config=%%s precision=%%s tiled=0 "
              "sink=fake engine=%%s" %% (name, "fp32" if misreport == "precision" else precision, engine))
for value in (rate, rate + 1, rate + 2, rate + 3, 1):
    tail = " | pairs=%%d interval-ns=1000000000" %% value if backend == "amd" else ""
    print("**PERF: %%d.00 (%%d.00)%%s" %% (value, rate, tail), flush=True)
    time.sleep(0.03)
if backend == "amd":
    print("HSTREAM_%%s_BENCHMARK_COMPLETE frames=30%%s" %% (
        ("DETECTION", " detections=120") if config else ("STITCH", "")), flush=True)
else:
    print("App run successful", flush=True)
''' % {"runtime": RUNTIME}

# Stands in for scripts/prepare_recording_int8.py: three stages, some samples, one engine.
PREPARER_FIXTURE = '''#!/usr/bin/env python3
import argparse, json, os, sys, time
parser = argparse.ArgumentParser()
for name in ("cli", "builder", "assets", "app-config", "detector-config", "game-id", "samples", "cache"):
    parser.add_argument("--" + name, required=True)
args = parser.parse_args()
# The sampling pass runs on the suite's private copy too, and claims it while it runs.
assert os.environ["HM_GAME_DIR"] == os.environ["FIXTURE_GAMES"], os.environ["HM_GAME_DIR"]
assert os.environ["HSTREAM_JOB_MANAGED_RUNTIME"] == "1"
claim = os.path.join(os.environ["HM_GAME_DIR"], "game/_hockeymon/game-operation.yaml")
if os.environ.get("FIXTURE_PREPARE_FAIL") == "crash":
    open(claim, "w").write("kind: int8")
    os.kill(os.getpid(), 9)
if os.environ.get("FIXTURE_PREPARE_FAIL"):
    sys.exit("INT8 preparation failed: No module named 'onnx'")
print("HSTREAM_INT8_PREPARATION stage=sampling", flush=True)
for done in (1, 8, 64):
    print("HSTREAM_PROGRESS processed_ns=1 total_ns=4 remaining_ns=3 eta_ns=3000000000 speed_x=1.2 fps=75.0 "
          "fps_avg=75.0 fraction=%f stage=0 instance=agg" % (done / 64), flush=True)
    print("HSTREAM_INT8_SAMPLE completed=%d total=%s timeline_ns=%d" % (done, args.samples, done), flush=True)
print("HSTREAM_INT8_PREPARATION stage=quantizing", flush=True)
for step in range(6 if os.environ.get("FIXTURE_PREPARE_SLOW") else 0):
    # A long stage that keeps reporting: three seconds in all, a line every half second.
    time.sleep(0.5)
    print("quantizing: batch %d" % step, flush=True)
print("HSTREAM_INT8_PREPARATION stage=building", flush=True)
bundle = os.path.join(args.cache, "built-" + os.path.basename(args.detector_config))
os.makedirs(bundle)
engine = os.path.join(bundle, "detector_Test_GPU_int8.engine")
open(engine, "w").write("engine")
print("HSTREAM_INT8_READY " + json.dumps({"engine": engine, "manifest": bundle + "/manifest.json",
                                           "samples": bundle + "/samples", "count": int(args.samples)}), flush=True)
'''


# The command itself, with the hardware probes a test host does not have stubbed out.
DRIVER = '''
import signal, sys
# The test itself may run under nohup, where a hangup would be left ignored.
signal.signal(signal.SIGHUP, signal.SIG_DFL)
sys.path.insert(0, {scripts!r})
import benchmark_detection as detection, benchmark_stitching as bench
bench.shutil.which = lambda _: None
bench.gpu_name = lambda _: "NVIDIA Test GPU"
bench.video_info = lambda _: {{"width": 3840, "height": 2160, "r_frame_rate": "60/1"}}
raise SystemExit(detection.cli({argv!r}))
'''
# A stand-in runtime that answers the benchmark's questions and then runs without end.
SLEEPER = '''#!/usr/bin/env python3
import os, sys, time
from pathlib import Path
if sys.argv[1:] == ["--benchmark-backend"]:
    print("nvidia"); sys.exit(0)
if sys.argv[1:] == ["--tensorrt-runtime-info"]:
    print("%s"); sys.exit(0)
if sys.argv[1:2] == ["--resolve-engine-path"]:
    print(sys.argv[2]); sys.exit(0)
# The name appears only once the number is in the file.
Path(os.environ["FIXTURE_PID"] + ".tmp").write_text(str(os.getpid()))
os.replace(os.environ["FIXTURE_PID"] + ".tmp", os.environ["FIXTURE_PID"])
time.sleep(300)
''' % RUNTIME


class Terminal(io.StringIO):
    def isatty(self):
        return True


def gone(pid):
    """Whether a process has ended; one that only waits to be reaped has."""
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        try:
            os.kill(pid, 0)
            if Path(f"/proc/{pid}/stat").read_text().rpartition(")")[2].split()[0] == "Z":
                return True
        except (ProcessLookupError, FileNotFoundError):
            return True
        time.sleep(0.02)
    return False


def write_configs(root, models=MODELS, precisions=detection.PRECISIONS):
    """A configuration root with a detector catalog and one inference file per case."""
    root.mkdir(parents=True, exist_ok=True)
    (root / "baseline.yaml").write_text(yaml.safe_dump({"hstream_ui": {
        "int8_preparation": {"samples": 64, "play_when_ready": True},
        "detector_models": [{"id": m.id, "label": m.label, "config_prefix": m.prefix} for m in models]}}))
    (root / "ds_hockey_app_config.yaml").write_text("application: {}\n")
    for model in models:
        for precision in precisions:
            path = detection.inference_config(root, detection.Case(model, precision))
            path.write_text(yaml.safe_dump({
                "pretrained-assets": [{"property": "labelfile-path", "sha256": "label"},
                                      {"property": "onnx-file", "sha256": "sha-" + model.id}],
                "property": {
                    "model-engine-file": f"$HOME/models/{model.prefix}.onnx_b2_gpu0_{{gpu}}_{precision}.engine"}}))
    return root


def write_bundle(cache, name, source, runtime=RUNTIME, game="/videos/game", engine=b"engine", sha=None, mtime=None):
    bundle = cache / name
    bundle.mkdir(parents=True)
    (bundle / "detector_Test_GPU_int8.engine").write_bytes(engine)
    (bundle / "manifest.json").write_text(json.dumps({
        "schema": 1, "source_sha256": source, "runtime": runtime, "capture": {"game": game},
        "engine_sha256": sha or hashlib.sha256(engine).hexdigest()}))
    if mtime:
        os.utime(bundle / "manifest.json", ns=(mtime, mtime))
    return bundle / "detector_Test_GPU_int8.engine"


def nvidia_log(config="config_infer_m_fp16.yaml", precision="fp16", engine="/cache/m.onnx_b2_gpu0_fp16.engine"):
    return ("HSTREAM_PIPELINE_MODE mode=detection-benchmark downstream-video-stages=disabled\n"
            "Enabled bins: \n  hmstitcher\n  primary-gie\n  sink0\n  source0\n  source1\n\n"
            f"HSTREAM_DETECTION_BENCHMARK backend=nvidia source=uri-playlists config={config} "
            f"precision={precision} tiled=0 sink=fake engine={engine}\nApp run successful\n")


class DetectionBenchmarkTest(unittest.TestCase):
    def test_shipped_catalog_has_the_default_models_at_every_precision(self):
        root = detection.REPO / "configs"
        models = detection.select(detection.catalog(root), ",".join(detection.DEFAULT_MODELS), "detector model")
        self.assertEqual([m.id for m in models], list(detection.DEFAULT_MODELS))
        cases, unavailable = detection.plan(models, detection.PRECISIONS, "nvidia", root, 0)
        self.assertEqual(len(cases), 9)
        self.assertEqual(unavailable, {})
        for case in cases[1:]:
            config = detection.inference_config(root, case)
            self.assertTrue(detection.configured_path(config, "model-engine-file").name.endswith(
                f"_{{gpu}}_{case.precision}.engine"), config)
            self.assertRegex(detection.source_sha256(config), r"^[0-9a-f]{64}$")
        self.assertEqual(len(detection.select(detection.catalog(root), "all", "detector model")), 4)

    def test_selection_rejects_unknown_and_repeated_names(self):
        self.assertEqual(detection.select(MODELS, "distilled-hockey-roles-s, hockey-roles", "detector model"),
                         [MODELS[1], MODELS[0]])
        self.assertEqual(detection.select(detection.PRECISIONS, "int8,fp32", "precision"), ["int8", "fp32"])
        for bad in ("yolo", "hockey-roles,hockey-roles", "", ","):
            with self.assertRaisesRegex(ValueError, "Choose from: hockey-roles"):
                detection.select(MODELS, bad, "detector model")
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "baseline.yaml").write_text(yaml.safe_dump({"hstream_ui": {"detector_models": [
                {"id": "../escape", "label": "x", "config_prefix": "config"}]}}))
            with self.assertRaisesRegex(ValueError, "Unsafe"):
                detection.catalog(root)
            (root / "baseline.yaml").write_text("hstream_ui: {}\n")
            with self.assertRaisesRegex(ValueError, "No hstream_ui.detector_models"):
                detection.catalog(root)

    def test_plan_names_what_a_backend_cannot_run(self):
        with tempfile.TemporaryDirectory() as directory:
            root = write_configs(Path(directory))
            cases, unavailable = detection.plan(MODELS, detection.PRECISIONS, "amd", root, 0)
            self.assertEqual([case.name for case in cases][:3],
                             ["baseline", "hockey-roles-fp32", "hockey-roles-fp16"])
            self.assertEqual(sorted(unavailable), ["distilled-hockey-roles-s-bf16", "distilled-hockey-roles-s-int8",
                                                   "hockey-roles-bf16", "hockey-roles-int8"])
            self.assertIn("MIGraphX", unavailable["hockey-roles-int8"])
            (root / "config_infer_s_bf16.yaml").unlink()
            _, unavailable = detection.plan(MODELS, detection.PRECISIONS, "nvidia", root, 1)
            self.assertIn("no config_infer_s_bf16.yaml", unavailable["distilled-hockey-roles-s-bf16"])
            # Recording preparation is tied to CUDA GPU 0.
            self.assertEqual(sorted(name for name, reason in unavailable.items() if "GPU 0" in reason),
                             ["distilled-hockey-roles-s-int8", "hockey-roles-int8"])

    def test_commands_name_the_detector_and_engine_explicitly(self):
        with tempfile.TemporaryDirectory() as directory, mock.patch.dict(os.environ, {"HOME": "/home/tester"}):
            root = write_configs(Path(directory))
            args = SimpleNamespace(gpu_type="nvidia", runner=Path("/build/run.sh"), binary=Path("/build/hstream-cli"),
                                   game_id="game", seconds=60, gpu_id=0, perf_interval=2, start_time="00:05",
                                   config_root=root)
            argv = detection.command(args, detection.Case(MODELS[0], "fp16"))
            self.assertEqual(argv[:2], ["/build/run.sh", "--benchmark-detection"])
            self.assertIn(f"--options=pipeline.primary-gie.config-file={root / 'config_infer_m_fp16.yaml'}", argv)
            # The game may have saved another engine; the measured one is always stated.
            self.assertIn("--options=pipeline.primary-gie.model-engine-file="
                          "/home/tester/models/config_infer_m.onnx_b2_gpu0_{gpu}_fp16.engine", argv)
            # The runner ends the run by the wall clock; the video limit is out of reach.
            for expected in ("--game-id=game", "--enable-sinks=FAKE", "--time-limit=86400", "--start-time=00:05",
                             "--gpu-id=0", "--options=playback.realtime=false", "--options=stitching.enabled=true",
                             "--options=telemetry.enabled=false",
                             "--options=pipeline.application.enable-perf-measurement=1,"
                             "pipeline.application.perf-measurement-interval-sec=2"):
                self.assertIn(expected, argv)
            argv = detection.command(args, detection.Case(MODELS[0], "int8"), "/cache/bundle/detector_int8.engine")
            self.assertIn("--options=pipeline.primary-gie.model-engine-file=/cache/bundle/detector_int8.engine", argv)
            baseline = detection.command(args, detection.Case())
            self.assertIn("--stitching-calibration-only", baseline)
            self.assertIn("--options=stitching.enabled=true", baseline)
            self.assertIn("--options=pipeline.hmaudio.enable=0,pipeline.hmaudio0.enable=0", baseline)
            self.assertFalse([a for a in baseline if "primary-gie" in a or "blend" in a or "benchmark" in a])
            args.gpu_type, args.start_time = "amd", None
            argv = detection.command(args, detection.Case(MODELS[1], "fp32"))
            self.assertEqual(argv[:2], ["/build/hstream-cli", "--benchmark-detection"])
            self.assertIn("--options=runtime.amd.gpu_id=0", argv)
            self.assertIn(f"--options=pipeline.primary-gie.config-file={root / 'config_infer_s.yaml'}", argv)
            self.assertFalse([a for a in argv if "model-engine-file" in a or a.startswith("--start-time")])
            self.assertIn("--options=stitching.enabled=true", argv)
            baseline = detection.command(args, detection.Case())
            self.assertEqual(baseline[:2], ["/build/hstream-cli", "--benchmark-stitching"])
            self.assertIn("--options=stitching.enabled=true", baseline)
            self.assertIn("--time-limit=86400", baseline)

    def test_nvidia_log_must_match_the_case(self):
        case, config = detection.Case(MODELS[0], "fp16"), Path("/configs/config_infer_m_fp16.yaml")
        self.assertEqual(detection.validate_log(nvidia_log(), case, "nvidia", config),
                         {"engine": "/cache/m.onnx_b2_gpu0_fp16.engine", "tiled": False})
        for text, message in (
                (nvidia_log(precision="fp32"), "at fp32, not nvidia config_infer_m_fp16.yaml at fp16"),
                (nvidia_log(config="config_infer_s_fp16.yaml"), "config_infer_s_fp16.yaml"),
                (nvidia_log(engine="/cache/m.onnx_b2_gpu0_fp32.engine"), "not a fp16 engine"),
                (nvidia_log().replace("  sink0", "  tracker\n  sink0"), "Unexpected stages"),
                (nvidia_log().replace("  primary-gie\n", ""), "Unexpected stages"),
                (nvidia_log().replace("mode=detection-benchmark", "mode=stitching-calibration-only"), "graph"),
                (nvidia_log().replace("App run successful", "Failed"), "successful completion"),
                (nvidia_log() + "WARNING: FP16 not supported by platform. Using FP32 mode.\n", "fell back to FP32"),
                (nvidia_log().replace("HSTREAM_DETECTION_BENCHMARK", "HSTREAM_OTHER"), "found 0"),
                (nvidia_log() + nvidia_log(precision="fp32"), "found 2")):
            with self.assertRaisesRegex(ValueError, message):
                detection.validate_log(text, case, "nvidia", config)
        # A repeated identical record, as after a graph rebuild, is one statement.
        detection.validate_log(nvidia_log() + nvidia_log(), case, "nvidia", config)
        int8, config = detection.Case(MODELS[0], "int8"), Path("/configs/config_infer_m_int8.yaml")
        text = nvidia_log("config_infer_m_int8.yaml", "int8", "/bundle/detector_Test_GPU_int8.engine")
        detection.validate_log(text, int8, "nvidia", config, "/bundle/detector_Test_GPU_int8.engine")
        with self.assertRaisesRegex(ValueError, "not the prepared engine"):
            detection.validate_log(text, int8, "nvidia", config, "/other/detector_Test_GPU_int8.engine")

    def test_amd_log_must_match_the_case(self):
        case, config = detection.Case(MODELS[1], "fp16"), Path("/configs/config_infer_s_fp16.yaml")
        text = ("\nHSTREAM_DETECTION_BENCHMARK backend=amd source=va-stereo config=config_infer_s_fp16.yaml "
                "precision=fp16 tiled=1 sink=discard model=/models/s detector.onnx\n"
                "HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=300 detections=15000\n")
        self.assertEqual(detection.validate_log(text, case, "amd", config),
                         {"model": "/models/s detector.onnx", "tiled": True, "frames": 300, "detections": 15000})
        for changed, message in ((text.replace("frames=300", "frames=0"), "did not complete"),
                                 (text.replace("precision=fp16", "precision=fp32"), "at fp32"),
                                 (text.replace("backend=amd", "backend=nvidia"), "nvidia config_infer_s_fp16.yaml")):
            with self.assertRaisesRegex(ValueError, message):
                detection.validate_log(changed, case, "amd", config)
        stitched = ("HSTREAM_STITCH_BENCHMARK backend=amd source=va-stereo mode=alpha sink=discard\n"
                    "HSTREAM_STITCH_BENCHMARK_COMPLETE frames=30\n")
        detection.validate_baseline(stitched, "amd")
        for changed in (stitched.replace("mode=alpha", "mode=decode"), stitched.replace("frames=30", "frames=0")):
            with self.assertRaisesRegex(ValueError, "no-detector baseline"):
                detection.validate_baseline(changed, "amd")
        with self.assertRaisesRegex(ValueError, "Unexpected stages"):
            detection.validate_baseline("HSTREAM_PIPELINE_MODE mode=stitching-calibration-only\nEnabled bins: \n"
                                        "  hmstitcher\n  primary-gie\n  source0\n  source1\n  sink0\n"
                                        "App run successful\n", "nvidia")
        # The baseline stitches as the game is saved to, with whichever of hm-cupano's stitchers that is.
        for stitcher in ("CudaStitchPano", "CudaStitchPanoN"):
            detection.validate_baseline("HSTREAM_PIPELINE_MODE mode=stitching-calibration-only\nEnabled bins: \n"
                                        "  hmstitcher\n  source0\n  source1\n  sink0\n"
                                        f"HSTREAM_STITCHER class={stitcher} cameras=2\nApp run successful\n", "nvidia")
            detection.validate_baseline(f"HSTREAM_STITCHER class={stitcher} cameras=2\n" + stitched, "amd")

    def test_prepared_int8_must_match_model_runtime_and_bytes(self):
        with tempfile.TemporaryDirectory() as directory:
            cache = Path(directory)
            self.assertIsNone(detection.prepared_int8(cache, "sha-m", RUNTIME, "game"))
            write_bundle(cache, "other-model", "sha-s")
            write_bundle(cache, "other-gpu", "sha-m", runtime=RUNTIME.replace("abc", "def"))
            write_bundle(cache, "other-tensorrt", "sha-m", runtime=RUNTIME.replace("101601", "110000"))
            write_bundle(cache, "damaged", "sha-m", sha="0" * 64)
            write_bundle(cache, "empty", "sha-m", engine=b"")
            (cache / "broken").mkdir()
            (cache / "broken/manifest.json").write_text("{not json")
            # A preparation still being staged is complete in every other respect.
            write_bundle(cache, ".preparing-1234", "sha-m")
            self.assertIsNone(detection.prepared_int8(cache, "sha-m", RUNTIME, "game"))
            older = write_bundle(cache, "older", "sha-m", game="/videos/elsewhere", mtime=1_000_000_000)
            self.assertEqual(detection.prepared_int8(cache, "sha-m", RUNTIME, "game"), older)
            newer = write_bundle(cache, "newer", "sha-m", game="/videos/elsewhere", mtime=2_000_000_000)
            self.assertEqual(detection.prepared_int8(cache, "sha-m", RUNTIME, "game"), newer)
            # One prepared from this game wins over a newer one from another recording.
            same = write_bundle(cache, "same-game", "sha-m", game="/private/copy/game", mtime=500_000_000)
            self.assertEqual(detection.prepared_int8(cache, "sha-m", RUNTIME, "game"), same)
            self.assertIsNone(detection.prepared_int8(cache, "sha-m", "HSTREAM_TENSORRT_RUNTIME broken", "game"))

    def console(self, stream, cases, unavailable=None, repetitions=2):
        with mock.patch.dict(os.environ, {"TERM": "xterm"}, clear=True):
            console = detection.Console(stream)
        args = SimpleNamespace(game_id="example", repetitions=repetitions, seconds=60, warmup=15, gpu_type="nvidia",
                               gpu_name="NVIDIA Test GPU", model_list=MODELS, cases=cases,
                               unavailable=unavailable or {}, failed={})
        return console, args

    # The panel is drawn at this size, whatever terminal the test itself runs in.
    @mock.patch.dict(os.environ, {"TERM": "xterm", "COLUMNS": "120", "LINES": "40"}, clear=True)
    def test_live_dashboard_shows_preparation_runs_and_restores_terminal(self):
        cases, _ = detection.plan(MODELS[:1], detection.PRECISIONS, "nvidia", Path("/nowhere"), 0)
        stream = Terminal()
        console, args = self.console(stream, cases, {"hockey-roles-bf16": "no config for this model"})
        with self.assertRaisesRegex(ValueError, "fixture failure"):
            with console.watch(args, cases):
                console.prepare(MODELS[0], "sampling stitched frames across the recording: 12/64")
                console.recording(0.1875, 2470.2)
                console.tick(force=True)
                # The panel is redrawn at most twice a second: a tick right after a draw draws nothing.
                drawn, console.last_refresh = len(stream.getvalue()), time.monotonic() + 3600
                console.tick()
                self.assertEqual(len(stream.getvalue()), drawn)
                console.last_refresh = 0
                console.prepared(MODELS[0], "/bundle/detector_int8.engine", built=True)
                console.case(cases[1], 1, 2)
                console.line("0:00:13 INFO nvinfer: Trying to create engine from model files")
                console.tick(force=True)
                console.sample([60], "**PERF: 60.00 (60.00)", 10)
                console.tick(force=True)
                console.line("Trying to create engine from model files")  # After the first frame it is ignored.
                self.assertEqual(console.phase, "Warmup · 15s left")
                # Half a minute after the first frame the warmup is over and the bar is half full.
                console.sample([61], "**PERF: 61.00 (60.00)", 40)
                console.first_frame_at = time.monotonic() - 30
                console.tick(force=True)
                console.finish({"case": "hockey-roles-fp32", "repetition": 1, "wall_seconds": 40, "fps": 60.5,
                                "valid": True})
                console.case(cases[2], 1, 2)
                # The next run's bar starts over.
                recorder = bench.RichConsole(width=120, record=True, file=io.StringIO(), color_system=None)
                recorder.print(console.render())
                self.assertIn("starting", next(row for row in recorder.export_text().splitlines()
                                               if row.startswith("│ Run")))
                console.finish({"case": "hockey-roles-fp16", "repetition": 1, "wall_seconds": 3, "valid": False,
                                "error": "fixture failure"})
                raise ValueError("fixture failure")
        text = stream.getvalue()
        # The panel draws the stages each run uses: the detector is the one under test, the
        # sampling pass has none, and both show what the GPU decodes and stitches for them.
        for label in ("DEC ×2", "NVDEC", "CUDA", "INT8 sample stills", "not run: DETECT, TRACK, CROP, ENC",
                      "TensorRT · hockey-roles · FP32", "TensorRT · hockey-roles · FP16", "not run: TRACK, CROP, ENC"):
            self.assertIn(label, text)
        for label in ("Detection benchmark", "Preparing INT8 · hockey-roles", "12/64", "Recording", "18.8%",
                      "ETA 41:10", "preparing",
                      "Building the engine", "Warmup · 15s left", "0/60 s", "Measuring steady throughput", "30/60 s",
                      "60.50", "unavailable", "failed", "INT8 · hockey-roles: prepared",
                      "2 repetitions · each run 60 s from its first frame, the first quarter (15 s) warmup"):
            self.assertIn(label, text)
        self.assertIn("\033[", text)
        self.assertIsNone(console.live)
        self.assertIn("\033[?25h", text)  # Cursor restored even when the suite raises.
        # A failed case leaves the plan: one success, one failure, two cases untouched, one never planned.
        self.assertEqual(sum(row["planned"] for row in console.rows.values()), 2 + 1 + 2 * 2 + 0)
        self.assertIn("Completed 1/8 runs", text)

    def test_a_failed_preparation_takes_int8_out_of_the_plan(self):
        cases, _ = detection.plan(MODELS[:1], detection.PRECISIONS, "nvidia", Path("/nowhere"), 0)
        stream = io.StringIO()
        console, args = self.console(stream, cases)
        with console.watch(args, cases):
            planned = sum(row["planned"] for row in console.rows.values())
            console.prepare(MODELS[0], "sampling stitched frames across the recording")
            console.prepared(MODELS[0], error="no frames could be sampled")
            row = console.rows["hockey-roles-int8"]
            # The case is shown as failed, and its runs are no longer among the ones to come.
            self.assertEqual((row["status"], row["planned"]), ("failed", 0))
            self.assertEqual(sum(row["planned"] for row in console.rows.values()), planned - args.repetitions)
        self.assertIn("✗ INT8 · hockey-roles: no frames could be sampled", stream.getvalue())

    def test_redirected_output_is_plain_progress_lines(self):
        cases = [detection.Case()] + [detection.Case(MODELS[0], precision) for precision in detection.PRECISIONS]
        unavailable = {"hockey-roles-bf16": "AMD detection runs through MIGraphX, which compiles FP32 or FP16"}
        stream = io.StringIO()
        with mock.patch.dict(os.environ, {"TERM": "xterm", "FORCE_COLOR": "1", "CLICOLOR_FORCE": "1"}):
            console = detection.Console(stream)
            args = SimpleNamespace(game_id="example", repetitions=1, seconds=60, warmup=5, gpu_type="amd",
                                   gpu_name="AMD GPU 0", model_list=MODELS[:1], cases=cases, unavailable=unavailable,
                                   failed={"hockey-roles-fp16": "TensorRT cannot build this engine"})
            with console.watch(args, cases):
                console.prepare(MODELS[0], "sampling stitched frames across the recording")
                console.prepare(MODELS[0], "sampling stitched frames across the recording: 1/64", quiet=True)
                console.recording(0.02, 3000)
                console.prepare(MODELS[0], "sampling stitched frames across the recording: 8/64")
                console.prepared(MODELS[0], error="No module named 'onnx'")
                console.case(cases[0], 1, 1)
                console.case(cases[1], 1, 1)
                console.tick(force=True)
            summary = {"baseline": {"fps": 100, "hardware": {"gpu_percent": 31.2, "decoder_percent": 100}},
                       "hockey-roles-fp32": {"fps": 40, "bottleneck": "GPU limited", "hardware": {"gpu_percent": 84}},
                       "hockey-roles-fp16": {"fps": 60, "bottleneck": "At the no-detector baseline", "hardware": {}}}
            console.summary(summary, Path("/tmp/report.md"), args)
        text = stream.getvalue()
        self.assertNotIn("\033", text)
        # A log gets the stage and each eighth of the pass, not every sample or progress record.
        self.assertEqual(text.count("sampling stitched frames"), 2)
        self.assertIn("  INT8 · hockey-roles: sampling stitched frames across the recording: 8/64", text)
        self.assertNotIn("1/64", text)
        self.assertEqual(text.count("Round 1 of 1"), 1)
        for label in ("GPU: AMD GPU 0 (amd)", "Measuring No detector (baseline)", "Measuring hockey-roles · FP32",
                      "Pipeline: DEC ×2 (VA-API) ━▶ STITCH (HIP) ━▶ [DETECT (MIGraphX)] ━▶ discard · not run: "
                      "TRACK, CROP, ENC", "[stage] is the one being measured; a baseline runs without it.",
                      "✗ INT8 · hockey-roles: No module named 'onnx'", "40.00", "60.00", "+50.0% vs FP32",
                      "Baseline with no detector (decode and stitching only): 100.00 FPS · GPU 31% · decoder 100%",
                      "GPU limited",
                      "GPU utilization while measuring", "84%",
                      "Not run: hockey-roles · BF16: AMD detection runs through MIGraphX",
                      "Failed: hockey-roles · FP16: TensorRT cannot build this engine", "Completed 0/4",
                      "Report: /tmp/report.md"):
            self.assertIn(label, text)

    def test_bottleneck_evidence_does_not_overclaim(self):
        self.assertIn("no valid no-detector baseline", detection.bottleneck(60, 0, {}))
        self.assertEqual(detection.bottleneck(96, 100, {"gpu_percent": 99}),
                         "At the no-detector baseline: decode and stitching limit this case, not the detector")
        # At the baseline the frame rate cannot rank detectors; the added load can.
        self.assertIn("; GPU 55% against 31% without it",
                      detection.bottleneck(96, 100, {"gpu_percent": 55.4}, {"gpu_percent": 31.2}))
        self.assertNotIn("against", detection.bottleneck(96, 100, {"gpu_percent": 55.4}, {}))
        self.assertNotIn("against", detection.bottleneck(60, 100, {"gpu_percent": 95}, {"gpu_percent": 31}))
        self.assertIn("GPU limited", detection.bottleneck(60, 100, {"gpu_percent": 95}))
        self.assertIn("GPU limited", detection.bottleneck(60, 100, {"gpu_percent": 90}))
        self.assertEqual(detection.bottleneck(60, 100, {"gpu_percent": 89.9}), "Below the no-detector baseline with "
                         "GPU headroom; CPU, parsing or synchronization needs profiling")
        # Without a GPU counter there is no headroom to speak of.
        self.assertEqual(detection.bottleneck(60, 100, {}),
                         "Below the no-detector baseline; GPU utilization was not measured, so the limit is unresolved")
        self.assertEqual(detection.bottleneck(94.9, 100, {}), detection.bottleneck(60, 100, {}))
        self.assertIn("not the detector", detection.bottleneck(95, 100, {}))

    def fixture(self, root, backend="nvidia"):
        """A fake build, configuration root and calibrated game for whole-suite runs."""
        build = root / "build"
        binary = build / "bazel-bin/src/apps/hstream-cli/hstream-cli"
        for tool in (binary, build / "run.sh", build / "bazel-bin/src/apps/int8-calib-builder/int8-calib-builder",
                     build / "bazel-bin/src/apps/hstream-assets/hstream-assets"):
            tool.parent.mkdir(parents=True, exist_ok=True)
            tool.write_text(RUNTIME_FIXTURE)
            tool.chmod(0o755)
        preparer = root / "preparer.py"
        preparer.write_text(PREPARER_FIXTURE)
        write_configs(root / "configs")
        game = root / "videos/game"
        state = game / "_hockeymon"
        state.mkdir(parents=True)
        for name in ("left.mp4", "right.mp4"):
            (game / name).write_bytes(b"recording")
        (state / "config.yaml").write_text(yaml.safe_dump({
            "game": {"videos": {"left": ["left.mp4"], "right": ["right.mp4"]}},
            "pipeline": {"primary-gie": {"config-file": "saved_bf16.yaml", "model-engine-file": "/saved.engine"}}}))
        for name in ("seam_file.png", "stitching_canvas_provenance", "mapping_0000_x.tif", "mapping_0000_y.tif",
                     "mapping_0001_x.tif", "mapping_0001_y.tif"):
            (state / name).write_bytes(b"calibration")
        # HOME is the fixture's, so packages installed for the user have to stay findable.
        environment = {"GPU_TYPE": backend, "FIXTURE_BACKEND": backend, "FIXTURE_LOG": str(root / "launches.log"),
                       "FIXTURE_GAMES": str(root / "output/games"),
                       "HM_CONFIG_ROOT": str(root / "configs"), "HSTREAM_INT8_PREPARER": str(preparer),
                       "HSTREAM_INT8_PYTHON": sys.executable, "HOME": str(root / "home"), "PATH": os.environ["PATH"],
                       "PYTHONUSERBASE": site.getuserbase(), "TERM": "dumb"}
        argv = ["--game-id=game", f"--games-root={root / 'videos'}", f"--runner={build / 'run.sh'}",
                f"--output={root / 'output'}", f"--int8-cache={root / 'int8'}", "--seconds=2", "--repetitions=2"]
        return environment, argv

    def run_suite(self, environment, argv, warmup=0):
        # The stand-in's recording ends within a fifth of a second. With the first quarter of
        # a run as warmup nothing of it would be counted, so these suites run without one.
        stream = io.StringIO()
        with mock.patch.dict(os.environ, environment, clear=True), \
             mock.patch.object(bench, "WARMUP_FRACTION", warmup), \
             mock.patch.object(detection, "CONSOLE", detection.Console(stream)), \
             mock.patch.object(bench.shutil, "which", return_value=None), \
             mock.patch.object(bench, "gpu_name", return_value="NVIDIA Test GPU"), \
             mock.patch.object(bench, "video_info", return_value={"width": 3840, "height": 2160,
                                                                  "r_frame_rate": "60/1"}):
            code = detection.main(argv)
        return code, stream.getvalue()

    def test_nvidia_suite_prepares_missing_int8_and_reports_every_case(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv = self.fixture(root)
            # The S model already has an engine from an earlier preparation; the M model has none.
            existing = write_bundle(root / "int8", "earlier", "sha-distilled-hockey-roles-s")
            (root / "other-builder").write_text(RUNTIME_FIXTURE)
            (root / "other-python").symlink_to(sys.executable)
            environment.update(HSTREAM_INT8_BUILDER=str(root / "other-builder"),
                               HSTREAM_INT8_PYTHON=str(root / "other-python"))
            code, text = self.run_suite(environment, argv)
            self.assertEqual(code, 0, text)
            output = root / "output"
            summary = json.loads((output / "summary.json").read_text())
            self.assertEqual(sorted(summary["summary"]), sorted(
                ["baseline"] + [f"{m.id}-{p}" for m in MODELS for p in detection.PRECISIONS]))
            self.assertEqual(len(summary["runs"]), 18)
            self.assertTrue(all(run["valid"] for run in summary["runs"]))
            # The stand-in's second repetition of a case is 1 FPS faster than its first. Of its five
            # samples the first only says that frames have started and the last is cut short.
            fp16 = summary["summary"]["hockey-roles-fp16"]
            self.assertEqual((fp16["fps"], fp16["min_fps"], fp16["max_fps"], fp16["runs"]), (62.5, 62, 63, 2))
            self.assertEqual(summary["summary"]["baseline"]["fps"], 102.5)
            metadata = json.loads((output / "metadata.json").read_text())
            self.assertEqual(metadata["status"], "complete")
            self.assertEqual((metadata["unavailable"], metadata["failed"]), ({}, {}))
            self.assertEqual(metadata["tensorrt_runtime"], RUNTIME)
            # What was measured is on record: each inference file, with its hash.
            fp16_file = str(root / "configs/config_infer_m_fp16.yaml")
            self.assertEqual(metadata["inference_configs"]["hockey-roles-fp16"], fp16_file)
            self.assertEqual(metadata["config_hashes"][fp16_file], bench.digest(Path(fp16_file)))
            built = root / "int8/built-config_infer_m_int8.yaml/detector_Test_GPU_int8.engine"
            self.assertEqual(metadata["int8_engines"], {"hockey-roles": str(built),
                                                        "distilled-hockey-roles-s": str(existing)})
            self.assertIn("✓ INT8 · hockey-roles: prepared", text)
            self.assertIn("✓ INT8 · distilled-hockey-roles-s: already prepared", text)
            self.assertIn("  INT8 · hockey-roles: sampling stitched frames across the recording: 8/64", text)
            self.assertIn("recording: 64/64", text)
            self.assertNotIn("recording: 1/64", text)
            self.assertIn("  INT8 · hockey-roles: building the INT8 engine", text)
            self.assertNotIn("\033", text)
            # Only the missing engine was prepared, on the private copy of the game.
            prepare = json.loads((output / "int8-hockey-roles/command.json").read_text())
            self.assertEqual(prepare[prepare.index("--game-id") + 1], "game")
            self.assertEqual(prepare[prepare.index("--samples") + 1], "64")
            # The interpreter, the preparer and the builder are the ones the environment names.
            self.assertEqual(prepare[:2], [str(root / "other-python"), str(root / "preparer.py")])
            self.assertEqual(prepare[prepare.index("--builder") + 1], str(root / "other-builder"))
            self.assertFalse((output / "int8-distilled-hockey-roles-s").exists())
            launches = (root / "launches.log").read_text().splitlines()
            self.assertEqual(len(launches), 18)
            self.assertEqual(sum(f"model-engine-file={built}" in line for line in launches), 2)
            self.assertEqual(sum(f"model-engine-file={existing}" in line for line in launches), 2)
            # Alternate repetitions run the cases in the opposite order.
            self.assertIn("--stitching-calibration-only", launches[0])
            self.assertIn("--stitching-calibration-only", launches[17])
            report = (output / "REPORT.md").read_text()
            # Mean, range, share of the baseline, change against FP32 (42.50) and the added frame period.
            for label in ("| hockey-roles | FP16 | 62.50 | 62.00–63.00 | 61.0% | +47.1% | — | — | 6.24 | "
                          "Below the no-detector baseline; GPU utilization was not measured",
                          "| hockey-roles | FP32 | 42.50 | 42.00–43.00 | 41.5% | +0.0% | — | — | 13.77 |",
                          "Baseline with no detector (decode and stitching only): **102.50 FPS**",
                          "| Model | Precision | FPS | Run range | % of baseline | vs FP32 | GPU | Power | "
                          "Added ms/frame | Evidence |",
                          f"INT8 engine for `hockey-roles`: `{built}`",
                          # What the suite ran and how a run is counted are in the report too.
                          "Pipeline: `DEC ×2 (NVDEC) ━▶ STITCH (CUDA) ━▶ [DETECT (TensorRT)] ━▶ discard · not run: "
                          "TRACK, CROP, ENC`. [stage] is the one being measured; a baseline runs without it.",
                          "Each run lasts 2 wall seconds from its first FPS sample with frames, however much video "
                          "that is. Its first quarter (0 s) is warmup: a sample is counted when the interval it "
                          "reports began after it. A recording that ends inside the run ends it early, and that "
                          "run's last sample is left out. Engine or model compilation happens before the first frame",
                          "Every case decodes both cameras and stitches them, because the detector runs on the "
                          "stitched panorama. The baseline is that same graph without the detector"):
                self.assertIn(label, report)
            self.assertEqual(json.loads((output / "original-state-check.json").read_text()), {"unchanged": True})
            self.assertTrue((output / "games/game/left.mp4").is_symlink())
            self.assertTrue((output / "hockey-roles-int8-r2/result.json").is_file())

    def test_amd_suite_runs_what_migraphx_supports(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv = self.fixture(root, "amd")
            with mock.patch.object(detection, "prepare_int8") as prepare:
                code, text = self.run_suite(environment, argv + ["--models=distilled-hockey-roles-s"])
            self.assertEqual(code, 0, text)
            prepare.assert_not_called()
            summary = json.loads((root / "output/summary.json").read_text())
            self.assertEqual(sorted(summary["summary"]),
                             ["baseline", "distilled-hockey-roles-s-fp16", "distilled-hockey-roles-s-fp32"])
            self.assertEqual(summary["runs"][1]["detector"]["detections"], 120)
            self.assertEqual(text.count("Not run: distilled-hockey-roles-s · INT8: AMD detection"), 2)
            self.assertIn("Completed 6/6 runs", text)
            report = (root / "output/REPORT.md").read_text()
            self.assertIn("MIGraphX compiles FP32 or FP16 only", report)
            # The drawing names what runs each stage on this backend, in the header and in the report.
            drawing = "DEC ×2 (VA-API) ━▶ STITCH (HIP) ━▶ [DETECT (MIGraphX)] ━▶ discard · not run: TRACK, CROP, ENC"
            self.assertIn(f"Pipeline: {drawing}\n", text)
            self.assertIn(f"Pipeline: `{drawing}`.", report)
            self.assertIn("- Not run: distilled-hockey-roles-s · BF16: AMD detection runs through MIGraphX", report)
            metadata = json.loads((root / "output/metadata.json").read_text())
            self.assertEqual(sorted(metadata["unavailable"]),
                             ["distilled-hockey-roles-s-bf16", "distilled-hockey-roles-s-int8"])

    def test_one_failing_engine_does_not_end_the_suite(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv = self.fixture(root)
            environment.update(FIXTURE_FAIL="bf16", FIXTURE_PREPARE_FAIL="1")
            code, text = self.run_suite(environment, argv + ["--models=hockey-roles"])
            self.assertEqual(code, 1, text)
            summary = json.loads((root / "output/summary.json").read_text())
            self.assertEqual(sorted(summary["summary"]), ["baseline", "hockey-roles-fp16", "hockey-roles-fp32"])
            # BF16 failed once and was not tried again; INT8 never started.
            self.assertEqual([run["case"] for run in summary["runs"] if not run["valid"]], ["hockey-roles-bf16"])
            self.assertEqual(len(summary["runs"]), 7)
            metadata = json.loads((root / "output/metadata.json").read_text())
            self.assertEqual(metadata["status"], "failed")
            self.assertEqual(metadata["failed"]["hockey-roles-bf16"],
                             "Runtime exited with status 4: TensorRT cannot build this engine")
            self.assertIn("No module named 'onnx'", metadata["failed"]["hockey-roles-int8"])
            self.assertIn("set HSTREAM_INT8_PYTHON", metadata["failed"]["hockey-roles-int8"])
            self.assertIn("Failed: hockey-roles · INT8: INT8 preparation", text)
            self.assertIn("Failed: hockey-roles · BF16", (root / "output/REPORT.md").read_text())
            self.assertFalse([line for line in (root / "launches.log").read_text().splitlines() if "_int8" in line])

    def test_a_run_that_dies_does_not_take_the_later_cases_with_it(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv = self.fixture(root)
            # FP16's first run is killed with the private copy still claimed, as when a
            # library aborts the runtime. The stand-in refuses a claimed game as the runtimes do.
            environment["FIXTURE_CRASH"] = "fp16"
            code, text = self.run_suite(environment, argv + ["--models=hockey-roles", "--precisions=fp32,fp16"])
            self.assertEqual(code, 1, text)
            summary = json.loads((root / "output/summary.json").read_text())
            self.assertEqual({name: row["runs"] for name, row in summary["summary"].items()},
                             {"baseline": 2, "hockey-roles-fp32": 2})
            self.assertEqual([(run["case"], run["repetition"]) for run in summary["runs"] if not run["valid"]],
                             [("hockey-roles-fp16", 1)])
            metadata = json.loads((root / "output/metadata.json").read_text())
            self.assertEqual(metadata["failed"], {
                "hockey-roles-fp16": "Runtime was ended by signal 9 (SIGKILL): decoder library aborted"})
            self.assertNotIn("owned by pipeline", text)
            self.assertFalse((root / "output/games/game/_hockeymon/game-operation.yaml").exists())
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv = self.fixture(root)
            # The INT8 sampling pass claims the copy too, and can die the same way.
            environment["FIXTURE_PREPARE_FAIL"] = "crash"
            code, text = self.run_suite(environment, argv + ["--models=hockey-roles", "--precisions=fp32,int8",
                                                             "--repetitions=1"])
            self.assertEqual(code, 1, text)
            summary = json.loads((root / "output/summary.json").read_text())
            self.assertEqual(sorted(summary["summary"]), ["baseline", "hockey-roles-fp32"])
            self.assertIn("INT8 preparation exited with status -9", text)
            self.assertNotIn("owned by pipeline", text)

    def test_preferences_that_appear_during_the_suite_stop_it(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv = self.fixture(root)
            # The stand-in writes the account's first-run preferences, as a runtime without the
            # managed-runtime marker does. The suite cannot tell that from changed settings.
            environment["FIXTURE_CREATE_PREFERENCES"] = "1"
            with self.assertRaisesRegex(ValueError, "Configuration changed during the benchmark"):
                self.run_suite(environment, argv + ["--models=hockey-roles", "--precisions=fp32"])
            metadata = json.loads((root / "output/metadata.json").read_text())
            self.assertEqual(metadata["status"], "failed")
            self.assertEqual(len((root / "launches.log").read_text().splitlines()), 1)

    def test_a_run_that_measured_something_else_fails_its_case(self):
        # The runtime's own record and graph decide whether a number is the case's.
        for misreport, selection, case, message in (
                ("precision", "--precisions=fp16", "hockey-roles-fp16",
                 "Runtime measured nvidia config_infer_m_fp16.yaml at fp32, not nvidia config_infer_m_fp16.yaml "
                 "at fp16"),
                ("baseline", "--precisions=fp16", "baseline", "Unexpected stages in benchmark graph"),
                ("engine", "--precisions=int8", "hockey-roles-int8", "not the prepared engine")):
            with self.subTest(misreport=misreport), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                environment, argv = self.fixture(root)
                environment["FIXTURE_MISREPORT"] = misreport
                code, text = self.run_suite(environment, argv + ["--models=hockey-roles", selection,
                                                                 "--repetitions=1"])
                self.assertEqual(code, 1, text)
                metadata = json.loads((root / "output/metadata.json").read_text())
                self.assertEqual(list(metadata["failed"]), [case])
                self.assertIn(message, metadata["failed"][case])
                summary = json.loads((root / "output/summary.json").read_text())
                self.assertNotIn(case, summary["summary"])

    def test_a_build_that_cannot_name_its_tensorrt_fails_int8(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv = self.fixture(root)
            environment["FIXTURE_NO_RUNTIME_INFO"] = "1"
            code, text = self.run_suite(environment, argv + ["--models=hockey-roles", "--precisions=fp32,int8",
                                                             "--repetitions=1"])
            # Not "no engine yet": the suite cannot tell which engine this build would load.
            self.assertEqual(code, 1, text)
            self.assertIn("Failed: hockey-roles · INT8: INT8 preparation: the CLI did not report its TensorRT "
                          "runtime and GPU", text)
            self.assertNotIn("Not run:", text)
            summary = json.loads((root / "output/summary.json").read_text())
            self.assertEqual(sorted(summary["summary"]), ["baseline", "hockey-roles-fp32"])

    def test_a_preparation_that_goes_silent_is_stopped(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv = self.fixture(root)
            # One that takes longer than the bound but keeps writing is left to finish.
            environment["FIXTURE_PREPARE_SLOW"] = "1"
            code, text = self.run_suite(environment, argv + ["--models=hockey-roles", "--precisions=int8",
                                                             "--repetitions=1", "--prepare-timeout=2"])
            self.assertEqual(code, 0, text)
            self.assertIn("✓ INT8 · hockey-roles: prepared", text)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv = self.fixture(root)
            (root / "preparer.py").write_text(SLEEPER)
            environment["FIXTURE_PID"] = str(root / "fixture.pid")
            # The stand-in has no handler: started with interrupts ignored, as a background job of
            # a script is, it would sit out the whole wait of a stop.
            with mock.patch.object(bench, "FINISH_SECONDS", 1):
                code, text = self.run_suite(environment, argv + ["--models=hockey-roles", "--precisions=fp32,int8",
                                                                 "--repetitions=1", "--prepare-timeout=1"])
            self.assertEqual(code, 1, text)
            self.assertIn("Failed: hockey-roles · INT8: INT8 preparation: INT8 preparation wrote nothing for 1 "
                          "seconds", text)
            self.assertTrue(gone(int((root / "fixture.pid").read_text())))
            summary = json.loads((root / "output/summary.json").read_text())
            self.assertEqual(sorted(summary["summary"]), ["baseline", "hockey-roles-fp32"])

    def test_a_run_is_a_minute_by_default_and_its_first_quarter_is_warmup(self):
        for length, seconds, warmup in (([], 60, 15), (["--seconds=8"], 8, 2), (["--seconds=30.5"], 30.5, 7.625)):
            with self.subTest(length=length), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                environment, argv = self.fixture(root)
                argv = [a for a in argv if not a.startswith(("--seconds", "--repetitions"))] + length
                # The stand-in's recording ends at once, inside the warmup of a run this long.
                code, text = self.run_suite(environment, argv + ["--models=hockey-roles", "--precisions=fp32"],
                                            bench.WARMUP_FRACTION)
                self.assertEqual(code, 1, text)
                metadata = json.loads((root / "output/metadata.json").read_text())
                settings = metadata["settings"]
                self.assertEqual((settings["seconds"], settings["warmup"], settings["repetitions"],
                                  settings["timeout"], settings["prepare_timeout"]), (seconds, warmup, 3, 3600, 3600))
                self.assertEqual(metadata["failed"]["baseline"],
                                 "Fewer than three steady FPS samples; use more --seconds, a smaller "
                                 "--perf-interval or a longer recording")
                self.assertIn(f"3 repetitions · each run {seconds:g} s from its first frame, the first quarter "
                              f"({warmup:g} s) warmup", text)
        # The warmup is not an option of its own: it follows the length.
        for bad, message in ((["--seconds=0"], "seconds positive and below timeout"),
                             (["--seconds=-5"], "seconds positive and below timeout"),
                             (["--seconds=7200"], "seconds positive and below timeout"),
                             (["--repetitions=0"], "repetitions and prepare-timeout must be positive"),
                             (["--prepare-timeout=0"], "repetitions and prepare-timeout must be positive"),
                             (["--warmup=5"], "unrecognized arguments: --warmup=5")):
            with self.subTest(bad=bad), mock.patch.object(sys, "stderr", io.StringIO()) as stderr:
                with self.assertRaises(SystemExit):
                    detection.main(["--game-id=game"] + bad)
                self.assertIn(message, stderr.getvalue())

    def test_int8_without_preparation_or_tools(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv = self.fixture(root)
            code, text = self.run_suite(environment, argv + ["--models=hockey-roles", "--precisions=int8",
                                                             "--no-prepare-int8", "--repetitions=1"])
            self.assertEqual(code, 0, text)
            self.assertIn("Not run: hockey-roles · INT8: no prepared INT8 engine", text)
            self.assertFalse((root / "output/int8-hockey-roles").exists())
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv = self.fixture(root)
            (root / "build/bazel-bin/src/apps/int8-calib-builder/int8-calib-builder").unlink()
            code, text = self.run_suite(environment, argv + ["--models=hockey-roles", "--precisions=int8",
                                                             "--repetitions=1"])
            self.assertEqual(code, 1, text)
            self.assertIn("int8-calib-builder; run with --build", text)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv = self.fixture(root)
            # An engine at the bundled path, from legacy calibration, counts as prepared.
            engine = root / "home/models/config_infer_m.onnx_b2_gpu0_Test_GPU_int8.engine"
            engine.parent.mkdir(parents=True)
            engine.write_bytes(b"legacy")
            code, text = self.run_suite(environment, argv + ["--models=hockey-roles", "--precisions=int8",
                                                             "--repetitions=1"])
            self.assertEqual(code, 0, text)
            self.assertIn(f"already prepared · {engine}", text)

    def test_build_adds_int8_tools_only_when_int8_will_be_prepared(self):
        for extra, backend, expected in (([], "nvidia", detection.INT8_TARGETS), (["--no-prepare-int8"], "nvidia", ()),
                                         (["--precisions=fp32,fp16"], "nvidia", ()), ([], "amd", ())):
            with self.subTest(extra=extra, backend=backend), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                environment, argv = self.fixture(root, backend)
                argv = [a for a in argv if not a.startswith("--runner")] + ["--build", "--repetitions=1"] + extra
                with mock.patch.object(bench, "build_runtime", return_value=root / "build/run.sh") as build:
                    code, text = self.run_suite(environment, argv)
                self.assertEqual(code, 0, text)
                self.assertEqual(build.call_args.kwargs, {"prepare_stitching": True, "prepare_detection": True,
                                                          "targets": expected})

    def test_amd_detection_build_prepares_private_migraphx(self):
        with tempfile.TemporaryDirectory() as directory:
            args = SimpleNamespace(build_root=Path(directory), bazel="bazelisk", gpu_type="amd")
            with mock.patch.dict(os.environ, {"PATH": os.defpath, "HSTREAM_AMD_VA_RUNTIME": "/pinned"}, clear=True), \
                 mock.patch.object(bench.shutil, "copy2"), mock.patch.object(bench, "run_build_command") as run:
                bench.build_runtime(args, prepare_stitching=True, prepare_detection=True,
                                    targets=detection.INT8_TARGETS)
                self.assertEqual(run.call_args_list[0].args[0][-1], "private-amd-migraphx")
                self.assertEqual(run.call_args.args[0][-3:], ["//src/apps/hstream-cli:hstream-cli",
                                                              *detection.INT8_TARGETS])
                run.reset_mock()
                os.environ["HSTREAM_AMD_MIGRAPHX_RUNTIME"] = "/pinned-migraphx"
                bench.build_runtime(args, prepare_stitching=True, prepare_detection=True)
                run.assert_called_once()
                self.assertEqual(run.call_args.args[0][-1], "//src/apps/hstream-cli:hstream-cli")

    def test_cancellation_retires_the_measured_run_and_the_preparation(self):
        for stage in ("prepare", "measure"):
            with self.subTest(stage=stage), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                environment, argv = self.fixture(root)
                if stage == "prepare":
                    (root / "preparer.py").write_text(SLEEPER)
                else:
                    for tool in (root / "build/run.sh", root / "build/bazel-bin/src/apps/hstream-cli/hstream-cli"):
                        tool.write_text(SLEEPER)
                    argv.append("--precisions=fp32")
                environment["FIXTURE_PID"] = str(root / "fixture.pid")
                driver = root / "driver.py"
                driver.write_text(DRIVER.format(scripts=str(Path(detection.__file__).parent), argv=argv))
                parent = subprocess.Popen([sys.executable, str(driver)], env=environment, stdout=subprocess.DEVNULL,
                                          stderr=subprocess.DEVNULL)
                try:
                    deadline = time.monotonic() + 20
                    while not (root / "fixture.pid").exists() and time.monotonic() < deadline:
                        time.sleep(0.02)
                    self.assertTrue((root / "fixture.pid").exists())
                    child = int((root / "fixture.pid").read_text())
                    began = time.monotonic()
                    parent.send_signal(signal.SIGTERM)
                    # The signal ends the suite; the stand-in would otherwise run for minutes.
                    self.assertEqual(parent.wait(timeout=20), 128 + signal.SIGTERM)
                    self.assertLess(time.monotonic() - began, 15)
                    self.assertTrue(gone(child))
                    metadata = json.loads((root / "output/metadata.json").read_text())
                    self.assertEqual(metadata["status"], "failed")
                    self.assertIn("cancelled", metadata["error"])
                    self.assertTrue((root / "output/REPORT.md").is_file())
                finally:
                    if parent.poll() is None:
                        parent.kill()
                        parent.wait()

    def lose_terminal(self, term, measuring, controlling=True, ignore_hangup=False):
        """Run a suite on a pseudo-terminal, close it during a measured run, and return (status, metadata)."""
        # With `controlling`, the pseudo-terminal becomes the command's controlling terminal, as a shell's is.
        session = ("import fcntl, os, sys, termios\nos.setsid()\nfcntl.ioctl(1, termios.TIOCSCTTY, 0)\n"
                   "os.execv(sys.argv[1], sys.argv[1:])")
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv = self.fixture(root)
            for tool in (root / "build/run.sh", root / "build/bazel-bin/src/apps/hstream-cli/hstream-cli"):
                tool.write_text(SLEEPER)
            environment.update(FIXTURE_PID=str(root / "fixture.pid"), TERM=term, COLUMNS="120", LINES="40")
            driver = root / "driver.py"
            text = DRIVER.format(scripts=str(Path(detection.__file__).parent), argv=argv + ["--precisions=fp32"])
            if ignore_hangup:
                default = "signal.signal(signal.SIGHUP, signal.SIG_DFL)"
                self.assertEqual(text.count(default), 1)
                text = text.replace(default, "signal.signal(signal.SIGHUP, signal.SIG_IGN)")
            driver.write_text(text)
            command = [sys.executable, str(driver)]
            if controlling:
                command = [sys.executable, "-c", session] + command
            master, slave = pty.openpty()
            # Without `controlling` the command is a session with no controlling terminal at all.
            process = subprocess.Popen(command, env=environment, stdin=subprocess.DEVNULL, stdout=slave, stderr=slave,
                                       start_new_session=not controlling)
            os.close(slave)
            try:
                shown = b""
                deadline = time.monotonic() + 30
                while time.monotonic() < deadline and not ((root / "fixture.pid").exists() and measuring in shown):
                    if select.select([master], [], [], 0.1)[0]:
                        shown += os.read(master, 65536)
                self.assertIn(measuring, shown)  # A run is being measured.
                child = int((root / "fixture.pid").read_text())
                began = time.monotonic()
                os.close(master)  # Nobody holds the terminal any more.
                master = None
                status = process.wait(timeout=30)
                self.assertLess(time.monotonic() - began, 15)
                self.assertTrue(gone(child))
                return status, json.loads((root / "output/metadata.json").read_text())
            finally:
                if master is not None:
                    os.close(master)
                if process.poll() is None:
                    process.kill()
                    process.wait()

    def test_a_terminal_that_goes_away_exits_as_a_hangup(self):
        # With the live panel, and with the plain lines of a terminal that cannot be redrawn.
        for term, measuring in (("xterm", b"running"), ("dumb", b"Measuring No detector")):
            with self.subTest(term=term):
                status, metadata = self.lose_terminal(term, measuring)
                # The kernel hangs the session up, and the hangup is the whole outcome: the draw that
                # found the terminal gone does not record the interrupted case as failed.
                self.assertEqual(status, 128 + signal.SIGHUP)
                self.assertEqual((metadata["status"], metadata["error"], metadata["failed"]),
                                 ("failed", "Benchmark cancelled by SIGHUP", {}))

    def test_a_terminal_that_is_only_the_output_ends_the_suite_on_its_failed_write(self):
        # No signal comes with the loss of a terminal that is not the controlling one.
        status, metadata = self.lose_terminal("xterm", b"running", controlling=False)
        self.assertEqual(status, 1)
        self.assertEqual((metadata["status"], metadata["error"]), ("failed", "[Errno 5] Input/output error"))

    def test_an_ignored_hangup_leaves_the_failed_write_to_end_the_suite(self):
        # The caller ignores the hangup, as under nohup, but the suite's output is still the
        # terminal that closes: nothing cancels the suite, and its next write fails.
        status, metadata = self.lose_terminal("xterm", b"running", ignore_hangup=True)
        self.assertEqual(status, 1)
        self.assertEqual((metadata["status"], metadata["error"]), ("failed", "[Errno 5] Input/output error"))

    # The panel is drawn at this size, whatever terminal the test itself runs in.
    @mock.patch.dict(os.environ, {"TERM": "xterm", "COLUMNS": "120", "LINES": "40"}, clear=True)
    def test_a_lost_terminal_leaves_the_signal_as_the_outcome(self):
        class Lost(Terminal):
            """A terminal that goes away, and hangs the suite up, at the first write that holds `mark`."""
            mark = None

            def write(self, text):
                if self.mark is not None and self.mark in text:
                    bench.CANCEL_SIGNAL = signal.SIGHUP
                    raise OSError(errno.EIO, "terminal closed")
                return super().write(text)

        def raised(draw):
            """What a draw raises: the hangup, or the write error that stood in for it."""
            try:
                draw()
            except (OSError, bench.Cancelled) as error:
                return type(error), getattr(error, "number", None)
            finally:
                bench.CANCEL_SIGNAL = None

        def lost(mark=None):
            stream = Lost()
            stream.mark = mark
            console, args = self.console(stream, cases)
            return stream, console, args

        hangup = (bench.Cancelled, signal.SIGHUP)
        cases, _ = detection.plan(MODELS[:1], ("fp32",), "nvidia", Path("/nowhere"), 0)
        summary = {"baseline": {"fps": 100, "hardware": {}},
                   "hockey-roles-fp32": {"fps": 40, "bottleneck": "GPU limited", "hardware": {}}}
        try:
            # A line of the log.
            stream, console, args = lost("a line of its own")
            self.assertEqual(raised(lambda: console.write("a line of its own")), hangup)

            # The header's pipeline, which is drawn apart from the lines around it.
            stream, console, args = lost("Pipeline: ")
            started = []

            def start():
                with console.watch(args, cases):
                    started.append(stream.mark)
            self.assertEqual(raised(start), hangup)
            self.assertNotIn("Pipeline", stream.getvalue())

            # The panel's first draw, which comes before any run: the suite never starts.
            stream, console, args = lost("Ctrl+C stops the active run")
            self.assertEqual(raised(start), hangup)
            self.assertIn("Pipeline: ", stream.getvalue())
            self.assertEqual(started, [])

            # The live panel, redrawn.
            stream, console, args = lost()
            seen = []
            with console.watch(args, cases):
                console.case(cases[0], 1, 2)
                stream.mark = "Ctrl+C stops the active run"
                seen.append(raised(lambda: console.tick(force=True)))
                stream.mark = None
            self.assertEqual(seen, [hangup])

            # The panel is taken down on the way out of the suite.
            stream, console, args = lost()

            def leave():
                with console.watch(args, cases):
                    console.case(cases[0], 1, 2)
                    stream.mark = ""  # From here on, whatever is written.
            self.assertEqual(raised(leave), hangup)
            self.assertIsNone(console.live)

            # The tables after the last run: the results and the evidence.
            for mark in ("Detection results", "Bottleneck evidence"):
                stream, console, args = lost(mark)
                self.assertEqual(raised(lambda: console.summary(summary, Path("/tmp/report.md"), args)), hangup, mark)
                self.assertNotIn("Report:", stream.getvalue())

            # Without a signal, a terminal that fails is an error of its own.
            stream, console, args = lost()
            with mock.patch.object(console.console, "print", side_effect=OSError(errno.EIO, "terminal closed")):
                self.assertEqual(raised(lambda: console.write("a line")), (OSError, None))
        finally:
            bench.CANCEL_SIGNAL = None

    def test_terminals_that_cannot_draw_the_panel_get_plain_lines(self):
        cases, _ = detection.plan(MODELS[:1], ("fp32",), "nvidia", Path("/nowhere"), 0)
        stream = Terminal()
        with mock.patch.dict(os.environ, {"TERM": "unknown"}, clear=True):
            console = detection.Console(stream)
        self.assertFalse(console.color)
        args = SimpleNamespace(game_id="example", repetitions=1, seconds=60, warmup=5, gpu_type="nvidia",
                               gpu_name="NVIDIA Test GPU", model_list=MODELS[:1], cases=cases, unavailable={},
                               failed={})
        with console.watch(args, cases):
            self.assertIsNone(console.live)
            console.case(cases[1], 1, 1)
        self.assertIn("Measuring hockey-roles · FP32", stream.getvalue())
        self.assertNotIn("\033", stream.getvalue())
        # A character the terminal's encoding lacks becomes "?" instead of ending the suite.
        raw = io.BytesIO()
        legacy = io.TextIOWrapper(raw, encoding="latin-1")
        with mock.patch.dict(os.environ, {"TERM": "xterm"}, clear=True):
            detection.Console(legacy).write("  ✓ Round 1 · hockey-roles · FP32: 60.00 FPS")
        legacy.flush()
        self.assertEqual(raw.getvalue(), b"  ? Round 1 \xb7 hockey-roles \xb7 FP32: 60.00 FPS\n")
        # The header's pipeline has arrows such a stream can show.
        raw = io.BytesIO()
        legacy = io.TextIOWrapper(raw, encoding="latin-1")
        with mock.patch.dict(os.environ, {"TERM": "xterm"}, clear=True):
            console = detection.Console(legacy)
            with console.watch(args, cases):
                pass
        legacy.flush()
        self.assertIn(b"Pipeline: DEC x2 (NVDEC) -> STITCH (CUDA) -> [DETECT (TensorRT)] -> discard, not run: "
                      b"TRACK, CROP, ENC", raw.getvalue())

    @mock.patch.dict(os.environ, {"TERM": "xterm", "COLUMNS": "100", "LINES": "40"}, clear=True)
    def test_panel_marks_the_detector_off_in_the_baseline_and_fits_a_short_terminal(self):
        def rows(console):
            recorder = bench.RichConsole(width=100, record=True, file=io.StringIO(), color_system=None)
            recorder.print(console.render())
            return recorder.export_text().splitlines()

        cases = [detection.Case()] + [detection.Case(MODELS[0], precision) for precision in ("fp32", "fp16")]
        console, args = self.console(Terminal(), cases)
        with console.watch(args, cases):
            # The baseline runs without the detector: its box stays, marked off.
            console.case(cases[0], 1, 2)
            tall = rows(console)
            self.assertRegex(tall[2], r"│ DEC ×2 │ ━▶ │ STITCH │ ━▶ │ DETECT │ ━▶ discard")
            self.assertRegex(tall[3], r"│ NVDEC  │    │  CUDA  │    │  off   │")
            self.assertTrue([row for row in tall if "No detector (baseline)" in row and "running" in row], tall)
            # The boxes need a row to spare under the panel. Without it the pipeline is one line.
            # The drawing is the panel's first six rows; a row below them shows a clock.
            console.console.height = len(tall) + 1
            spare = rows(console)
            self.assertEqual((len(spare), spare[:6]), (len(tall), tall[:6]))
            console.console.height = len(tall)
            short = rows(console)
            self.assertEqual(len(short), len(tall) - 4)
            self.assertIn("DEC ×2 (NVDEC) ━▶ STITCH (CUDA) ━▶ discard · off: DETECT · not run: TRACK, CROP, ENC",
                          short[1])
            self.assertNotIn("│ DETECT │", "\n".join(short))
            # The sampling pass of an INT8 preparation has no detector in its graph at all.
            console.console.height = 40
            console.prepare(MODELS[0], "sampling stitched frames across the recording")
            preparing = "\n".join(rows(console))
            self.assertIn("INT8 sample stills", preparing)
            self.assertIn("not run: DETECT, TRACK, CROP, ENC", preparing)

    def test_results_tables_keep_their_titles_on_one_line(self):
        cases = [detection.Case(), detection.Case(MODELS[0], "fp32")]
        stream = io.StringIO()
        console = detection.Console(stream)
        args = SimpleNamespace(cases=cases, model_list=MODELS[:1], unavailable={}, failed={})
        # One model at one precision makes a table narrower than its title.
        console.summary({"baseline": {"fps": 100, "hardware": {"gpu_percent": 31}},
                         "hockey-roles-fp32": {"fps": 40, "bottleneck": "GPU limited",
                                               "hardware": {"gpu_percent": 84}}}, Path("/tmp/report.md"), args)
        for title in ("Detection results · mean FPS on stitched frames", "GPU utilization while measuring"):
            self.assertIn(title, stream.getvalue())
        # The second table is the detectors' load: the baseline's counter alone does not draw it.
        stream = io.StringIO()
        detection.Console(stream).summary(
            {"baseline": {"fps": 100, "hardware": {"gpu_percent": 31}},
             "hockey-roles-fp32": {"fps": 40, "bottleneck": "GPU limited", "hardware": {}}}, Path("/tmp/report.md"), args)
        self.assertIn("Detection results", stream.getvalue())
        self.assertNotIn("GPU utilization while measuring", stream.getvalue())

    def test_make_target_builds_and_requires_a_game(self):
        makefile = (detection.REPO / "Makefile").read_text()
        self.assertIn("python3 scripts/benchmark_detection.py --build --game-id \"$$GAME_ID\" $(BENCHMARK_ARGS)",
                      makefile)
        self.assertIn("'benchmark-detection  Benchmark the hockey detectors", makefile)
        self.assertIn("@test -n \"$$GAME_ID\" || { echo 'Usage: make benchmark-detection GAME_ID=<game>", makefile)
        self.assertIn(".PHONY: benchmark-stitching benchmark-decode benchmark-detection", makefile)

# Stands in for the shared application on AMD (hstream-cli-one): it prints what the application's stitched
# playback and its detection benchmark print. With FIXTURE_NO_DEVICE_RECORD a detection benchmark's launch
# leaves its device record out.
SHARED_FIXTURE = """#!/usr/bin/env python3
import os, sys, time
args = sys.argv[1:]
with open(os.environ["FIXTURE_LOG"], "a") as log:
    log.write(" ".join(args) + "\\n")
if args == ["--benchmark-backend"]:
    print("amd"); sys.exit(0)
assert sys.argv[0].endswith("/hstream-cli-one"), sys.argv[0]
def option(key):
    return next((a.split("=", 2)[2] for a in args if a.startswith("--options=" + key + "=")), None)
config = option("pipeline.primary-gie.config-file")
assert os.environ["HM_GAME_DIR"] == os.environ["FIXTURE_GAMES"], os.environ["HM_GAME_DIR"]
assert os.environ["HSTREAM_JOB_MANAGED_RUNTIME"] == "1"
assert "--enable-sources=URI-MULTIPLE" in args and "--enable-sinks=FAKE" in args and "--time-limit=86400" in args, args
# The application's own keys: no option of NVIDIA's launcher, no setting of the calibration's, one setting a word.
assert not any(a.startswith(("--gpu-id", "--options=stitching.", "--benchmark-stitching")) or "," in a
               for a in args), args
misreport = os.environ.get("FIXTURE_MISREPORT")
if config is None:
    assert "--stitching-calibration-only" in args and "--benchmark-detection" not in args, args
    assert "--options=pipeline.hmaudio.enable=0" in args and "--options=pipeline.hmaudio0.enable=0" in args, args
    rate = 100
    print("HSTREAM_PIPELINE_MODE mode=stitching-calibration-only downstream-video-stages=disabled")
    print("Enabled bins: \\n  hmstitcher\\n%s  sink0\\n  source0\\n  source1" % (
        "  hmaudio0\\n" if misreport == "audio" else ""))
    print("HSTREAM_STITCHER class=CudaStitchPano cameras=2")
else:
    assert "--benchmark-detection" in args and "--stitching-calibration-only" not in args, args
    name = os.path.basename(config)
    precision = "fp16" if name.endswith("_fp16.yaml") else "fp32"
    rate = {"fp32": 40, "fp16": 60}[precision]
    print("HSTREAM_PIPELINE_MODE mode=detection-benchmark downstream-video-stages=disabled")
    print("Enabled bins: \\n  hmstitcher\\n  primary-gie\\n  sink0\\n  source0\\n  source1")
    print("HSTREAM_DETECTION_BENCHMARK backend=amd source=va-stereo config=%s precision=%s tiled=0 "
          "sink=discard model=/models/detector.onnx" % (name, "fp32" if misreport == "precision" else precision))
    if not os.environ.get("FIXTURE_NO_DEVICE_RECORD"):
        print("HSTREAM_BENCHMARK_DEVICE name=AMD Radeon Test node=/dev/dri/no-such-node")
    print("HSTREAM_STITCHER class=CudaStitchPano cameras=2")
print("**PERF:  Output FPS (Avg)\\tProgress\\tRemaining\\tETA\\tSpeed\\t")
# FIXTURE_CUT, "INDEX RECORDS": the rate line of that index as a record of another thread cuts it: the line's
# beginning, the records, each on a line of its own with an empty line between two, and then the rates.
cut = os.environ.get("FIXTURE_CUT", "").split()
for index, value in enumerate((rate, rate + 1, rate + 2, rate + 3, 1)):
    print("HSTREAM_AMD_FRAME sequence=%d time-ns=1" % value)
    rates = "%d.00 (%d.00)\\t | Video 00:00:02/24:00:00 | Left 23:59:58" % (value, rate)
    if cut and int(cut[0]) == index:
        print("**PERF:  ")
        print("\\n\\n".join("HSTREAM_AMD_FRAME sequence=%d time-ns=2" % (100 + n) for n in range(int(cut[1]))))
        print(rates, flush=True)
    else:
        print("**PERF:  " + rates, flush=True)
    time.sleep(0.03)
if misreport != "ending":
    print("App run successful")
print("HSTREAM_AMD_COMPLETE frames=30 track-observations=0")
if config is not None and misreport != "count":
    print("HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=30 detections=120", flush=True)
"""

# A program of the build that a suite must not start.
NOT_RUN_FIXTURE = """#!/usr/bin/env python3
import os, sys
with open(os.environ["FIXTURE_LOG"], "a") as log:
    log.write("NOT TO BE RUN: " + sys.argv[0] + " " + " ".join(sys.argv[1:]) + "\\n")
sys.exit(97)
"""


def shared_log(config="config_infer_s_fp16.yaml", precision="fp16"):
    """What the shared application's detection benchmark on AMD prints that the driver reads."""
    return ("HSTREAM_PIPELINE_MODE mode=detection-benchmark downstream-video-stages=disabled\n"
            "Enabled bins: \n  hmstitcher\n  primary-gie\n  sink0\n  source0\n  source1\n"
            f"HSTREAM_DETECTION_BENCHMARK backend=amd source=va-stereo config={config} precision={precision} "
            "tiled=1 sink=discard model=/models/s detector.onnx\n"
            "App run successful\n"
            "HSTREAM_AMD_COMPLETE frames=300 track-observations=0\n"
            "HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=300 detections=15000\n")


class SharedGraphTest(unittest.TestCase):
    """`--shared-graph`: the detection suite by the shared application on AMD, beside NVIDIA's form and the AMD
    launcher's."""

    def args(self, root, **changes):
        values = dict(gpu_type="nvidia", runner=Path("/build/run.sh"), binary=Path("/build/hstream-cli"),
                      game_id="game", seconds=60, gpu_id=0, perf_interval=2, start_time="00:05", config_root=root)
        values.update(changes)
        return SimpleNamespace(**values)

    def test_the_two_forms_command_lines_are_the_text_they_were(self):
        with tempfile.TemporaryDirectory() as directory, mock.patch.dict(os.environ, {"HOME": "/home/tester"}):
            root = write_configs(Path(directory))
            for shared_graph in (False, True):
                # The option changes nothing of NVIDIA's lines.
                nvidia = self.args(root, shared_graph=shared_graph)
                options = ["--game-id=game", "--enable-sinks=FAKE", "--time-limit=86400",
                           "--options=stitching.enabled=true",
                           "--start-time=00:05", "--gpu-id=0", "--options=playback.realtime=false",
                           "--options=telemetry.enabled=false",
                           "--options=pipeline.application.enable-perf-measurement=1,"
                           "pipeline.application.perf-measurement-interval-sec=2"]
                self.assertEqual(detection.command(nvidia, detection.Case()),
                                 ["/build/run.sh", "--stitching-calibration-only",
                                  "--options=pipeline.hmaudio.enable=0,pipeline.hmaudio0.enable=0",
                                  "--options=pipeline.hmstitcher.show=0"] + options)
                self.assertEqual(detection.command(nvidia, detection.Case(MODELS[0], "fp16")),
                                 ["/build/run.sh", "--benchmark-detection"] + options + [
                                     f"--options=pipeline.primary-gie.config-file={root / 'config_infer_m_fp16.yaml'}",
                                     "--options=pipeline.primary-gie.model-engine-file="
                                     "/home/tester/models/config_infer_m.onnx_b2_gpu0_{gpu}_fp16.engine"])
            launcher = self.args(root, gpu_type="amd", start_time=None)
            options = ["--game-id=game", "--enable-sinks=FAKE", "--time-limit=86400",
                       "--options=stitching.enabled=true", "--options=runtime.amd.gpu_id=0",
                       "--options=pipeline.application.perf-measurement-interval-sec=2"]
            self.assertEqual(detection.command(launcher, detection.Case()),
                             ["/build/hstream-cli", "--benchmark-stitching"] + options)
            self.assertEqual(detection.command(launcher, detection.Case(MODELS[1], "fp32")),
                             ["/build/hstream-cli", "--benchmark-detection"] + options + [
                                 f"--options=pipeline.primary-gie.config-file={root / 'config_infer_s.yaml'}"])

    def test_the_shared_applications_command_lines(self):
        with tempfile.TemporaryDirectory() as directory:
            root = write_configs(Path(directory))
            args = self.args(root, gpu_type="amd", shared_graph=True, binary=Path("/build/hstream-cli-one"), gpu_id=1)
            options = ["--game-id=game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--time-limit=86400",
                       "--start-time=00:05", "--options=runtime.amd.gpu_id=1", "--options=playback.realtime=false",
                       "--options=telemetry.enabled=false", "--options=pipeline.application.enable-perf-measurement=1",
                       "--options=pipeline.application.perf-measurement-interval-sec=2"]
            # The detection benchmark with its inference file stated; AMD has no engine to state.
            self.assertEqual(detection.one_command(args, detection.Case(MODELS[1], "fp16")),
                             ["/build/hstream-cli-one", "--benchmark-detection"] + options + [
                                 f"--options=pipeline.primary-gie.config-file={root / 'config_infer_s_fp16.yaml'}"])
            # The baseline is the stitched playback with the saved seam: the same graph without the detector.
            self.assertEqual(detection.one_command(args, detection.Case()),
                             ["/build/hstream-cli-one", "--stitching-calibration-only",
                              "--options=pipeline.hmaudio.enable=0", "--options=pipeline.hmaudio0.enable=0"] + options)
            args.start_time = None
            self.assertNotIn("--start-time=00:05", detection.one_command(args, detection.Case()))
            for case in (detection.Case(), detection.Case(MODELS[0], "fp32")):
                argv = detection.one_command(args, case)
                # No option of NVIDIA's launcher or table, no setting of the calibration's, one setting a word.
                self.assertFalse([a for a in argv if a.startswith(("--gpu-id", "--options=stitching.",
                                                                   "--benchmark-stitching")) or "," in a], argv)
                self.assertFalse([a for a in argv if "model-engine-file" in a or "blend" in a], argv)

    def test_the_shared_applications_log_must_match_the_case(self):
        case, config = detection.Case(MODELS[1], "fp16"), Path("/configs/config_infer_s_fp16.yaml")
        self.assertEqual(detection.one_validate_log(shared_log(), case, config),
                         {"model": "/models/s detector.onnx", "tiled": True, "frames": 300, "detections": 15000})
        for text, message in (
                # The launcher's two records, read as the launcher's are.
                (shared_log(precision="fp32"), "at fp32, not amd config_infer_s_fp16.yaml at fp16"),
                (shared_log(config="config_infer_m_fp16.yaml"), "config_infer_m_fp16.yaml"),
                (shared_log().replace("backend=amd", "backend=nvidia"), "nvidia config_infer_s_fp16.yaml"),
                (shared_log().replace("frames=300 detections=15000", "frames=0 detections=0"), "did not complete"),
                (shared_log().replace("HSTREAM_DETECTION_BENCHMARK_COMPLETE", "HSTREAM_OTHER_COMPLETE"),
                 "did not complete"),
                (shared_log().replace("HSTREAM_DETECTION_BENCHMARK backend", "HSTREAM_OTHER backend"), "found 0"),
                (shared_log() + shared_log(precision="fp32"), "found 2"),
                # The application's own account of its graph, as NVIDIA's says it.
                (shared_log().replace("mode=detection-benchmark", "mode=stitching-calibration-only"),
                 "^Runtime did not confirm the detection benchmark graph$"),
                (shared_log().replace("  sink0", "  tracker\n  sink0"), "Unexpected stages"),
                (shared_log().replace("  primary-gie\n", ""), "Unexpected stages"),
                (shared_log().replace("Enabled bins", "Bins"), "^Runtime did not report its enabled stages$"),
                (shared_log().replace("App run successful", "Failed"), "successful completion")):
            with self.assertRaisesRegex(ValueError, message):
                detection.one_validate_log(text, case, config)
        # The launcher's own log is no run of the application's graph, and the application's is read by the
        # launcher's rule as far as that goes: the record and the count.
        launcher = ("HSTREAM_DETECTION_BENCHMARK backend=amd source=va-stereo config=config_infer_s_fp16.yaml "
                    "precision=fp16 tiled=0 sink=discard model=/models/d.onnx\n"
                    "HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=300 detections=15000\n")
        with self.assertRaisesRegex(ValueError, "did not confirm the detection benchmark graph"):
            detection.one_validate_log(launcher, case, config)
        self.assertEqual(detection.validate_log(shared_log(), case, "amd", config)["detections"], 15000)
        # The baseline is read as NVIDIA's is: the stitched playback's stages, and no sound branch among them.
        stitched = ("HSTREAM_PIPELINE_MODE mode=stitching-calibration-only\nEnabled bins: \n  hmstitcher\n  sink0\n"
                    "  source0\n  source1\nHSTREAM_STITCHER class=CudaStitchPano cameras=2\nApp run successful\n")
        detection.validate_baseline(stitched, "nvidia")
        with self.assertRaisesRegex(ValueError, "Unexpected stages"):
            detection.validate_baseline(stitched.replace("  sink0", "  hmaudio0\n  sink0"), "nvidia")

    def shared_fixture(self, root):
        """A fake AMD build with its two programs beside the runner: the shared application's stand-in, and a
        launcher that must not be started."""
        environment, argv = DetectionBenchmarkTest.fixture(self, root, "amd")
        programs = root / "build/bazel-bin/src/apps/hstream-cli"
        cli = programs / "hstream-cli-one"
        cli.write_text(SHARED_FIXTURE)
        cli.chmod(0o755)
        (programs / "hstream-cli").write_text(NOT_RUN_FIXTURE)
        # The host's one AMD display device, as the suite finds it: its directory holds the busy counter.
        card = root / "card"
        card.mkdir()
        (card / "gpu_busy_percent").write_text("37\n")
        self.device = ("AMD GPU 0 (1002:7001 at 0000:fe:00.0)", card)
        return environment, argv + ["--shared-graph", "--models=distilled-hockey-roles-s", "--repetitions=1"], cli

    def run_shared_suite(self, environment, argv, device=None):
        with mock.patch.object(bench, "host_amd_device", return_value=device or self.device) as asked:
            result = DetectionBenchmarkTest.run_suite(self, environment, argv)
        # The suite asks for the device of its own index, once.
        index = int(next((word.split("=", 1)[1] for word in argv if word.startswith("--gpu-id=")), 0))
        self.assertEqual([call.args for call in asked.call_args_list], [(index,)])
        return result

    def test_a_suite_reads_a_rate_line_that_a_record_cut(self):
        # The application's rate line as a record of another thread cuts it: the line's beginning, the record
        # or records, then the rates. This suite's runs are read by the stitching driver's reader: each has
        # the samples and the rate of a run whose lines came whole.
        read = {}
        for cut in (None, "2 1", "0 1", "2 2"):
            with self.subTest(cut=cut), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                environment, argv, _ = self.shared_fixture(root)
                if cut:
                    environment["FIXTURE_CUT"] = cut
                with mock.patch.object(detection, "prepare_int8"):
                    code, text = self.run_shared_suite(environment, argv)
                self.assertEqual(code, 0, text)
                summary = json.loads((root / "output/summary.json").read_text())
                read[cut] = [(run["fps"], [sample["fps"] for sample in run["samples"]]) for run in summary["runs"]]
                log = (root / "output" / (summary["runs"][1]["case"] + "-r1") / "stdout.log").read_text()
                self.assertEqual(log.count("**PERF:  \nHSTREAM_AMD_FRAME sequence=100 time-ns=2\n"), 1 if cut else 0)
        self.assertEqual([(fps, len(samples)) for fps, samples in read[None]], [(102, 5), (42, 5), (62, 5)])
        for cut in ("2 1", "0 1", "2 2"):
            self.assertEqual(read[cut], read[None])

    def test_whole_suite_by_the_shared_application(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, cli = self.shared_fixture(root)
            with mock.patch.object(detection, "prepare_int8") as prepare:
                code, text = self.run_shared_suite(environment, argv)
            self.assertEqual(code, 0, text)
            prepare.assert_not_called()
            output = root / "output"
            summary = json.loads((output / "summary.json").read_text())
            self.assertEqual(sorted(summary["summary"]),
                             ["baseline", "distilled-hockey-roles-s-fp16", "distilled-hockey-roles-s-fp32"])
            self.assertEqual(summary["runs"][1]["detector"],
                             {"model": "/models/detector.onnx", "tiled": False, "frames": 30, "detections": 120})
            # Read by the application's own FPS column.
            self.assertEqual([run["fps"] for run in summary["runs"]], [102, 42, 62])
            self.assertTrue(all(run["fps_per_pair"] == run["fps"] for run in summary["runs"]))
            launches = (root / "launches.log").read_text().splitlines()
            # The backend's question, then the three runs: hstream-cli-one itself, never the launcher.
            self.assertEqual(launches[0], "--benchmark-backend")
            self.assertEqual(len(launches), 4)
            self.assertEqual(launches[1],
                             "--stitching-calibration-only --options=pipeline.hmaudio.enable=0 "
                             "--options=pipeline.hmaudio0.enable=0 --game-id=game --enable-sources=URI-MULTIPLE "
                             "--enable-sinks=FAKE --time-limit=86400 --options=runtime.amd.gpu_id=0 "
                             "--options=playback.realtime=false --options=telemetry.enabled=false "
                             "--options=pipeline.application.enable-perf-measurement=1 "
                             "--options=pipeline.application.perf-measurement-interval-sec=1")
            self.assertEqual(launches[2],
                             "--benchmark-detection --game-id=game --enable-sources=URI-MULTIPLE "
                             "--enable-sinks=FAKE --time-limit=86400 --options=runtime.amd.gpu_id=0 "
                             "--options=playback.realtime=false --options=telemetry.enabled=false "
                             "--options=pipeline.application.enable-perf-measurement=1 "
                             "--options=pipeline.application.perf-measurement-interval-sec=1 "
                             f"--options=pipeline.primary-gie.config-file={root / 'configs/config_infer_s.yaml'}")
            metadata = json.loads((output / "metadata.json").read_text())
            self.assertEqual((metadata["status"], metadata["gpu_type"], metadata["settings"]["shared_graph"]),
                             ("complete", "amd", True))
            self.assertNotIn("form", metadata)
            self.assertEqual(metadata["binary"], str(cli))
            self.assertEqual(metadata["runtime_hashes"], {str(cli): bench.digest(cli)})
            self.assertEqual(sorted(metadata["unavailable"]),
                             ["distilled-hockey-roles-s-bf16", "distilled-hockey-roles-s-int8"])
            # The device: the baseline, a plain stitched playback, says no record and is the host's one device;
            # a detection benchmark's launch says its record, which names the run.
            self.assertNotIn("gpu_name", summary["runs"][0])
            self.assertEqual([run["gpu_name"] for run in summary["runs"][1:]], ["AMD Radeon Test"] * 2)
            report = (output / "REPORT.md").read_text()
            self.assertIn("The shared application on AMD (`hstream-cli-one`) runs its unpaced stitched playback with "
                          "the MIGraphX detector on every stitched frame, into the sink that discards. The rink "
                          "filter, tracker, play tracker and crop are off. MIGraphX compiles FP32 or FP16 only. This "
                          "is another graph than the AMD launcher's benchmark, which is a loop of its own over raw "
                          "pairs: the two programs' numbers are not comparable.", report)
            self.assertNotIn("AMD reads synchronized camera pairs", report)
            self.assertNotIn("NVIDIA runs the unpaced stitching-only graph", report)
            drawing = "DEC ×2 (VA-API) ━▶ STITCH (HIP) ━▶ [DETECT (MIGraphX)] ━▶ discard · not run: TRACK, CROP, ENC"
            self.assertIn(f"Pipeline: `{drawing}`.", report)
            self.assertIn("Completed 3/3 runs", text)

    def test_a_run_that_says_no_record_is_read_by_the_hosts_one_device(self):
        # No record at all, as from a build before the record: every run is the host's one device's.
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_fixture(root)
            environment["FIXTURE_NO_DEVICE_RECORD"] = "1"
            with mock.patch.object(bench, "TELEMETRY_INTERVAL_SECONDS", 0):
                code, text = self.run_shared_suite(environment, argv)
            self.assertEqual(code, 0, text)
            summary = json.loads((root / "output/summary.json").read_text())
            self.assertFalse(any("gpu_name" in run for run in summary["runs"]))
            for run in summary["runs"]:
                self.assertEqual(json.loads((root / f"output/{run['case']}-r1/hardware.json").read_text())["provider"],
                                 "amdgpu-sysfs", run["case"])
            self.assertEqual(json.loads((root / "output/metadata.json").read_text())["gpu_name"],
                             "AMD GPU 0 (1002:7001 at 0000:fe:00.0)")

    def test_a_run_that_says_no_record_on_a_host_of_two_devices_has_no_counters(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_fixture(root)
            environment["FIXTURE_NO_DEVICE_RECORD"] = "1"
            with mock.patch.object(bench, "TELEMETRY_INTERVAL_SECONDS", 0):
                code, text = self.run_shared_suite(environment, argv + ["--gpu-id=1"], ("AMD GPU 1", None))
            self.assertEqual(code, 0, text)
            summary = json.loads((root / "output/summary.json").read_text())
            self.assertTrue(all(run["valid"] and not run["hardware"] for run in summary["runs"]))
            metadata = json.loads((root / "output/metadata.json").read_text())
            self.assertEqual((metadata["gpu_name"], metadata["settings"]["amd_device"]), ("AMD GPU 1", None))

    def test_a_run_of_the_shared_application_that_measured_something_else_fails_its_case(self):
        for misreport, case, message in (
                ("precision", "distilled-hockey-roles-s-fp16", "at fp32, not amd config_infer_s_fp16.yaml at fp16"),
                ("count", "distilled-hockey-roles-s-fp32", "AMD runtime did not complete the detection case"),
                ("ending", "distilled-hockey-roles-s-fp32", "Runtime did not report successful completion"),
                ("audio", "baseline", "Unexpected stages in benchmark graph")):
            with self.subTest(misreport=misreport), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                environment, argv, _ = self.shared_fixture(root)
                environment["FIXTURE_MISREPORT"] = misreport
                code, text = self.run_shared_suite(environment, argv)
                self.assertEqual(code, 1, text)
                metadata = json.loads((root / "output/metadata.json").read_text())
                self.assertIn(message, metadata["failed"][case])

    def test_the_program_has_to_be_built(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, cli = self.shared_fixture(root)
            cli.unlink()
            stderr = io.StringIO()
            with mock.patch.dict(os.environ, environment, clear=True), mock.patch("sys.stderr", stderr):
                with self.assertRaises(SystemExit):
                    detection.main(argv)
            self.assertIn(f"Build hstream-cli-one first: missing {cli}", stderr.getvalue())
            self.assertFalse((root / "launches.log").exists())

    def test_without_the_option_each_build_runs_its_own_program(self):
        # The AMD launcher's suite and NVIDIA's, as they were: no card is looked for on the host, and on NVIDIA
        # the option changes nothing.
        for backend, option in (("amd", []), ("nvidia", []), ("nvidia", ["--shared-graph"])):
            with self.subTest(backend=backend, option=option), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                environment, argv = DetectionBenchmarkTest.fixture(self, root, backend)
                one = root / "build/bazel-bin/src/apps/hstream-cli/hstream-cli-one"
                one.write_text(NOT_RUN_FIXTURE)
                one.chmod(0o755)
                with mock.patch.object(detection, "prepare_int8"), \
                     mock.patch.object(bench, "host_amd_device", side_effect=AssertionError("no card is looked for")):
                    code, text = DetectionBenchmarkTest.run_suite(
                        self, environment, argv + option + ["--models=distilled-hockey-roles-s", "--precisions=fp32"])
                self.assertEqual(code, 0, text)
                self.assertNotIn("NOT TO BE RUN", (root / "launches.log").read_text())
                metadata = json.loads((root / "output/metadata.json").read_text())
                self.assertEqual(metadata["binary"], str(root / "build/bazel-bin/src/apps/hstream-cli/hstream-cli"))
                self.assertNotIn("amd_device", metadata["settings"])
                # Each build's report says its own graph.
                report = (root / "output/REPORT.md").read_text()
                own = {"amd": "AMD reads synchronized camera pairs through the Program VA readers",
                       "nvidia": "NVIDIA runs the unpaced stitching-only graph with primary inference"}
                self.assertNotIn("The shared application on AMD", report)
                self.assertIn(own[backend], report)
                self.assertNotIn(own["nvidia" if backend == "amd" else "amd"], report)


if __name__ == "__main__":
    unittest.main()
