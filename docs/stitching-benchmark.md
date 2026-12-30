# Stitching benchmark

Run the current optimized build against an already calibrated recording:

```sh
make benchmark-stitching GAME_ID=caha-golden-bears
```

The target builds `hstream-cli` for NVIDIA desktop, ARM64/SBSA, Jetson or AMD ROCm.
On AMD it also prepares Program’s private GStreamer VA runtime, or uses the
runtime selected with `HSTREAM_AMD_VA_RUNTIME`.
The stitching and decode targets select NVIDIA when present and AMD
on AMD-only hosts. Use `GPU_TYPE=amd` or `GPU_TYPE=nvidia` to override detection.
The stitching benchmark runs Laplacian, alpha and hard seam, each on both of
hm-cupano's stitchers for the game's two cameras, plus a source/decode
baseline: seven cases.
Build caches and runtime launch links live under
`~/.cache/hstream-stitching-benchmark/<host>/` (or `--build-root`), with separate
workspace output bases. The target does not repoint the checkout's `bazel-bin`,
so shared checkouts can retain their desktop and Jetson builds.
Detection, tracking, crop, overlays, audio, display and encoding are disabled.
The runner checks the enabled stages and rejects an unexpected graph.

## Measure stitching without continuous decoding

```sh
make benchmark-stitching-only GAME_ID=caha-golden-bears
```

Use this target when both stitchers keep up with the decoders. It runs the
same six seam and stitcher combinations with one synchronized pair per run.
The report omits the source baseline and its comparisons. It goes under
`~/benchmarks/stitching-only-<game>-<host>-<timestamp>/`. Both targets take
the same `BENCHMARK_ARGS`. To choose a different pair and run a short check,
use

```sh
make benchmark-stitching-only GAME_ID=caha-golden-bears \
  BENCHMARK_ARGS='--start-time=00:04:30 --seconds=10 --repetitions=1'
```

The driver passes `--benchmark-stitching-only` to the shared application.
Until the AMD launcher cutover, the AMD build uses `hstream-cli-one` for
this target. The native readers seek to the saved playback start or the
requested time, decode through preroll and deliver one pair through the
usual mux and input conversion. They then wait at the playlist's
interruptible frame limit. The timed graph is

```text
BatchRepeat → hmstitcher → discard
```

`BatchRepeat` runs a GStreamer source pad task. Each output references the
same GPU storage and gets private batch metadata, advancing timestamps and
frame numbers. Two buffer headers bound the work in flight. The input
chain returns immediately after starting the task, so the readers can
deliver end-of-stream when the driver interrupts the run. The first
camera or pipeline end-of-stream stops the task before passing the event
downstream. Flushing and state changes also wake a task waiting for a free
header. A run must last through the timed interval and log exactly one
`HSTREAM_BATCH_REPEAT inputs=1 sources=2 outputs=…` record with at least
two outputs. A repeat record that arrives before the timed interrupt
invalidates the run even if the process takes longer to exit.

The game must have a saved calibration marked complete, with no pending
view edit. The shared application validates the maps at the configured
width and disables one-pass calibration. Missing or stale maps fail the
run without starting a solve or clearing cached rink geometry. The
benchmark enforces one unpaced fake sink after applying the game's
settings. It rejects command-line or overlay changes to calibration
inputs such as frame count or output rotation. The seam and stitcher
choices affect rendering only.

FPS measures completed panoramas. It includes the cost of scheduling,
metadata and output handling. Reusing the same pixels can benefit GPU
caches. Use `benchmark-stitching` to measure sustained throughput on
changing pictures with the decoders running.

## The two stitchers

hm-cupano has a stitcher written for exactly two cameras, `CudaStitchPano`, and
one for two to eight, `CudaStitchPanoN`, which blends with its `cudaBlendN`
kernels. hstream calibrates and stitches two cameras, so either one can stitch
any game, and every seam is measured on both. The output calls them
**2-camera** and **BlendN** and gives the BlendN rate against the 2-camera rate
of the same seam. hm-cupano's stitcher for three cameras has no hstream game
to run on.

