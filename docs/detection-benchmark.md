# Detection benchmark

Measure the detector on stitched frames, for each hockey model and precision,
against an already calibrated recording:

```sh
make benchmark-detection GAME_ID=caha-golden-bears
```

By default this runs the default detector and its distilled variant
(`hockey-roles` and `distilled-hockey-roles-s` in `hstream_ui.detector_models`
of `configs/baseline.yaml`) at FP32, FP16, BF16 and INT8, plus a reference run
with no detector. `--models` takes a comma-separated list of catalog ids, or
`all` for every catalogued model; `--precisions` takes a subset.

Every case decodes both cameras and stitches them, because the detector runs on
the stitched panorama. The reference run, shown as **No detector (baseline)**,
is that same decoding and stitching with the detector off, so a case's distance
from it is what the detector costs.

```sh
make benchmark-detection GAME_ID=caha-golden-bears \
  BENCHMARK_ARGS='--models=all --precisions=fp32,fp16 --seconds=30'
```

The target shares its build, backend selection, private game snapshot, timing
rules and report layout with the [stitching benchmark](stitching-benchmark.md):
it builds `hstream-cli` under `~/.cache/hstream-stitching-benchmark/<host>/`,
selects NVIDIA when present and AMD on AMD-only hosts (`GPU_TYPE=amd` or
`GPU_TYPE=nvidia` overrides), links the recording into a private copy, and
never changes the source game. Save the game's Stitching Calibration first.
Install Python 3, PyYAML, Rich and `ffprobe` or `gst-discoverer-1.0`.

## What a run measures

Each case runs three times, from the saved Playback start, with the case order
reversed on alternate repetitions. A run lasts one minute of wall time, counted
from the first rate sample that shows frames, and `--seconds` sets another
length. The first quarter of a run is warmup, whatever its length: 15 seconds
of the default minute. A rate sample reports the frames since the sample before
it, and it is counted when that interval began after the warmup; with a sample
a second, about 45 are counted in the default minute. The runner ends the run
itself, by interrupting the runtime, which finishes as it does at the end of a
recording. A minute covers more video in a faster case than in a slower one.
The three-sample minimum and the stall and gap rules are the stitching
benchmark's.

