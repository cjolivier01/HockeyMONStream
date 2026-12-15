# Stitching benchmark

Run the current optimized build against an already calibrated recording:

```sh
make benchmark-stitching GAME_ID=caha-golden-bears
```

The target builds `hstream-cli` for NVIDIA desktop, ARM64/SBSA, Jetson or AMD ROCm.
On AMD it also prepares Program’s private GStreamer VA runtime, or uses the
runtime selected with `HSTREAM_AMD_VA_RUNTIME`.
Both `benchmark-stitching` and `benchmark-decode` select NVIDIA when present and AMD
on AMD-only hosts. Use `GPU_TYPE=amd` or `GPU_TYPE=nvidia` to override detection.
The stitching benchmark runs Laplacian, alpha and hard seam with minimize blend
off and on, plus a source/decode baseline.
Build caches and runtime launch links live under
`~/.cache/hstream-stitching-benchmark/<host>/` (or `--build-root`), with separate
workspace output bases. The target does not repoint the checkout's `bazel-bin`,
so shared checkouts can retain their desktop and Jetson builds.
Detection, tracking, crop, overlays, audio, display and encoding are disabled.
The runner checks the enabled stages and rejects an unexpected graph.

The header and `REPORT.md` draw the GPU stages of the suite,
`DEC ×2 (NVDEC) ━▶ [STITCH (CUDA)] ━▶ discard`, and list the Program stages
that are not run. The stitcher is the stage under test: it has a colour of its
own and, on a plain line, brackets. The live dashboard draws the stages of the
run in hand as boxes, adds the seam and the minimize setting to the stitcher's,
and dims that box and marks it off while the source/decode baseline runs
without it. A terminal with too few rows for the boxes gets the one line in the
dashboard. `scripts/benchmark_pipeline.py` draws it.

On a terminal, Rich displays a live dashboard with overall progress, the
current seam and repetition, warmup/measuring status, live FPS, elapsed times,
and each case's completed runs. A bar shows how far through its minute the
current run is. Completed results remain in the scrollback. The final
table shows minimize off/on side by side with their percentage difference,
followed by bottleneck evidence. Display refreshes are capped at twice per
second on the log reader thread; they do not change the FPS samples.
`NO_COLOR` or `TERM=dumb` disables colors and animation. Redirected output uses
plain progress lines and tables; logs and saved reports contain no color
escapes. In `make` help, this target and the `run-*` targets appear under
**Actions** rather than **Apps**.

Install Python 3, PyYAML, Rich and `ffprobe` or `gst-discoverer-1.0` alongside the normal
build/runtime prerequisites. GStreamer is the fallback for Jetson FFmpeg builds
whose metadata probe selects an unavailable desktop decoder. Probing happens
before timing. The game lives under `~/Videos`, or `$HM_GAME_DIR`. Save its
Stitching Calibration first: the benchmark requires existing maps, seam and
canvas provenance. It keeps the saved panorama size, blend levels, feather width and normal
user/game configuration layers. NVIDIA also uses the saved compute precision. It changes
only the benchmark's seam/minimize selection and disables pacing and sinks.
Runs read the account's preferences and Defaults but never create them.

Each case runs three times. A run lasts 60 wall seconds from its first positive
FPS sample, however much video that is; the runner then interrupts the runtime,
which finishes as it does at the end of a recording. `--seconds` sets another
length. The first quarter of a run is warmup, whatever its length. A sample
reports the frames since the sample before it, and it is counted when that
interval began after the warmup: about 45 samples of the default minute, at one
a second. The comparison allows a tenth of a second, because a sample is
stamped when the runner reads it. For the same reason the runner asks the
runtime to finish a tenth of a second after the run's length, so that the
sample that ends the run is read first, and it counts no sample stamped later
than that. The default start is the saved Playback start. Runs are sequential,
with the case order reversed in alternate repetitions. At least three counted
samples must remain. A coarser `--perf-interval` leaves fewer of them:
`--seconds=20 --perf-interval=5` counts three, or two and fails, depending on
where the first sample with frames falls against the interval. A recording
that ends inside the run ends it early, and the last sample of such a run,
which the end can cut short, is left out. The one exception is a recording
that ends so late that its runtime is still exiting when the run is over: the
runner cannot tell the two ends apart, and counts that sample if it is stamped
inside the run. A faster case gets further into the recording in its minute
than a slower one.
Zero-FPS samples after startup or gaps longer than two sample intervals make a
window invalid. Native instantaneous FPS already spans a stall on recovery;
averaging those values would mismeasure throughput. Inspect CPU/I/O contention,
or increase `--perf-interval` for very slow sources. SIGINT, SIGTERM and SIGHUP
retire the active run and retain its failed result before the benchmark exits;
a hangup the caller already ignores, as under `nohup`, does not.
Loading the calibration before the first frame comes on top of the minute.
A runtime that crashes or is killed is reported with its exit status, the
signal behind it and the last line it wrote. An NVIDIA runtime then leaves its
claim on the private copy of the game, and the runner drops it; the AMD
benchmark takes none.