`stitching.use_cuda_pano_n` chooses the stitcher of a run, on NVIDIA and on
AMD: `false`, the baseline's value, is the one written for the camera count,
and `true` the N-camera one. Camera Experiments' replay of the original
cameras does not read it and builds the two-camera stitcher. It resolves
through the baseline, user, game and command-line layers to the stitcher's
`use-cuda-pano-n` property, where the property's own spelling wins within a
layer. It chooses how frames are stitched and nothing about the calibration,
so changing it invalidates nothing; a stitcher that exists keeps its class.
`src/libs/stitching/PanoStitcher.h` holds either stitcher behind one type and
gives the N-camera one the two cameras' maps with the seam as camera indices.
`pano_stitcher_test` runs both on the same frames for every seam, canvas
format and workspace: with a hard seam the two pictures are identical, and
with a soft blend they are within one 8-bit step of each other wherever a
camera covers the canvas. Where none does, beside the edge of a camera's
picture, the N-camera stitcher's Laplacian blend leaves colour in pixels that
the two-camera one leaves black. On the 13940x4094 canvas of the one real
calibration compared, that was a line of 1,640 pixels. Everywhere else its
Laplacian pictures were within half a step of each other, its alpha pictures
within an eighth, and its hard-seam pictures identical.

The benchmark states the choice on every stitching launch. A runtime prints
`HSTREAM_STITCHER class=<class> cameras=2` when it builds its stitcher: the
class is the name the stitcher object gives, and the count is written out,
since both stitcher stages stitch two cameras. The runner counts a stitching
run only when that record names the class its case asked for, and a run of
the source baseline only when it prints none.

A GPU that keeps up with the decoders runs both stitchers at the source
baseline, and their frame rates then say nothing about them. The results
therefore give each case's **GPU busy** beside its rate: the share of the
measured time the GPU was working, as the driver reports it, with SM occupancy
where the GPU has NVML's GPM counters. At one frame rate the lower figure is
the cheaper stitcher. It is the mean of the case's runs, as the rate is, and
a stitching case's lowest and highest run are beside it: a range much wider
than another case's is a run during which something else used the GPU. The
source baseline's figure is what decoding and conversion cost without a
stitcher.

## Output

The header and `REPORT.md` draw the GPU stages of the suite,
`DEC ×2 (NVDEC) ━▶ [STITCH (CUDA)] ━▶ discard`, and list the Program stages
that are not run. The stitcher is the stage under test: it has a colour of its
own and, on a plain line, brackets. The live dashboard draws the stages of the
run in hand as boxes, adds the seam and the stitcher to the stitcher's, and
dims that box and marks it off while the source/decode baseline runs without
it. A terminal with too few rows for the boxes gets the one line in the
dashboard. `scripts/benchmark_pipeline.py` draws it.

On a terminal, Rich displays a live dashboard with overall progress, the
current seam and repetition, warmup/measuring status, live FPS and elapsed
times. Its table has a row for each seam, with the last rate and the completed
runs of the two stitchers side by side, and the source/decode baseline on a
line above it. A bar shows how far through its minute the current run is.
Completed results remain in the scrollback. The final table gives each seam's
rate on either stitcher and BlendN against 2-camera, followed by the source
baseline's rate and GPU busy and by each stitching case's GPU busy, its run
range and the bottleneck evidence. Display refreshes are capped at twice per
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
only the benchmark's seam and stitcher selection and disables pacing and sinks.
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
where the first sample with frames falls against the interval. In the
streaming benchmark a recording that ends inside the run ends it early,
and the last sample of such a run,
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
signal behind it and the last line it wrote. The runner removes any claim
the shared application left on the private copy of the game. The AMD
launcher takes none.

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

The streaming benchmark saves reports under
`~/benchmarks/stitching-<game>-<host>-<timestamp>/` by default.

- `REPORT.md` and `summary.json`: each stitching case's FPS and repetition
  range, GPU busy with its run range, and bottleneck evidence, and the source
  baseline's rate and GPU busy. `summary.json` has the baseline's two ranges
  as well; `REPORT.md` does not. `REPORT.md` also gives each stitching rate
  against the source baseline and BlendN against 2-camera.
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