NVIDIA runs `hstream-cli --benchmark-detection`: the unpaced stitching-only
graph plus primary inference on every stitched frame, into a fake sink. Every
pipeline section with a switch of its own is off, except the camera sources,
the stitcher, the detector and that sink: the rink filter, tracker, play
tracker, crop, analytics, audio and every other output are among them, and no
rink mask is needed. The runner rejects a graph with any other stage. The graph
also fixes a few things that have no switch of their own: the one sink is an
unsynchronized fake sink, the stitcher opens no window and calibrates no field
mask, the detector runs on every frame, nothing loops or rebuilds the graph,
and player analytics and rink framing are out. Beyond those, a setting that
works without a section of its own can stay as the game or the launch
configured it, and the runner cannot see it. A stitcher preview
(`pipeline.hmstitcher.ui-preview`) is one; the directories that make the
application write a file per frame are others
(`pipeline.application.bbox-dir-path`,
`pipeline.application.kitti-track-dir-path`,
`pipeline.primary-gie.infer-raw-output-dir`), and the last of those took a
measured case from 166 to 97 FPS. The suite's own launches set none of these
four. A launch with stitching off is refused. AMD runs the same flag on its own
CLI:
the Program VA readers, the saved HIP stitcher and the MIGraphX detector on
every panorama, with the detections discarded. That stitcher does not rotate
its output: a game whose settings rotate the stitched output, or a launch with
`--stitch-rotate-degrees`, is refused there
([Saved post-stitch rotation](amd-gpu.md#saved-post-stitch-rotation)).

With `--shared-graph` an AMD suite measures the shared application
(`hstream-cli-one`, as in the
[stitching benchmark](stitching-benchmark.md#the-shared-graph-on-amd)), which
runs `--benchmark-detection` as NVIDIA's application does: its unpaced stitched
playback with the MIGraphX detector on every stitched frame, into the sink that
discards, and the two sources, the stitcher, the detector and that sink as its
only stages. Its baseline is that stitched playback without the detector, with
the game's own seam. The runner reads such a run by both accounts: the record
and the count at the end are the AMD launcher's lines, and the graph says of
itself what NVIDIA's says (`HSTREAM_PIPELINE_MODE mode=detection-benchmark`,
the enabled stages, `App run successful`). The count is of the objects the
detector's component put on the frames that left the detector. Before the game
is claimed the application refuses what the launcher's benchmark refuses, in
the launcher's words: a rotated stitched output, stitching that is off, and a
launch that replays a recording's detections or tracks. A detector the AMD
build does not prepare ends the launch at model preparation. The two programs
measure different graphs, and their numbers are not comparable. Each reads its
cameras' compressed packets ahead of the decoders (`playback.read_ahead`,
[GPU throughput](gpu-throughput.md#buffering-recorded-files)); the runner
names no such key, so a suite has what the launch's settings resolve.

Every detector launch states its inference file, and on NVIDIA its engine too,
so a detector or a prepared engine saved in the game cannot stand in for the
case being measured. AMD compiles the model the inference file names, and the
baseline states no detector. Each detector run prints one record of what it
measured,

```text
HSTREAM_DETECTION_BENCHMARK backend=nvidia source=uri-playlists config=<file> precision=<p> tiled=<0|1> sink=fake engine=<path>
```

and the runner fails the case when the file or the precision is not the one it
asked for, when an INT8 run loaded another engine than the prepared one, or when
TensorRT reports that it fell back from FP16. For FP32, FP16 and BF16 the
runtime resolves the engine's location itself, through the engine cache or the
`{gpu}` placeholder, so the runner checks only that the engine's name carries
the precision. The AMD record ends `sink=discard model=<onnx>` instead, and its
completion line counts the frames and detections; both AMD programs say them.
`tiled` is the game's `pipeline.primary-gie.tiled-inference` choice, which the
benchmark leaves alone.

FP32 and FP16 engines are built by nvinfer on a case's first run for a GPU, and
BF16 engines by the startup builder; AMD compiles the model once per precision
into its MIGraphX cache. That happens before the first frame and is outside the
measurement, but it makes the first round slow: several minutes per engine.
`--timeout` (3600 wall seconds per run) covers it.

## INT8

An INT8 case needs an engine prepared from a recording. The benchmark looks for
one first:

1. a bundle under `~/.hstream/tensorrt/recording-int8/` (or `--int8-cache`)
   whose manifest names this model's ONNX, this TensorRT version and this GPU,
   and whose engine still has the recorded hash. One prepared from this game is
   preferred, then the newest;
2. an engine at the bundled INT8 inference file's own path, as legacy
   calibration or a hand-built Q/DQ engine leaves it.

When there is none it prepares one, the way **Prepare INT8 from recording**
does: `scripts/prepare_recording_int8.py` samples stitched frames across the
private copy of the recording, quantizes the model and builds and inspects the
engine. This needs the optional Python environment of
[Detection precision](detection-precision.md) (`onnx`, `onnxruntime`, `numpy`,
`opencv-python-headless`); set `HSTREAM_INT8_PYTHON` to its interpreter when the
`python3` running the benchmark lacks those packages. `HSTREAM_INT8_PREPARER`
and `HSTREAM_INT8_BUILDER` override the tools as they do for the desktop. The
benchmark never edits a game's saved detector.

Preparation decodes and stitches the whole recording once per model, so it can
take as long as playing the game through. It runs before the measurements, and
the engine is kept for later runs on that GPU. One that writes nothing for an
hour (`--prepare-timeout`) is stopped, and INT8 fails for that model, as it
does when the build cannot report its TensorRT version and GPU.
`--no-prepare-int8` measures INT8 only where an engine already exists, and
`--int8-samples` sets the sample count of a new preparation (default:
`hstream_ui.int8_preparation.samples` in `configs/baseline.yaml`). Recording
preparation supports CUDA GPU 0 only.

AMD has no BF16 or INT8: MIGraphX compiles the detector as FP32 or FP16. Those
cases are listed as not run on an AMD host, and the run succeeds.

A case that fails, such as an engine TensorRT cannot build on this GPU, is
recorded and not tried again; the other cases continue and the benchmark exits
with status 1. The failure gives the runtime's exit status, the signal behind it
and the last line it wrote. An NVIDIA runtime that crashes or is killed cannot
release its claim on the private copy of the game, so the runner drops that
claim before the next run, which would otherwise be refused, and every run
after it. The AMD benchmark takes no claim.

Runs read the account's preferences and Defaults but never create them: a first
run on an account would otherwise write `~/.hstream/hstream.yaml` and the suite
would stop on a changed configuration.

## Reading the results

The header and `REPORT.md` draw the GPU stages of the suite, each with what
runs it on this backend:

```text
DEC ×2 (NVDEC) ━▶ STITCH (CUDA) ━▶ [DETECT (TensorRT)] ━▶ discard · not run: TRACK, CROP, ENC
```

The detector is the stage under test, so it has a colour of its own and, on a
plain line, brackets. The live panel draws the stages of the run in hand as
boxes and adds the model and precision to the detector's. While the baseline
runs, the panel keeps that box in place, dimmed and marked off. During an INT8
preparation the drawing is the sampling pass, which has no detector. The
Program stages a benchmark has no part in are listed as not run. A terminal
with too few rows for the boxes gets the one line in the panel, where a stage
that is off is named after the chain (`off: DETECT`), and a stream that cannot
show the arrow gets `->`.

On a terminal, Rich draws a live panel: suite progress, the current model and
precision, engine building, warmup and measuring status, a bar for the run's
minute, live FPS and GPU meters, and a row per case with its last FPS and GPU
utilization. During an
INT8 preparation it shows the stage, the samples taken and how far through the
recording the pass is. Redirected output, `NO_COLOR`, `TERM=dumb` and a
terminal Rich cannot redraw (`TERM=unknown`) get plain progress lines with no
escape sequences, one statement per line; a preparation logs each stage and
every eighth of its samples. A character the terminal's encoding lacks is
written as `?`.

SIGINT, SIGTERM and SIGHUP stop the active run or preparation, write the
reports with the suite marked failed, and exit with 128 plus the signal number.
The suite's controlling terminal closing ends it the same way, as a hangup: a
draw of the suite's console that fails while the signal is pending is that
signal. A line another console writes is not handled so. The announcement of
the build is the stitching benchmark's, and a terminal lost in the instant
between the suite taking over its signals and that line ends the suite on the
failed write, with status 1. A terminal that is only its output, such as a
pseudo-terminal a wrapper holds, sends no signal when it goes away: the next
write to it fails, and the suite stops with status 1 and that error. A hangup
the caller already ignores, as under `nohup`, does not stop the suite; if its
output is still the terminal that closed, the failed write then does, with
status 1.

The final tables give mean FPS per model and precision with the change against
FP32, the mean GPU utilization while measuring, and bottleneck evidence.

A detector case can only be as fast as the no-detector baseline. On a fast GPU
with large sources every case may sit at that baseline, because decode and
stitching limit the pipeline: the frame rate then says nothing about how much
faster the detector could run. GPU utilization and power are what separate such
cases, and the evidence line quotes the GPU utilization with and without the
detector. Below the baseline, a GPU at 90% or more points at GPU work, without
distinguishing compute from memory bandwidth; otherwise CPU pre- and
post-processing or synchronization needs profiling. The report's "added
ms/frame" is the difference of the two frame periods; stages overlap on the
GPU, so it is not an isolated inference time.

Throughput is all this measures. Use `scripts/compare_detection_accuracy.py`
and held-out frames before choosing a faster precision; see
[Detection precision](detection-precision.md).

Reports default to `~/benchmarks/detection-<game>-<host>-<timestamp>/`:

- `REPORT.md` and `summary.json`: FPS, repetition ranges, GPU utilization,
  power and evidence per case, the cases not run and why, and the INT8 engines
  used.
- `metadata.json`: host, build hashes, native revision, source formats, the
  inference files measured with their hashes, and original calibration state.
- Per-case directories: exact command, log, timestamped FPS, hardware samples
  and the detector record. `int8-<model>/` holds a preparation's command and
  log.
- `games/`: private state copied with timestamps and links to source videos.

Additional options are `--gpu-id`, `--start-time`, `--repetitions`,
`--perf-interval`, `--games-root`, `--output` (a new directory) and `--runner`
(a `run.sh` beside an existing build's `bazel-bin`, instead of `--build`; INT8
preparation then needs `int8-calib-builder` and `hstream-assets` in that
build), and on AMD `--shared-graph`.
