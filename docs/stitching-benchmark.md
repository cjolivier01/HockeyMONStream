# Stitching benchmark

Run the current optimized build against an already calibrated recording:

```sh
make benchmark-stitching GAME_ID=caha-golden-bears
```

The target builds `hstream-cli` for the local NVIDIA desktop, ARM64/SBSA or
Jetson host. It runs Laplacian, alpha and hard seam with minimize blend off and
on, plus a source/decode baseline. There is no old/new dependency comparison.
Build caches and runtime launch links live under
`~/.cache/hstream-stitching-benchmark/<host>/` (or `--build-root`), with separate
workspace output bases. The target does not repoint the checkout's `bazel-bin`,
so shared checkouts can retain their desktop and Jetson builds.
Detection, tracking, crop, overlays, audio, display and encoding are disabled.
The runner checks the enabled stages and rejects an unexpected graph.

On a terminal, Rich displays a live dashboard with overall progress, the
current seam and repetition, warmup/measuring status, live FPS, elapsed times,
and each case's completed runs. Video progress and ETA appear when the native
runtime reports them. Completed results remain in the scrollback. The final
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
canvas provenance. It keeps the saved panorama size, compute precision, blend
levels, feather width and normal user/game configuration layers. It changes
only the benchmark's seam/minimize selection and disables pacing and sinks.

Each case processes 60 seconds of video three times. The default start is the
saved Playback start. Runs are sequential, with the case order reversed in
alternate repetitions. The first five wall seconds after the first positive
FPS sample and the last sample are excluded. At least three steady samples
must remain. A fast machine or a short clip may need a longer video interval.
Zero-FPS samples after startup or gaps longer than two sample intervals make a
window invalid. Native instantaneous FPS already spans a stall on recovery;
averaging those values would mismeasure throughput. Inspect CPU/I/O contention,
or increase `--perf-interval` for very slow sources. SIGINT, SIGTERM and SIGHUP
retire the active run and retain its failed result before the benchmark exits.
A slow machine may take substantially longer than 60 wall seconds per case.

```sh
make benchmark-stitching GAME_ID=caha-golden-bears \
  BENCHMARK_ARGS='--start-time=00:04:30 --seconds=30 --repetitions=3 --warmup=3'
```

Additional options include `--gpu-id`, `--timeout` (wall seconds per case),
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

The source/decode diagnostic retains conversion and muxing. It uses both full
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

Desktop telemetry comes from `nvidia-smi`; Jetson uses `tegrastats` and device
clock files. Missing counters stay unknown. A Jetson decoder running at its
maximum clock does not establish saturation. The benchmark does not change
power modes or clocks. Run on an otherwise idle machine and compare the same
recording, calibration, configuration, start point and precision across hosts.

The current AMD Program CLI does not expose Stitching Calibration-only or
stitching-disabled playback. The runner refuses that CLI rather than launching
Program analytics. This existing backend gap is tracked in
[AMD GPU port](amd-gpu.md).