```sh
make benchmark-stitching GAME_ID=caha-golden-bears \
  BENCHMARK_ARGS='--start-time=00:04:30 --seconds=30 --repetitions=3'
```

Additional options include `--gpu-id`, `--timeout` (wall seconds per run, startup included),
`--games-root` and `--output` (a new directory). To use an existing build without
rebuilding, call the script directly. `--runner` selects a `run.sh` next to that
build's `bazel-bin`, useful for separate build caches on shared source trees:

```sh
python3 scripts/benchmark_stitching.py --game-id=caha-golden-bears \
  --runner=/path/to/runtime/run.sh --output=/path/to/new/results
```

Reports default to `~/benchmarks/stitching-<game>-<host>-<timestamp>/`:

- `REPORT.md` and `summary.json`: FPS, repetition ranges and bottleneck evidence.
- `metadata.json`: host, build/plugin hashes, native revision, dependency pin
  changes, source formats, configuration hashes and original calibration state.
- Per-case directories: exact command, logs, timestamped FPS, hardware samples
  and GStreamer pipeline DOT files.
- `games/`: private state copied with timestamps and links to source videos.
  Recording videos are never copied. Ownership records are not copied.

On NVIDIA the source/decode diagnostic retains conversion and muxing. It uses both full
camera playlists at native geometry but omits stereo alignment trims. Its
source caps negotiate without stitch-input dimensions, which would otherwise
force an RGBA conversion even with stitching disabled. The mux canvas uses
the cameras' display-oriented dimensions, including quarter-turn rotation. Its
reported ceiling is the slower camera's rate, not the sum. It measures the
source path rather than isolated decoder silicon. Mixed camera frame rates
need separate interpretation of the retained per-camera rates.

The report calls a result near the source baseline when it reaches at least
95% of that rate. Decoder utilization of at least 90% provides additional
hardware-decoder evidence. A lower result with GPU utilization of at least 90%
points to GPU stitching/conversion work; this does not distinguish compute
from memory bandwidth. Other cases remain explicitly unresolved instead of
being labeled decoder-bound by subtraction. Use the retained command under
Nsight Systems when CPU scheduling, synchronization or I/O needs isolation.

NVIDIA desktop telemetry comes from `nvidia-smi`. Jetson uses `tegrastats` and device
clock files. Missing counters stay unknown. A Jetson decoder running at its
maximum clock does not establish saturation. The benchmark does not change
power modes or clocks. Run on an otherwise idle machine and compare the same
recording, calibration, configuration, start point and precision across hosts.

AMD runs the paired Program VA readers with the saved clock, start and camera
offsets for all seven cases. The baseline discards the synchronized pairs after
VA conversion. The six stitching cases also run the production HIP FP16
stitcher and release each completed panorama. They preserve saved map geometry,
Laplacian levels and alpha feathering. The runner verifies the resolved seam
and minimize setting for each case. AMD divides completed pairs by the native elapsed time in the steady window
and samples the
selected DRM device's GPU and memory busy counters when the driver exposes them.
Decoder utilization and SM occupancy remain unavailable on AMD.

To measure independent hardware decoders across one or more camera playlists,
use the [decode benchmark](decode-benchmark.md). To measure the detector models
and precisions on the stitched frames, use the
[detection benchmark](detection-benchmark.md).