For `benchmark-stitching` the AMD launcher runs the paired Program VA readers
with the saved clock, start and camera offsets for all seven cases. The baseline discards the synchronized pairs after
VA conversion. The six stitching cases also run the production HIP FP16
stitcher stage, with the case's hm-cupano stitcher, and release each completed
panorama. They preserve saved map geometry,
Laplacian levels and alpha feathering. The runner verifies the resolved mode
for each case and the stitcher of each stitching case. AMD divides completed pairs by the native elapsed time in the steady window
and samples the
selected DRM device's GPU and memory busy counters when the driver exposes them.
Decoder utilization and SM occupancy remain unavailable on AMD.
That stitcher stage does not rotate its output, so the AMD benchmark refuses a
game whose settings rotate the stitched output
(`stitching.post_stitch_rotate_degrees`), as it refuses
`--stitch-rotate-degrees`
([Saved post-stitch rotation](amd-gpu.md#saved-post-stitch-rotation)).

## The shared graph on AMD

Until the AMD launcher cutover a ROCm build has two programs: the launcher
(`hstream-cli`), whose `benchmark-stitching` is the loop above, and the shared
application (`hstream-cli-one`, a manual target that no package ships). The
repeated-pair suite always runs the shared application. `--shared-graph` asks
for it in the streaming suite too, and in the detection and decode drivers:

```sh
make benchmark-stitching GAME_ID=caha-golden-bears GPU_TYPE=amd BENCHMARK_ARGS=--shared-graph
```

The target then builds `hstream-cli-one`; with `--runner` the driver expects it
beside that runner's `bazel-bin`, where the launcher is. On NVIDIA, whose
program is the shared application already, the option changes no launch and
no reading, and `cli_name` in `scripts/benchmark_stitching.py` is the one
place the cutover changes. Every suite's `metadata.json` and `summary.json`
have the option among their `settings`, as `shared_graph`.

A streaming stitching case is then the application's unpaced stitched playback
into the sink that discards: the line the repeated-pair suite gives that
application, with `--stitching-calibration-only` in place of the repeat. The
log is the application's and the runner reads it as it reads NVIDIA's: the one
FPS column, `HSTREAM_PIPELINE_MODE mode=stitching-calibration-only`, the
enabled stages (the two sources, the stitcher and the sink), `App run
successful` and the stitcher's record. The application writes its rate line
in pieces, and on AMD it says a frame record for every picture from another
thread: now and then a record lands between the line's beginning and its
rates, and the log has `**PERF:` on a line by itself, the record, and the
rates on a line of their own. The runner reads those rates as the rate line
they are (`RateLines`), and the run's log keeps the lines as they came. The
source baseline is the
[decode benchmark](decode-benchmark.md) for the run's seconds, counted by its
own result lines: each camera's decoder by itself, with no conversion and no
pairing, and the slower camera's rate. It decodes each camera from its first
frame, whatever `--start-time` says, so it measures another stretch of the
recording than the stitching cases play. The application builds no graph
without a stitcher on AMD.

A benchmark's launch says which card it runs on: the launcher's in every run,
the shared application's where it repeats a pair or runs the detection
benchmark (`HSTREAM_BENCHMARK_DEVICE`). A plain stitched playback says no such
record, so a run without one is read by the host's one AMD display device: the
report names it by its PCI identity and address and takes the busy counters
from its directory in sysfs. On a host with no such device or with several,
those runs are named `AMD GPU N` and have no busy counters, and the report
says so.

This is another graph than the launcher's benchmark: both cameras through VA
decoding and conversion, the shared stitcher and the sink, where the launcher
runs a loop of its own over raw pairs. The two programs' numbers are not
comparable. A stitching case claims the suite's private copy of the game, as a
playback does, and releases it when it ends.

The application also takes its stitcher's workspace and the pools around its
stitcher from the memory profile its configurator resolves for the card
(`runtime.gpu_memory_profile`), where the launcher's loop has settings of its
own. A card of at most 8 GiB gets the low profile: one buffer before the
converter, no extra pool buffers and the compact workspace. The stitcher's
output buffers are the launcher's count under either profile: where the
profile lowered them, model preparation writes the launcher's count in its
place and the case's log says so in one line. A case's log also says the
profile where it is the low one (`GPU memory profile: low (GPU 0, N MiB)`);
the suite names no profile, and its report does not say which one a run had.
`runtime.gpu_memory_profile` in the account's settings names one for every
case of a suite.

Both programs read each camera's compressed packets ahead of its decoder
(`playback.read_ahead`,
[GPU throughput](gpu-throughput.md#buffering-recorded-files)), and the decode
benchmark reads the same keys, so the source baseline has the read-ahead its
suite's cases have. The drivers name no such key.

To measure independent hardware decoders across one or more camera playlists,
use the [decode benchmark](decode-benchmark.md). To measure the detector models
and precisions on the stitched frames, use the
[detection benchmark](detection-benchmark.md).
