# AMD GPU port

Desktop preview sizing and GPU minification are documented in
[preview rendering](preview-rendering.md). Program retains its produced output
resolution; streaming Stitched/source previews now use their native geometry
within the shared desktop budget. Idle cameras and Program use VA/GL mipmap
filtering. The existing experiment and browser qualification gaps remain.

Checking **DriveGPT database** in the AMD desktop runs the shared play
tracker inside the normal `hstream-cli` process. Leave video export off
to save only the database, or select archives to save them alongside it. With capture disabled, the output
not rotated after stitching, no request for the shared graph in `HSTREAM_AMD_PROGRAM_RUNNER` and the
scoreboard's corners saved or switched off, the default
CLI uses its existing Program loop. Both graphs can also read a previous run's
detections or tracks. [Historical telemetry replacement](telemetry-reuse.md)

The shipped ROCm CLI and desktop calibrate a fresh stereo game and play Program
with stereo VA decode, HIP stitching, MIGraphX detection, rink filtering,
geometric tracking, camera crop, a saved or selected scoreboard, GL preview and
HEVC or H.264 file output with AAC audio. Optional [two-tile detection](tiled-inference.md) uses one
MIGraphX batch for the two crops. An AMD desktop can submit a batch Program
job to an eligible NVIDIA worker. AMD compute-side Program jobs and the
hardware WebRTC archive branch still need qualification.

`make benchmark-stitching GAME_ID=<game> GPU_TYPE=amd` benchmarks the paired VA
readers and three seam modes through the saved HIP FP16 stitcher, each with
hm-cupano's two-camera stitcher and with its N-camera one.
`benchmark-decode` sends each selected camera's native VA surfaces to its own
unpaced fakesink. `benchmark-detection` adds the MIGraphX detector to the paired
readers and the saved stitcher and discards its detections, for each selected
model at FP32 and FP16; BF16 and INT8 are TensorRT engines and are listed as
not run. The three targets prefer NVIDIA on mixed hosts and detect AMD-only
machines. With `BENCHMARK_ARGS=--shared-graph` each runs the shared
application, `hstream-cli-one`, in the launcher's place
([the one application's benchmarks](#the-one-applications-benchmarks)). See
[stitching benchmark](stitching-benchmark.md),
[decode benchmark](decode-benchmark.md) and
[detection benchmark](detection-benchmark.md).

The saved-game graph fixture connects mixed-camera decode and stitching,
saved rink filtering, tracking, camera policy and crop. It checks flushing
seeks and a fitted, watermarked archive, including HEVC Main 10. The opt-in
primary detector reproduced NVIDIA's inputs on all 32 pinned frames.
The shipped FP32 hockey-roles detector passed on both AMD GPUs against
the RTX 5090 using the configured TensorRT batch size and native math settings.
In full-frame mode 1,436 of 1,437 matched boxes met both tolerances. Tiled
inference had 1,433 of 1,435. That corpus produced person and official
detections. On a second 32-frame corpus, both Radeons matched all nine
full-frame goalie boxes and all eight tiled goalie boxes from the RTX 5090.
[Goalie qualification](panorama-detector-qualification.md#goalie-detections-during-game-play)

The automatic low-memory NVIDIA profile selects roles FP16,
while AMD keeps FP32. Both AMD devices missed its 99% gate in both modes.
Against two RTX 5090 engines built with the low-memory settings, stock AMD FP32
reached 97.42–97.70% full frame and 98.05% tiled.
[Low-memory detector comparison](panorama-detector-qualification.md#low-memory-hockey-roles-profile)

The older CrowdHuman FP16 model missed the 99%
box gate on both AMD GPUs. Its explicit FP32 control passed with TF32 disabled
on the NVIDIA reference.
Three recorded 4K graph runs on the RX 9060 XT measured a median 21.133 fps.
Their 3,596 camera rectangles per run matched the direct AMD policy using
the production fixed-edge setting.
The separate `hstream-cli-streaming` executable publishes a saved game's
Program, 4K and mobile archives through the shared graph, together or alone,
and answers the desktop's preview channels, property commands and Pipeline
tab. The default CLI gives a launch to this graph when it records telemetry,
when its stitched output is rotated after stitching, when it draws or reads a
scoreboard without saved corners, or when
`HSTREAM_AMD_PROGRAM_RUNNER=streaming` asks. Its single HEVC archive
has passed managed publication and cancellation on the RX 9060 XT.
[Streaming archive command and limitations](#opt-in-streaming-program-archive-cli)
[Milestone status](gpu-backend-parity-design.md#current-status) ·
[Detector results](panorama-detector-qualification.md) ·
[8K throughput and memory](reference-run.md#stereo-source-memory-during-a-seek)

AMD CLI and desktop launches select a private GStreamer registry under
`HSTREAM_RUNTIME_CACHE_DIR/gstreamer-1.0` or the per-user HStream cache.
The default filename identifies the host, architecture and GStreamer version.
Caller-selected `GST_REGISTRY_1_0` and `GST_REGISTRY` retain GStreamer's
normal precedence. On startup the CLI checks the plugin for its selected
VA runtime, the video readers and the selected output routes. If a dependency
was repaired after the scanner blacklisted its plugin, an empty private
registry lets the scanner inspect it again.

AMD Program accepts `--settings-overlay FILE` for a single run. The regular
YAML file can contain ordered chapter lists and paths with commas or equals
signs. It applies after the saved game and application settings. Explicit
`--options` replace matching keys. Both inputs have the same launch rank for
stitcher blend settings, where the native spelling takes precedence. Both CLIs
use the same 16 MiB read limit and
reject file symlinks. [Run settings](shared-ui-backends.md)

`stitching.use_cuda_pano_n` chooses hm-cupano's stitcher for the two cameras,
as on NVIDIA: the two-camera `CudaStitchPano` (`false`, the baseline's value)
or the N-camera `CudaStitchPanoN`. Both AMD runners take it: the default one
through `ProgramLaunchConfig` and the streaming one as the shared stitcher's
`use-cuda-pano-n` property. `stitching/PanoStitcher.h` holds either stitcher,
and `pano_stitcher_test`, among the portable GPU tests, compares the two on
HIP: identical pictures under a hard seam, and pictures within one 8-bit step
under a soft blend wherever a camera covers the canvas. The stitch stage
(`AmdStitcher`) prints the `HSTREAM_STITCHER` record of the stitcher it
built, in a Program run as in a benchmark, as the shared stitcher element
does. See [stitching benchmark](stitching-benchmark.md).

AMD Program accepts `--clip-end-time` in seconds or `HH:MM:SS[.fraction]`.
It resolves the boundary against the explicit start or saved Playback start
into a length, and delivers what a time limit of that length delivers: the
pairs whose time from the run's first pair is less than the length, and no
pair after them. Both AMD runners and the NVIDIA runner count them with
`media/ClipFrames.h`, so a clip holds the same number of frames on each. The
rule is under
[which frames a bounded run holds](gpu-backend-parity-design.md#which-frames-a-bounded-run-holds).
A bounded run reports `HSTREAM_CLIP_RESULT` with `end-boundary`, `source-eos`
or `interrupted`. If both limits are present, `--time-limit` must cover the
requested clip. Sources that end earlier drain the available audio and video.

Desktop Stop sends the shared `q` finish command once native playback is ready,
including with Render off. The AMD control parser accepts both `q` and `@quit`;
portable control tests cover both commands while playing and paused. The AMD
lifecycle hardware suite also checks desktop `q`, including SIGSTOP/SIGCONT before
a paused finish. Both cases passed on `ripper` using a compatible paced-audio
runtime: each published 21 HEVC/AAC frames and passed full decode. This checks
unmanaged file output; it does not qualify managed receipts or full AMD parity.

`src/apps/apps-common/PreviewRouteOwner.*` is portable CPU control code and does
not depend on CUDA, HIP, Qt or X11. The NVIDIA CLI uses it for existing desktop
route activation, and the opt-in streaming AMD runner selects its Program,
Stitched and source previews through it; the default AMD runner has Program alone
and its own selection. It adds no WebRTC on AMD: that consumer and its
capability reports remain unfinished. No HIP surface
or pointer is passed to the NVIDIA preview implementation.
`PreviewRouteGraph` is also CPU/GStreamer-only; the streaming AMD runner builds
its preview branches itself and does not use it. `SelectedPreviewStream` and
`PreviewTransportFrames` likewise isolate events and
identity without GPU calls; they do not supply an AMD consumer. The independent
`PreviewGpuSurface` prototype accepts CUDA-device NVMM and remains unavailable
for HIP/VA surfaces. Its NVIDIA hardware test is not AMD preview qualification.
`WebPreviewTarget` currently assembles only that CUDA-device surface path and
the NVIDIA H.264 encoder. Its bounded `PreviewTransportMonitor`, separate
`PreviewPresentationHistory` and optional `WebPreviewObserver` are CPU-only,
but no HIP/VA target or AMD browser capability is registered. The new explicit
`--web-preview-run-id` CLI path remains NVIDIA-only; the AMD CLI does not admit
that option or advertise selectable browser routes. Jetson cross-build
success likewise does not qualify Jetson surface-array input or runtime encoding.

Camera Experiments retain the existing NVIDIA decoder/stitch/crop preview path.
Their Program/Stitched tabs share that path and frozen calibration; they do not
introduce an AMD video implementation. Referee/goalie trial filtering and saved
overrides use the portable replay kernel and control catalog.
The headless `camera-experiment` adapter now uses that same worker with a bounded
held NVMM sample and `WebPreviewTarget`; it does not add an AMD replay decoder or
HIP/VA browser target. Qt and authenticated Chromium qualification cover NVIDIA
only. The shared replay policy, parameter catalog and trajectory data remain
portable, while actual AMD moving-preview and historical-mask qualification are
still required. No system-memory video fallback is added.

Program crop selection shares `program/FrameGeometry::ResolveTrackingBox` with
NVIDIA. A recorded follower is scaled into the decoded surface once. An absent
follower selects the largest centered rectangle with the requested output aspect
ratio; AMD retains that absence until each render output is known. CPU geometry
regressions cover scaled canvases and wide/portrait/square outputs. This does not
qualify AMD rendered pixels or add the missing AMD Camera preview path.

`StitchingCalibrationControls` shares CPU dependency staging, source-reference
invalidation and cleanup completion between Qt Play and the private web adapter.
It changes no CUDA/HIP data path and adds no frame readback. Its CPU regressions
do not qualify an AMD calibration run or enable the missing HIP/VA browser target.
The desktop's side has run on AMD since: Qt Save and Play of calibration edits
on both Radeons and the RTX 4090
([Saved-view edits on AMD](#saved-view-edits-on-amd)).

Distributed Stitching Experiments use a shared CPU workflow/task contract for
immutable workspace preparation, portable artifact receipts, durable game
admission and retained-result adoption. The task's `--capabilities` reports
`gpu_backend` and `gpu_operations_supported`; ROCm builds reject baseline, player
scan, selected-frame materialization and solve before launching GPU work. The
AMD CLI has each of those launches
([Stitching Experiments candidates](#stitching-experiments-candidates),
[The player frame scan of Stitching Experiments](#the-player-frame-scan-of-stitching-experiments)),
but nothing has qualified the task's workflow on a ROCm profile, so the task
does not start them there. Qt and
the browser must reject a GPU stage on a profile that lacks this capability.
The player scan's required-mask authority check waits through metadata
lock contention and revalidates ownership afterward, on either backend: the
scan is one implementation.
Program admission and frozen user-configuration loading are shared with AMD.
CPU tests exercise both the NVIDIA Configurator and AMD ProgramLaunchConfig
after live Defaults change, including relative native-file provenance; they do
not qualify AMD calibration or distributed GPU execution. Jetson currently
excludes the QtCore task target through its existing Qt compatibility constraint;
cross-building the CLI/materialization path does not qualify a Jetson workflow
worker. Standalone task packaging and hardware qualification remain required
before enabling those profiles.
The workflow change builds both the ROCm CLI and task on `ripper`. Six targeted
tests pass there: game admission (including detached helpers and zombies), both
user-configuration readers, Program launch configuration, CPU materialization,
and the standalone task/admission contract. The task test verifies AMD capability
reporting and rejects GPU stages before launch. Use Bazel's default sandbox on
that host; local execution aliases VA headers to `/usr/include` and breaks GCC's
`include_next` resolution.

The shared reframe Auto-playlist test passes with ROCm on `ripper`, including
deferred discovery and legacy recovery. A saved Qt leveling edit also ran
through the shipped CLI on both AMD GPUs.
[Saved alignment hardware checks](#amd-stitching-calibration-graph)

## Implemented paths

`--config=rocm` selects HIP for HStream's highlight texture compositor,
analytics overlay compositor, pose preprocessing/decoding, and jersey, action,
and team preprocessing/reduction. CUDA and HIP compile the same kernel sources.
NVIDIA remains the default, including Jetson builds.

The shared analytics compositor also supports convex triangle fans and an
explicit logical coordinate extent mapped onto a bounded output viewport.
`AlphaMaskOverlay` uses the same CUDA/HIP kernel for bilinear coverage with a
transparent border and affine inverse crop/rotation. Both primitive suites pass
on AMD hardware at `ripper` and NVIDIA; the native Qt OpenGL pixel oracle runs on x86 CUDA.
The shared `OpaqueVideoCanvas` kernel also clears bars and normalizes only the
owned output alpha before drawing. Its pixel, transparent-corner blend and
padding regressions pass on NVIDIA and AMD (`ripper`); a 100-frame 1080p pass
measured 0.0400 ms/frame on AMD. This does not enable a HIP/VA browser target.
No production HIP/VA browser painter or route is enabled by these primitives.
`PreviewOverlayPainter` now shares Qt's unchanged aliased diagnostic paths via
`GpuGlSurface`, with the same CUDA/HIP graphics interop implementation. The HIP
owner selects exactly the GPU's DRM render node through EGL/GBM, matching the
existing AMD display path. On `ripper`, the installed ROCm/Mesa stack rejects
`hipGraphicsGLRegisterImage` with `hipErrorInvalidValue`. Diagnostic GL overlays
therefore remain unavailable on this stack: preflight returns
`kInteropUnavailable` before mask, analytics, watermark or video writes. There
is no host-video or software fallback. The `gpu_gl_surface_test` and `preview_overlay_painter_test` binaries both
accept `--expect-interop-unavailable` to explicitly check unchanged output. CUDA qualifies exact GL RGB;
HIP graphics interop support, archived replay-mask ownership and full browser
overlay qualification remain outstanding.

The shared play cropper runs the same scoreboard perspective warp, alpha
kernels and pitched GPU overlay on CUDA and HIP. `scoreboard_warp_cuda_test`
checks the composed RGBA pixels against OpenCV at three scales, every flip
and three screen positions. `scoreboard_alpha_kernel_test` checks exact
pixels and the padding beyond each row.

The glyph kernel, `cudaDrawText.cu`, also compiles for both backends. Its
existing threshold, clipping, RGBA replacement and caller-owned stream remain
unchanged. `draw_text_kernel_test` checks exact pixels, all four clipping edges,
threshold equality, fractional thresholds, untouched allocation guards and
immutable glyph input on either backend. The shared cropper also links the GPU drawing library for its
tracking diagnostics.

The stitcher's high-bit kernels, `cudaHighBitStitch.cu`, and the play
cropper's surface adapter, `cudaPlayCropper.cu`, compile for both backends as
well. The kernels unpack packed RGB10A2 to the half-float canvas and turn the
canvas into 8-bit and 10-bit output, with rotation, shadow lift and exposure.
The adapter has no kernel of its own: it hands a packed surface of the batch
layer to the Program kernel. The shared graph uses these kernels in
`hmstitcher` and `playcropper` on both backends. The default AMD runner
continues to use `gpu/ConvertImage` and `ProgramGpu` directly.
`high_bit_stitch_kernel_test` and
`play_cropper_kernel_test` run the sources of NVIDIA's two tests on either
backend.

The play cropper's `preputils.cpp` also builds on AMD. Its batch reader keeps
one optional tracking box per SDK frame, including frames with no matching
object. Its RGBA diagnostic crop/resize uses the device resampler on HIP and
the existing NPP call on CUDA. `cropper_prep_test` checks the sample positions
of HIP and desktop NPP 13.2, and Jetson NPP 13.1's earlier positioning. It
checks all four channels and untouched pixels outside the destination rectangle
and in row padding. The older three-step crop/warp helpers have no active caller
and remain CUDA-only.

`src/libs/gpu/ColorConvert.*` converts between 4:2:0 and packed RGB on both
backends: NV12 and P010 to RGBA and RGB10A2, and back. The matrix and range
come in the descriptors the other kernels take; the chroma siting is given
for each direction. The AMD decode-position adapter, `VaDecodeConversion`,
reads the negotiated colorimetry and chroma site from fixed linear DMA-BUF
caps. It borrows the VA input, runs the conversion on the caller's HIP stream
and completes the stream before publishing a filled, pitched RGB surface.
The RGB caps retain the input transfer and primaries. `va_decode_conversion_test`
checks the adapter with both input and output formats under all VA import modes.
`color_convert_test` holds both kernel directions to a reference within
one code on either backend.

At the sink edge, `ConvertToVaSinkSurface` takes a filled HIP entry and an
exclusively held VA buffer from the sink's own pool. It scales the packed
image and writes centered NV12 or P010 in one kernel, preserving transfer
and primaries. The caller may enqueue overlays on that import before its
single completion fence. Nearest, bilinear and area filtering are covered by
the GPU/CPU color conversion comparison. `va_sink_conversion_test` exercises
the VA output and overlay lifetime on AMD.

The one-camera hardware gate in `make test-amd-video` now follows an actual
BT.2020 Main10 file through the VA reader, packed conversion, lossless mux,
batch demux, handoff, and VA HEVC encoder. It checks source URI/sequence,
clock and color on the batched and demuxed buffers and decodes the output
file to compare all eight pictures. The HIP converter reuses one allocation
for every picture in all three VA import modes. The shared graph runs stereo
stitching through the same elements; the default runner still uses its own
paths.

`VaProgramBridge` consumes a branch handoff on the VA sink's owning thread.
It takes the frame time from batch metadata, rebases the first source frame
to zero, releases the HIP input after conversion, and supplies recorded audio
through the frame's end before requesting the next frame. Each bridge with
audio owns its reader. Local seeks retire the old timeline and wait for the
corresponding flush-stop. EOS completes after the VA sink finalizes its
output. `va_program_bridge_test` checks an actual HEVC/AAC archive, pause,
consecutive seeks and abort under each import mode. The shared graph's outputs
are these bridges; the default runner still uses its own Program renderer and
sink loop.

`src/libs/gpu/Resample.*` does what NPP's bilinear resize and affine back-warp
of four 8-bit channels do, for the build that has no NPP: they are the two
NPP functions the videoprep plugins call. It follows NPP's arithmetic, in
single precision with the same multiplies and adds made one operation, so its
output is the same bytes on both backends. Its rule asks the HIP compiler to
keep floats under the least normal one, through `hip_copts`; by default that
depends on the GPU compiled for. `resample_test` holds it to that
arithmetic done on the host and to results worked out by hand, and on NVIDIA
to NPP itself. The resize is NPP 13.2's. NPP before that, which the Jetson
has, places the samples of a resize otherwise, and there the test compares
the back-warp alone. The play cropper's preparation helper calls the resize on HIP, and the
shared stitcher's eight-bit post-stitch rotation calls the back-warp; both ship
in the AMD videoprep plugin.

Under ROCm three headers give CUDA's names to a host source: `Runtime.h`, the
runtime header of `hm-cupano` and the compatibility header of `jetson-utils`.
The first two define `cudaMalloc`, `cudaFree` and their like as macros. The
third defines them as functions, which does not compile once a macro of the
same name exists. So a host source that takes the CUDA headers of
`jetson-utils` takes them before the other two. The header of `jetson-utils`
also takes back the host definitions of HIP that GLib's headers do not
compile after, which the header of `hm-cupano` leaves. Changing the header of
`jetson-utils` so that the order did not matter would make NVIDIA's build
compile hm-cupano's kernels again, since they list that header among their
inputs, and nvcc does not make six of them the same twice.

`//src/libs/common:status` and `//src/libs/common:surface` build for both
backends that way. Under ROCm `Status.h` takes the header of `jetson-utils`
first, and leaves out the GL, EGL and X11 headers that NVIDIA's build orders
there. `surface_test` runs on either backend. `scoreboard`, `draw` and
`draw_display` build for both backends the same way since: under ROCm they
depend on `common:status` and `common:surface` where NVIDIA's build has
`common:utils`, and `Scoreboard.h` takes `Status.h` before the header of
`hm-cupano`.

`//src/libs/common:utils` itself builds for both backends since unit 10 of
[the one application's plan](gpu-backend-one-application-plan.md#unit-10-three-fenced-libraries),
with `//src/libs/scoreboard:source_segment_clock` and `//src/libs/camera`.
They are the three libraries the NVIDIA application's four shared files call
into, and building them for AMD changed no source. `common:utils` names its
sources, headers and dependencies for each backend. NVIDIA compiles
`ApplicationPayload.cpp`, `PlotContext.cpp`, `RenderSet.cpp` and
`pipeline_utils.cpp` there over the SDK, as it did. A ROCm build compiles
`pipeline_utils.cpp` there and depends on `application_payload_hip`,
`plot_context_hip` and `render_set_hip`, the AMD-only libraries that already
compiled the other three, so no source is compiled twice for a backend and
what links one of those three links nothing new. The library's five headers
come with it on both: `utils_headers_test` includes each first in a source
of its own and depends on the library alone, so a header or a dependency
missing from one backend's branch fails it. `TempFile.h` got the `<fstream>`
include it lacked for that, and no object changes with it. Its other
dependencies under ROCm are NVIDIA's list with the pinned batch library for
the SDK and without the CUDA kernels and runtime, which no source of the
library names.
Nothing a ROCm build ships links `common:utils` yet: its tests and
`camera:auto_focus_main`, which no package carries, link it until the one
application does, at the plan's unit 22. `watchdog_budget_test`,
`video_bit_depth_test` and `video_bitrate_test` run on both backends now,
and so do `source_segment_clock_test` and `auto_focus_test`, which came with
the unit. `camera:auto_focus_main` builds for both as well: its source calls
the library and names nothing of NVIDIA's. What it focuses is a Jetson's CSI
camera, it has to be given the bus with `-i`, and
[the plan](gpu-backend-one-application-plan.md#unit-10-three-fenced-libraries)
says what the library's call does on a host without that camera.

Since
[unit 9 of the plan](gpu-backend-one-application-plan.md#unit-9-split-deepstream_apps_common)
the NVIDIA application's common library,
`//src/apps/apps-common:deepstream_apps_common`, is four targets, and a ROCm
build has three of them. `deepstream_apps_model` is the configuration and bin
structs, thirty headers. `deepstream_apps_parsers` is the sixteen YAML group
parsers and the key-file parser. `deepstream_apps_bins` is seventeen sources:
six helpers, ten builders of the sample's bins, which make their elements by
name, and the cloud messages' parser. The fourth keeps the library's name and
NVIDIA's sources, and a ROCm build leaves it out. Of the SDK the two
compiled parts call one function, `gst_buffer_get_nvds_batch_meta`, which the
pinned batch library has. Four NVIDIA-only libraries also have a target beside
them that a ROCm build can name, for the header a shared file takes from
each: `encoder_dimensions_headers`, `detector_preprocessing_check_headers`,
`hm_gpu_preview_headers` and `bf16_engine_headers`. No shared file takes the
last one's header since the plan's unit 16, which put the file that includes
it behind a seam. Nothing a ROCm build ships
links any of this yet: three tests and one test program do, until the one
application does at the plan's unit 22. `deepstream_apps_parts_test` includes
every header of the model and the four headers, links both compiled parts as
shared objects, parses one stream mux group as YAML and as a key file and
gives it to `hstreamlosslessmux` through the shared helper.
`application_header_test` compiles `deepstream_app.h` with `configurator.h`
behind it. `sink_interpolation_parser_test` and
`player_analytics_routing_test` needed only the parsers and the model, and
run on both backends now. Since
[unit 12 of the plan](gpu-backend-one-application-plan.md#unit-12-version-and-device-identity)
a fifth NVIDIA-only library has such a target,
`//src/libs/common:tensorrt_gpu_identity_headers` for `TensorRtGpuIdentity.h`,
which `tensorrt_gpu_identity_headers_test` includes on both backends.

Since
[unit 15 of the plan](gpu-backend-one-application-plan.md#unit-15-the-factory-table)
two libraries a ROCm build compiles ask the factory table, `FactoryTable.h`,
for a factory's name where they named NVIDIA's: `deepstream_apps_bins` for
the converter of a configuration that names none, and `player_analytics_bin`
for the analytics element. A program links one side of that table, and no
AMD side exists. A ROCm program that reaches one of the two callers, or that
links one of the two libraries as a shared object, as a test does, has to
define the entry the library asks, or its link stops at an undefined
`hm::factories` function: `deepstream_apps_parts_test`,
`player_analytics_bin_test` and `application_header_test` define theirs, as
test code, and nothing a ROCm build ships links either library.

The configuration also enables the existing HIP implementations in the pinned
`hm-cupano` and `jetson-utils` dependencies. Both use the discovered ROCm SDK.
Panorama, Laplacian blending, pitched/batched images, and packed RGB10 remapping
are covered by their existing tests. The dependency revisions are unchanged.

`src/libs/gpu/Runtime.h` supplies source compatibility for HStream-owned kernels.
It selects real HIP types and operations; it does not emulate NVIDIA driver
libraries or make HIP pointers valid inputs to DeepStream or TensorRT.
`src/libs/gpu/VectorTypes.h` beside it gives host code the vector types,
`uchar4` and its like, on both backends: CUDA's runtime API header brings
them, and for HIP this header includes them. Existing
caller-owned streams, device buffers, asynchronous ownership, and compact
inference reductions are retained. No frame readbacks or CPU video-processing
path are added. Tests read pixels back for comparison.

## Build and test

Install a ROCm SDK compatible with the GPU, plus the repository's ordinary
OpenCV, GStreamer, OpenGL, and C++ development dependencies. Building the
private patched GStreamer VA runtime also requires `patchelf`.

MIGraphX is packaged separately from the HIP runtime, and some distributions
ship ROCm without it at all. The shared kernels do not need it, so
`make amd-kernels` and `make test-amd-kernels` still work on such an SDK.
Everything that runs inference does need it: `make perf-rocm`,
`make test-amd-inference` and `make test-amd-driver-interop`. When the prefixes
below hold no MIGraphX, those fail during analysis naming the missing
`lib/libmigraphx_c.so` and `include/migraphx/migraphx.hpp` rather than at link
time, so install the MIGraphX runtime and development packages for that ROCm
release or point `MIGRAPHX_PATH` at an installation that has them.

```sh
make amd-kernels
make test-amd-kernels
make test-amd-video
make test-amd-inference

# Equivalent test command; also works without --config=rocm on NVIDIA.
bazelisk test --config=opt --config=rocm --local_test_jobs=1 --test_output=errors \
  //src/libs/gpu:portable_gpu_tests
```

The suite explicitly selects GPU tests, including HStream's detector, overlay, highlights,
pose and team tests, eight tests from the pinned stitching library, and
the jetson-utils pixel checks for crop, warp, overlay, drawing and text.
Run GPU tests serially: concurrent CUDA contexts can exhaust device memory even
when each individual test fits.
`semantic_gpu_test` additionally checks Pillow-reference jersey crops and
jersey/action reductions. Its fixture arguments are described by
`scripts/prepare_player_semantic_fixtures.py` and
`src/libs/player_analytics/runtime/SemanticGpuTest.cpp`.

Make ROCm targets discover `/opt/rocm`, falling back to an installed versioned
`/opt/rocm-*` prefix. Override that selection with `ROCM_PATH=/path/to/rocm`.
When MIGraphX lives in the HIP prefix, such as in a unified TheRock build,
select that prefix with `ROCM_PATH`. With AMD's split apt layout, HStream also
looks for the sibling `extras-<major>` prefix that matches the installed
`core-<major>.<minor>` SDK. To choose a separate prefix explicitly, set
`MIGRAPHX_PATH=/path/to/extras` in Make or
`--repo_env=MIGRAPHX_PATH=/path/to/extras` in Bazel.

For the split apt packages, include the core and extras library directories when
running HStream or the inference and interop tests. The MIGraphX GPU plugin
loads the core BLAS and MIOpen libraries at runtime.

```sh
export LD_LIBRARY_PATH="/opt/rocm/core-10.2/lib:/opt/rocm/extras-10/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
```

Direct Bazel commands discover the toolkit at `/opt/rocm`; override them with
`--repo_env=ROCM_PATH=/path/to/rocm`. Architectures are discovered with
`rocm_agent_enumerator`, filtered to concrete `gfx` targets, and recorded with
the compiler version in the compilation tool input. For a build machine without
an AMD GPU, or a binary targeting several GPUs, supply the architecture list:

```sh
bazelisk build --config=opt --config=rocm \
  --repo_env=ROCM_PATH=/opt/rocm \
  --repo_env=HSTREAM_AMDGPU_TARGETS=gfx1100,gfx1200 \
  //src/libs/highlights:texture_blend
```

Unsupported architectures fail in the compiler. HIP compilation uses the local
SDK and its sibling tools/device libraries; it is not a remote hermetic
toolchain. SDK headers, compiler version, and selected architectures participate
in the build inputs of HStream's own kernels: the HIP headers as declared files,
the other two in the text of the compiler wrapper. The genrules that compile
the pinned `hm-cupano` and `jetson-utils` kernels take that wrapper alone from
the SDK's repository; the SDK's headers are not among their inputs.
Deployments must supply the compatible ROCm runtime and its loader
configuration. Cross-compiling AMD targets with the Jetson toolchain is not
supported.

HStream's kernels and those of the pinned `hm-cupano` and `jetson-utils` are
compiled through `@hstream_rocm//:hipcc-wrapper`. The wrapper ends its command
with `-isystem` of `hip_headers`, a directory beside it in that repository that
holds the SDK's `hip` and `hiprand` header trees and nothing else of the SDK's
include directory. Those are the trees `@hstream_rocm//:runtime` declares, and
HStream's kernels are given them by depending on it. The genrules that compile
the pinned kernels name no SDK directory. Left to itself, Clang searches the
SDK's include directory after `/usr/include`, so a host that also has a
distribution's HIP headers there, such as Ubuntu's `libamdhip64-dev`, would
compile the pinned kernels against that package and not against the SDK. That
build would still succeed while the compiler accepts those headers, as ROCm
6.4.1's does with HIP 5.7's. With a compiler that does not, as TheRock 10.4's
with the same headers, it would stop on undeclared `__ocml_*` and
`__AMDGCN_WAVEFRONT_SIZE` identifiers. The rest of the SDK's include directory
keeps the place Clang gives it, after the system's: TheRock bundles other
libraries' headers there, `nlohmann` among them, and an SDK installed under
`/usr` has `/usr/include` itself as that directory.

The wrapper finds `hip_headers` from its own location, through the links a
sandbox and the execution root reach it by, so its text is the same in every
output base and a `--disk_cache` shared between checkouts goes on serving the
pinned kernels' objects. Run as a copy with no such directory beside it, it
stops with an error and does not compile.

`--config=rocm` adds a `rocm` suffix to the Bazel output directory:
`bazel-out/k8-opt-rocm` with `--config=opt` on x86_64, `k8-dbg-rocm` with
`--config=debug`. A CUDA build in the same checkout keeps `bazel-out/k8-opt`.
Once each has been built, going from one backend to the other no longer
recompiles what the other left behind, and the NVIDIA CLI, which stages every
plugin under its own `bazel-bin`, cannot pick up one the ROCm build produced.

The `bazel-bin` symlink points at whichever configuration was built last. The
`bazel-bin/...` commands in this document therefore assume that the last build
was a ROCm one. On a host that also builds CUDA, rebuild the ROCm target first
or name the tree explicitly:

```bash
"$(bazelisk info --config=opt --config=rocm bazel-bin)/src/apps/hstream-cli/hstream-cli" --help
```

The desktop and the CLI do not depend on the symlink. Each finds its output
tree, and the desktop its CLI, from its own executable's path.

## VA-API video interoperability

`src/libs/gpu/vaapi/VaHipFrame.*` is one use of a linear VA surface from HIP,
without mapping or copying its pixels to the host. It retains the GStreamer
buffer, validates exported object and plane extents, and rejects tiled layouts
and shared writable inputs. Import waits for the VA producer. The caller
submits work on its explicit HIP stream and calls `Complete()` before passing
the frame to another VA element; destruction also drains unfinished work. The
stream must outlive the use. These CPU-side fence waits do not transfer video;
asynchronous external-fence integration remains performance work.

The HIP import behind a use is kept. `runtime.amd.va_import` names how the
process imports, and the CLI sets it before its first import:

- `kept`, which the baseline ships, imports each pooled surface once, at its
  first use, keeps the import on the surface's `GstMemory`, and frees it with
  that memory, which is when the surface's pool stops. A use waits for the
  producer and imports nothing.
- `kept-checked` also exports the surface again at every later use and
  compares what the driver says of it with what was imported. A difference
  refuses the use. It is for qualifying a driver.
- `per-use` imports for each use and frees afterwards, as every use did
  before. Freeing an import waits for the whole GPU: measured on frames of
  3840x2160, a quarter of a millisecond on an idle one, and with HIP busy
  19 ms on the RX 9060 XT and 100 ms on the Radeon 780M on average.

On [the reference run](reference-run.md) keeping imports is worth about one
percent: 5.31 frames per second on the RX 9060 XT against 5.26 importing for
each use, with as many frames and an archive of the same size. The legacy
path does one pair of frames at a time, so when it frees an import the GPU
has nothing else to wait for. The cost keeping removes is the one measured
with HIP busy, which is what the streaming graph will be.

An import without a mode is refused, and so is another mode while anything is
imported. `docs/gpu-backend-element-contracts.md` has the rules, what was
measured on the two drivers before the import was kept, and what the checking
mode cannot detect. `//src/libs/gpu/vaapi:va_import_test` holds the cases, and
every hardware test that imports runs its whole body under each mode.
`make test-amd-video` runs the suite, and `make test-amd-import` runs it with
the three manual tests no other target names, `rink_map_gpu_test`,
`camera_decoder_test` and `camera_seek_test`.

The optional `make test-amd-video` target additionally requires GStreamer 1.24
with the VA plugin and development library, libva development headers, and Mesa
VA drivers. It negotiates linear NV12 and P010 DMA-BUF frames between hardware
decode and encode. The P010 case runs HStream's existing HIP overlay compositor.
Each codec processes 32 frames and checks encoded pixels, untouched background,
timestamps, EOS, shared-buffer rejection and repeated-import descriptor cleanup.
Pixel readback occurs only in the bounded test verifier after re-encode/decode.

`VaVideoReader` provides reusable local H.264/HEVC MP4 decoding with explicit
device, pixel format, queue bound and operation/cancellation timing. It selects
the VA decoder and postprocessor factories by their actual render node. Seek
flushes the current decoder; opening another chapter resets the same elements
through NULL. GStreamer 1.24.2 closes the postprocessor's filter on PAUSED → READY
and only reopens it on NULL → READY, so stopping at READY fails renegotiation.
Samples retain their surfaces across seek, chapter change and reader destruction.
No decoded pixels are mapped. The reader returns file-relative stream timestamps;
`VaVideoPlaylist` supplies chapter offsets and `VaStereoVideo` pairs the cameras.
Cancellation is permanent and checked between bounded waits. GStreamer/driver
calls themselves are not interruptible. Errors retire the reader.

The shared graph's reader configuration can limit each camera's negotiated
`vapostproc` output pool. The baseline setting
`runtime.amd.graph_reader_pool_frames` budgets eight slots: two in the reader
queue, two in appsrc, one at the converter, two for a source preview tap,
and one replacement during a flush. Additional holders can apply backpressure.
Two is the minimum because appsink keeps its last delivered sample until its
replacement arrives. A seek wakes the old pool acquisition and waits for a
new preroll slot within the operation deadline. At the minimum, a caller can
keep the last delivered frame across that seek if it returns the other slot.
Frames retained from earlier pools survive a chapter
change. The existing pull pipeline uses the driver's postprocessor allocation
policy.

Repeated chapter changes exposed an upstream GStreamer 1.24.2 leak:
`gst_va_dmabuf_get_modifier_for_format` exports a temporary VA surface but never
closes its DMA-BUF handles. On this host that leaked 13 descriptors per restart,
without HIP involvement. The private build below fixes the probe and failed
exports, leaving the installed library, plugins and core unchanged. It builds
private `libgstva-1.0` and the matching VA plugin against the installed
development packages. Ubuntu 24.04 uses `gst-plugins-bad` 1.24.2 and needs both
the descriptor and Main10 patches. Ubuntu 26.04 uses the 1.28.2 VA implementation
with core 1.28.2. Its private build closes descriptors only after a successful
export, probes linear NV12 and P010 DMA-BUF support on Mesa, and fixes Main10
signaling. Source archives are SHA-pinned. The runtime retains its source, applied
patches, build recipe and license. The recipe rejects unqualified version
combinations.

```bash
scripts/build_amd_gstreamer.sh /tmp/hstream-private-gstva 8
/tmp/hstream-private-gstva/run /tmp/hstream-private-migraphx/run \
  make test-amd-video
```

`hstream-cli` selects this runtime itself; it needs no launcher.
`gpu/AmdRuntime` takes the first of these:

1. the prefix named in `HSTREAM_AMD_VA_RUNTIME`;
2. a usable private runtime that is already in effect, because the program was
   started through its `run` or its paths were exported. A private runtime is
   recognised by the `build-info.txt` its recipe wrote; a prefix without one
   is treated like any other directory;
3. the highest `gstva-<release>-r<N>` under
   `$HOME/.hstream` that was built for the running
   GStreamer core. That is where `make private-amd-gstreamer` puts it.

The private VA decoder publishes the active H.264 or HEVC sequence's 4:2:0
chroma sample location on raw caps, including the codec-defined left position
when the VUI omits that field. The reader preserves it on the linear DMA-BUF
through VA post-processing. Centre, left, top and top-left have GStreamer
representations. Bottom positions and differing field locations have none;
the packed converter rejects those inputs. The reader hardware test remuxes
each of the six VUI codes into real H.264 and Main10 HEVC recordings and
checks the final DMA-BUF caps after chapter changes.

A prefix anywhere else, such as the `/tmp/hstream-private-gstva` above, is not
discovered: name it in `HSTREAM_AMD_VA_RUNTIME` or launch through its `run`.

The CLI moves the runtime to the front of `LD_LIBRARY_PATH` and of the plugin
path GStreamer reads, and re-executes once, because the dynamic loader reads
its search path before `main()` runs and never again. The plugin path, which
GStreamer reads when it initialises, is set in the same step. Whether the runtime is already
in use is decided by the library the loader actually mapped, not by a directory
being listed: an earlier directory with its own copy wins otherwise. Files and
directories are compared by identity, so a symlinked prefix or a path with dot
components is the same runtime. The plugin
directory must lead, since plugins of one name are taken in path order.
GStreamer reads `GST_PLUGIN_PATH_1_0` when it is set, even to nothing, and
`GST_PLUGIN_PATH` only otherwise; the CLI follows the same rule and carries a
legacy value into the versioned variable. A runtime that is already in effect
is kept as it is, wherever its prefix is: starting through `run` is a choice,
and a newer runtime in the cache does not replace it. After the re-execution
the CLI checks the result and stops with exit code 78 if the runtime still
lost. The private MIGraphX core described under MIGraphX and Mesa library
isolation is selected in the same pass.

The CLI and the desktop then remove a `LIBVA_DRIVER_NAME` that names another
vendor's driver, and say so on stderr as `AMD session: ...`. libva takes the
driver of a render node from the node's kernel driver, and that variable
replaces the choice for every node a process opens. A login session set up for
an NVIDIA desktop, in a home that an AMD host shares, names `nvidia`; the VA
plugin then registers no decoder for the AMD GPU, and the run stops with
`Missing MP4/VA decoder, postprocessor or appsink`. `radeonsi`, which libva
would choose itself, is left as it is. Every other value is removed, the empty
one included: libva 2.23 takes that for a name too and fails to initialize.

An explicit prefix that is unusable fails startup with exit code 78; it never
falls back to the cache or the system. A cached runtime built for another
GStreamer core, for example after a distribution upgrade, is skipped. When
nothing usable remains, the CLI names the newest one it rejected and why in an
`AMD runtime:` line and goes on with whatever VA plugin the system provides. On
Ubuntu 26.04 the installed plugin offers only tiled DMA-BUF layouts, so the
readers then fail with `Cannot link VA video reader`.

A recipe-built runtime that is in effect but unusable, for example one built
before a distribution upgrade whose paths are still exported, gives way to a
usable one from the cache. With none, startup fails with exit code 78 and names
the mismatch. Its library is the one the process maps, so going on would not
fall back to the installed plugin.

`hstream-ui` makes the same selection at startup. Its camera tabs decode
through VA in the desktop's own process, and the CLI it starts inherits its
environment, so the CLI then finds the VA runtime already in use and only has
its MIGraphX core left to select. The `run` scripts remain for programs that
cannot re-execute themselves: the Bazel hardware tests still take both runtimes
through `--test_env`.

The reader hardware test checks exact timestamps, EOS, seeking after EOS,
queued-frame flushing, chapter changes, cancellation, failed-transition
retirement, and retained pixels after reader destruction. Sixteen seeks and
eight chapter changes per codec show stable descriptor counts with the private
library (47 → 47 for H.264; 47 → 46 for HEVC). The same chapter test fails with
the unpatched library (137 → 241). Two synthetic luma bytes are read back solely
to verify retained-frame ownership. A separate descriptor-ownership test injects
a failed driver export and deliberately reuses its closed descriptor numbers:
the probe must leave those new owners open. Successful exports with rejected
layouts must be closed, as must ordinary successful probes. This test fails with
the initial cleanup patch and passes with cleanup gated on export success.
The reader also exercises retirement after a real malformed-container error.
Its cancellation test covers sticky cancellation; interruption during a blocked
driver call is not promised or tested. The composed raw Program qualifier and
CLI use the reusable reader; the audio, desktop and lifecycle qualification
is described below. RGBA/BGRA import layouts are accepted by the
adapter, but only NV12/P010 codec paths are qualified.

## Native AMD inference

`src/libs/gpu/migraphx/MigraphxSession.*` compiles static ONNX shapes with
MIGraphX's native GPU target. It supports FP32 or FP16 operations with contiguous
FP32 bindings. It disables automatic copies, allocates bindings once, and uses
one explicit caller-owned HIP stream. Destruction drains that stream before
freeing model storage. All input shapes and the binding byte bound are explicit;
unsupported tensor contracts fail preparation. The CLI uses the compiled-model
cache described below; low-level callers can explicitly omit caching.

`src/libs/detection/HipDetector.*` composes that session with shared CUDA/HIP
preprocessing and proposal filtering. It accepts GPU RGBA8, packed RGB10, NV12
and P010, plus the panorama engine's half-float RGBA output. YUV callers supply color matrix/range coefficients from their negotiated
video format. Preprocessing uses half-pixel bilinear RGB sampling, explicit
aspect/padding settings, and the model's scale factor. GPU filtering accepts the
shipped YOLO `[1,N,6]` xyxy/score/class output contract. Only valid proposals cross
to the CPU for deterministic, class-aware NMS and inverse letterbox mapping.
There is no frame readback. Metadata storage is bounded by model rows and the
supplied I/O limit. Readback uses two stream waits and at most `N * 28 + 4` bytes
per inference (usually a few kilobytes after thresholding). Frame-level batching,
GPU NMS and asynchronous scheduling are future optimization work.

`make test-amd-inference` requires the MIGraphX headers and runtime in the ROCm
SDK. The tests exercise multi-input FP32/FP16 programs, successive stream-ordered
results, teardown with queued work, invalid contracts, RGB/YUV preprocessing
against OpenCV float bilinear sampling (including varying chroma), and malformed
proposal filtering. A fault-injected SDK enqueue error verifies that queued reads
of borrowed image planes finish before `Detect()` returns an error. The
CPU `//src/libs/detection:postprocess_test` additionally checks padding removal,
class-aware NMS, output bounds and deterministic score ties.

`//src/libs/detection:hip_detector_fixture` is an offline qualification tool. Its
arguments are `MODEL IMAGE INFER_YAML fp32|fp16 WIDTH HEIGHT IO_BYTES OUTPUT_CSV
RUNS`. It uploads one CPU-decoded image and writes only detection metadata; this
bounded fixture path is not used for production video. On one real hockey
fixture with the shipped 1408×544 small detector, native AMD FP16 and CPU ONNX
FP32 both return 23 players. Matched box IoU is at least 0.9534 (mean 0.9834), with
maximum confidence difference 0.0113. Eight native runs return identical results;
warm preprocessing/inference/filtering/readback/NMS takes 4.4–4.7 ms on the RX
9060 XT. This single-frame check does not qualify full-game detection or tracking.

## Tracking and shared Program policy

`src/libs/tracking/NativeTracker.*` runs two-stage geometric association over the
compact detection metadata, using HockeyMON's native Kalman filter without its
Torch/CUDA wrapper. High-score observations can recover retained tracks;
low-score observations maintain only previously observed tracks. Assignment
memory, track counts, confirmation and retention are explicit caller settings.
The default runner calls `Update` on each measured frame. A measured
miss removes the track from that frame's output while retaining its association
state for the configured recovery period.

The shared graph's `hmtracker` also accepts intentionally skipped
inference frames. Its confirmed active tracks advance by a Kalman prediction
on each skip. Tentative tracks survive a skip without gaining a confirmation
hit. A track lost on a measured frame reappears only after association with a
new detection. Detector confidence, original boxes and the pre-tracker snapshot
stay distinct from the predicted tracker boxes. The tracker confidence on AMD
uses the most recent detection score. Place the element before any tee whose
sibling reads batch metadata. The element edits the same batch and never maps
video memory.

`make test-amd-tracking` includes the metadata replay and the moving-track
Kalman regression. The matching NVIDIA hardware fixture runs the installed
NvDCF performance profile with a textured surface. Both keep an active object
through skipped inference and flush-stop, then discard its history on the
application's pad-deleted/pad-added pair. AMD continues its ID counter across
the seek (1 then 2 in the fixture). A panorama resize also retires the old
pixel-space tracks. Repeated caps at the same dimensions preserve them.
DeepStream 9.2 on both the RTX 5090 and Jetson reused 0 under this profile and
reset mode 0. The shipped CLI runs this tracker in the launches it gives the
shared graph; its default runner keeps its own tracker element.

```sh
export HSTREAM_TEST_DEEPSTREAM_ROOT=/opt/nvidia/deepstream/deepstream
export GST_PLUGIN_PATH_1_0="$HSTREAM_TEST_DEEPSTREAM_ROOT/lib/gst-plugins"
export LD_LIBRARY_PATH="$HSTREAM_TEST_DEEPSTREAM_ROOT/lib:${LD_LIBRARY_PATH:-}"
bazelisk test --config=opt --test_env=HSTREAM_TEST_DEEPSTREAM_ROOT \
  --test_env=GST_PLUGIN_PATH_1_0 --test_env=LD_LIBRARY_PATH \
  //src/gst-plugins/gst-hmtracker:nvdcf_panorama_test
```

The shared videoprep plugin now runs the NVIDIA camera policy
(`vpplaytracker`) downstream of `hmfieldmask` and `hmtracker` on ROCm.
The saved stereo graph test resolves the bundled camera settings, waits for
the native tracker to confirm a player, and checks both camera boxes on
inferred and skipped frames. The same test seeks in both directions and
reads a rendered arena-border pixel from the odd-width panorama before
the fitted HEVC branch. The policy retains the stitched GPU surface.

A one-buffer `playcropper` follows the camera policy in the saved graph.
The test checks the independently allocated 224×128 Program output, the
applied crop transform, the scoreboard inset from the far camera and every
buffer and frame timestamp across seeks. Its archive branch still receives
the panoramic frame. The cropper also supports an independent scoreboard
camera. On AMD it decodes with VA on the render node of the configured HIP
device. `scoreboard_camera_test` checks live RTSP hide/show and frame-exact
recorded overlays at four camera/game rate pairs, with offsets and seeks.
The player-overlay fixture checks the mandatory watermark, transformed
joint and player label, completion fence and unmodified stitched input.

The camera's recording writer, tuning, seek checkpoint and replay tests
also run on both backends. They cover replaying the recorded camera
decisions and finalizing the SQLite recording. The production AMD CLI
records with them: a launch that records telemetry plays on the shared graph,
whose play tracker writes the database.

`ProgramTracking.*` composes the shared rink filter, this tracker and the existing
native camera policy. It requires an identity-validated mask in the same geometry
as the incoming observations; mismatched dimensions fail. The application must
supply resolved configuration. `ProgramCameraConfig.*` and
`detection/RinkDetectionMask.*` are also used by the NVIDIA plugins, so their
configuration, upper/lower rink rules and camera arena do not diverge.
`make test-amd-tracking` covers association, lost tracks, bounded resources,
mask pruning and frame-by-frame parity with the existing native camera engine.

`//src/libs/tracking:hip_video_tracking_fixture` accepts
`MODEL VIDEO INFER_YAML WIDTH HEIGHT IO_BYTES START_SECONDS FRAMES OUTPUT_CSV VA_IMPORT`,
the last being `kept`, `kept-checked` or `per-use`.
It hardware-decodes an already-stitched HEVC archive to VA P010, imports linear
DMA-BUF planes, runs HIP/MIGraphX detection and writes native track metadata.
The appsink advertises video layout metadata during allocation; without that
GStreamer cannot allocate DMA-BUF output. No video pixels return to the CPU.
`VaDetectorImage` requires negotiated color matrix/range and rejects PQ/HLG until
an explicit tone-mapping stage is supplied.

On the RX 9060 XT, 120 frames of an 8192×2356 Main10 hockey archive produced
1,200 confirmed observations across 15 IDs, with strictly increasing timestamps.
After model preparation, the measured loop took 1.1–1.7 seconds. This fixture
uses explicit tracker settings in an isolated detector/tracker graph. The
saved stereo fixture exercises mask pruning, camera framing, cropping and
archive encoding in a separate graph.

## MIGraphX and Mesa library isolation

The ROCm 6.4.1 MIGraphX GPU module exports its embedded LLVM symbols, and its core
loads plugins globally. Loading Mesa's different LLVM in the same process then
aborts with duplicate command-line option registration. Changing library order
alone only reverses which LLVM implementation fails. This affects combining
inference with video/graphics; isolated inference tests do not expose it.

The pinned source recipe `scripts/build_amd_migraphx.sh` rebuilds only MIGraphX's
2.12.0 core with `RTLD_LOCAL | RTLD_DEEPBIND` for its private plugins. The existing
ROCm GPU module, compiler and headers remain unchanged. This is a source change,
not binary rewriting or driver-path preloading. It is currently restricted to
the exact ROCm 6.4.1 MIGraphX SDK identity; another release needs qualification.

On Ubuntu 24.04, preparation needs CMake, Ninja, GCC, curl, patch, the installed
ROCm development packages, `libmsgpack-cxx-dev`, `nlohmann-json3-dev`,
`libsqlite3-dev`, `libprotobuf-dev` and `protobuf-compiler`. Supply a new private
prefix outside the installed SDK; the script refuses to overwrite a prefix:

```sh
scripts/build_amd_migraphx.sh /opt/rocm "$HOME/.hstream/migraphx-6.4.1-local" 8
"$HOME/.hstream/migraphx-6.4.1-local/run" make test-amd-driver-interop
```

`make private-amd-migraphx`, a prerequisite of `make perf-rocm`, calls the same
recipe with `--ensure` and writes `migraphx-core-r<N>` in the user cache. With
`--ensure` an existing core is reused when its recorded SDK, SDK library hash
and patch still match; a release the recipe does not cover is reported and left
alone; an SDK with no MIGraphX at all has nothing to prepare. A MIGraphX whose
version cannot be read is an error in both modes. `ROCM_ROOT` is the HIP
prefix; the recipe finds MIGraphX in an `extras-<major>` sibling the way
`bazel/rocm_repository.bzl` does.

`hstream-cli` selects that core at startup, in the same pass as the VA runtime.
It takes `HSTREAM_AMD_MIGRAPHX_RUNTIME` when set, then a usable core the process
already loaded through that core's `run`, then the highest `migraphx-core-r<N>`
in the cache. A prefix with any other name, such as the `migraphx-6.4.1-local`
above, needs the variable or its `run`. A core is usable only when all of these
hold:

- it contains the core library this process loads;
- it was built against the SDK whose own API library the process loaded. The
  recorded SDK root may be another spelling of it, such as `/opt/rocm` for
  `/opt/rocm-6.4.1`: the library is compared as a file, not as a path;
- the core the SDK provides now, found beside its API library, has the SHA-256
  recorded when the private core was built. A path and a file name survive an
  SDK being replaced in place by another build of the same version; the
  contents do not. The loaded core is not taken for the SDK's: a private core,
  or any other copy put ahead of it, would then be hashed in its place.

A cached core that fails any of them is skipped, and named only when no usable
one remains; an explicit one fails startup. So does a recipe-built core that
was loaded through its launcher and fails them, unless a usable one replaces
it: that core is mapped, and going on would not fall back to the SDK's. The core and then the
SDK's own library directories go first on `LD_LIBRARY_PATH`, in the order the
`run` launcher uses. A usable core already loaded through its launcher is kept,
in the cache or not. A program that does not load MIGraphX never gets a core.

Not every SDK needs one. MIGraphX 2.19 built from source for ROCm 10.2 without
its MLIR compiler embeds no LLVM, and the interop tests below pass on it with
the installed core.

The generated `run` launcher selects the private core before process startup.
Bazel tests need `--test_env=LD_LIBRARY_PATH` to retain that selection and
`--test_env=GST_PLUGIN_PATH_1_0` for the private VA plugin; the Make
target above includes it. On both AMD GPUs the tests compile and execute a
four-value MIGraphX model and draw a triangle with a GLES shader on the same
render node. One process runs inference before initializing VA/EGL. The other
compiles the model after the first draw. Both check the model output and one
synthetic framebuffer pixel per draw. The real 120-frame
video fixture and the multi-input FP32/FP16 session tests also pass with this
private core. System libva, Mesa and ROCm libraries are never modified. Packaging
still needs to incorporate this qualified runtime.

## DeepStream's batch types on AMD

Ten videoprep and common files may be ported using their DeepStream 7.1 and
8.0 MIT sample provenance. The tagged sources and the playtracker and
field-mask shells remain NVIDIA-only. The [file list and notice](../LICENSING.md#deepstream-mit-sample-material)
and [audit](gpu-backend-provenance-audit.md) record the scope.

`//src/libs/common:application_payload` provides the first of these files
on ROCm. The payload uses the pinned batch metadata pool and the same
copy and release callbacks as NVIDIA. Both backends also compile the real
field-mask and play-tracker payload types. The shared player frame-scan
mask check runs against AMD's pinned metadata pool and the NVIDIA SDK.
A copied frame retains the camera arena bounds and shares the immutable
calibration mask pixels until the last payload is released. The ROCm
application's default runner still uses its own graph; the shared graph
carries this payload.

The videoprep custom algorithm interface, base and factory also build on AMD.
The same factory opens a test algorithm DSO on each backend. Its negotiated
RGBA pool allocates a native GPU buffer, and the test calls the algorithm's
buffer and event handlers before releasing the pool and unloading the module.
The asynchronous videoprep output worker also builds on AMD. It uses the same
runtime-size decisions, output-pool wait, flush generation and shutdown code.
The regression starts a real worker on the selected GPU and checks deferred
and fatal sizing, EOS restart, returned buffers and cancelled pool waits.
The production `GstVideoPrep` element also compiles with HIP. Its integration
test loads a GPU worker by path, sends a GPU buffer through the element,
restarts the stopped element and finalizes telemetry through its retained
algorithm after NULL. The AMD videoprep plugin (`gsthstreamvideoprep`) loads
the built-in algorithms since, and the shared graph connects them.

Plugins are written against DeepStream's batched surface, `NvBufSurface`, and
its batch metadata, `NvDsBatchMeta`. The ROCm build provides both under the
same names, so the same plugin source can build for either backend. The
batcher and the unbatcher, `hstreamlosslessmux` and `hstreambatchdemux`, build
on it, and so do the HIP `dsxvideoconvert`, the AMD videoprep plugin
(`hmstitcher`, `vpplaytracker`, `playcropper`) and the shared graph's `hminfer`,
`hmfieldmask` and `hmtracker`. One build step patches the mux and demux
sources for both backends, the pinned ones here and the installed SDK's on
NVIDIA, from the one list of patches in the pin's `MANIFEST`.

Where each part comes from:

| Part | Source |
| --- | --- |
| Headers | NVIDIA's, pinned under `third_party/deepstream/includes` |
| Batch metadata, its `GstMeta`, stream events, batch queries | NVIDIA's sources, pinned under `third_party/deepstream/src`, compiled as published |
| `NvBufSurfaceCreate`, `Destroy`, `Copy` | `src/libs/dsbase/SurfaceHip.cpp` |
| `NvBufSurfTransform` and its session calls | `src/libs/dsbase/SurfaceTransformHip.cpp` and `SurfaceTransform.cu` |
| `gst_nvds_buffer_pool_new` | `src/libs/dsbase/BufferPoolHip.cpp` |
| `hstreamlosslessmux`, `hstreambatchdemux` | NVIDIA's mux and demux sources, pinned, with the patches under `src/apps/apps-common/*.patch` that the NVIDIA build applies to the installed SDK's copy, and one more for AMD that removes two CUDA includes the mux does not use |

NVIDIA publishes the first two rows and the last under Apache-2.0, and not the
three in between. The mux's patches are applied by the build from the list in
the pin's `MANIFEST`, with no fuzz, and a patched copy says so in its first
line. `deepstream_mux_copies_test` compares the copies the build made with what
the manifest's patches make of the pinned files.
The pinned files are copies of `github.com/NVIDIA/DeepStream` at the commit
`third_party/deepstream/MANIFEST` names, never edited here; see that
directory's `README.md` for how the copy is checked and moved.

What the names mean on AMD:

- A surface's `dataPtr` is HIP device memory. `NVBUF_MEM_DEFAULT` and
  `NVBUF_MEM_CUDA_DEVICE` both ask for it, and the surface reports the second.
  Every other memory type is refused.
- `memory:NVMM` remains the caps feature of a buffer whose memory is a
  surface descriptor.
- The plane layout is the SDK's on x86-64: the first plane's rows are padded
  to 512 bytes, interleaved chroma has the same pitch and planar chroma half
  of it. The pool gives a surface the colour format the SDK's pool gives it
  for the same caps and colorimetry.
- The transform scales one four-byte-per-pixel surface into another, 8-bit
  or packed 10-bit, with source and destination rectangles. The two have the
  same format, or change depth between RGBA and RGB10A2, or go from blue-first
  ten-bit to RGBA. It samples nearest, bilinear, by area, cubic or Lanczos.
  For `algo2` each channel is the mean of the source pixels weighted by their
  area within the output pixel's footprint, rounded to the nearest code. The
  same rule handles enlargement and reduction on each axis. The HIP surface
  test compares all four channels and padding to a CPU reference. The legacy
  archive renderer still uses its own crop and resampling path. All seven SDK
  rotations and reflections act on the source crop, writing within the
  destination crop. The shared surface test checks the complete image,
  including untouched padding, against a forward-mapped CPU reference on both
  backends. Another format change, or another filter, returns `Unsupported`.
- The copy and the transform have completed when they return. The transform
  runs on the stream its session names, behind the work queued there, and
  waits for that stream. The copy does not read the session. It uses the
  runtime's device-to-device copy, which returns before it has run, and waits
  on the default stream; work queued on a non-blocking stream is not ordered
  before it.
- Session parameters belong to the calling thread, and a GPU that does not
  exist is refused, as the SDK refuses it.

All but the mux and demux is one shared library, `libhstream_dsbase_9_2_0.so`.
The glue registers the `GstMeta` that carries batch metadata once per process,
by name, so a second copy of it in a plugin would get no type. The library's
name carries the pinned SDK version and is never one of the SDK's names: on a
host with both SDKs the loader cannot hand an AMD process NVIDIA's binary, and
a plugin built against another pin does not load. It exports the SDK's
families of names and `hm_dsbase_*`, as `src/libs/dsbase/exports.lds` lists
them, and `symbols_test` checks that no consumer carries a copy of any.
`//src/libs/dsbase:deepstream` is the name portable targets depend on: this
library on AMD, the installed SDK on NVIDIA.

What the AMD side adds where nothing relies on the SDK:

- `NvBufSurfaceDestroy` frees what `NvBufSurfaceCreate` allocated for that
  descriptor, from its own record, because consumers write the descriptor they
  are handed. It refuses a descriptor it did not create.
- `NvBufSurfaceCreate` refuses a `size` given outright, which asks the SDK for
  that many bytes whatever the geometry, and a surface whose rows or planes do
  not fit the descriptor's 32-bit fields.
- `NvBufSurfTransform` refuses surfaces on another GPU than its session's, a
  pitch that cannot hold a row, and a flag it does not implement. It runs on
  the stream its session names.
- A pool that fails to start, because one of its first buffers could not be
  allocated, frees the ones it did allocate. GStreamer's pool leaves them.
- Only the whole of a pooled memory can be shared.
- `src/libs/dsbase/PoolCounters.h` declares `hm_dsbase_live_surfaces()`, the
  number of surfaces created and not yet destroyed, and
  `hm_dsbase_refuse_surface(n)`, with which a test has the nth surface refused
  to see what a failed allocation does without running memory out. The count
  is the process's, and the call returns what the request it replaces still
  had to wait for, so the test can tell that the refusal happened.
- Two more counts there, for a graph to assert that neither moves while it
  plays. `hm_dsbase_descriptor_copies()`:
  copying a pooled buffer's memory copies its descriptor, not its pixels, and
  the copy does not keep the device memory alive, as with the SDK.
  `hm_dsbase_pool_discards()`: a pooled buffer whose memory a second buffer
  still holds when it comes back is freed, not kept, and the next acquisition
  allocates device memory again. A `GstParentBufferMeta` on the second buffer
  prevents that.

Tests:

```bash
# On any ROCm host, no GPU needed: the pin and its script, the metadata, the
# layout rules, the library's exports, and the mux's and demux's caps.
bazelisk test --config=opt --config=rocm --test_env=HOME="$HOME" \
  //scripts:deepstream_pin_test //scripts:sync_deepstream_sources_test \
  //scripts:deepstream_mux_copies_test //src/libs/dsbase:all \
  //src/apps/apps-common:hstream_lossless_nvstreammux_caps_test \
  //src/apps/apps-common:hstream_lossless_nvstreammux_rejected_caps_test \
  //src/apps/apps-common:hstream_batch_demux_test \
  //src/apps/apps-common:mux_base_library_symbols_test

# With an AMD GPU: surfaces, the pool and the transform, then batching.
bazelisk run --config=opt --config=rocm //src/libs/dsbase:surface_behaviour_test
bazelisk run --config=opt --config=rocm \
  //src/apps/apps-common:hstream_lossless_nvstreammux_inputs_test
bazelisk test --config=opt --config=rocm //src/apps/apps-common:hstream_mux_metadata_test
```

The HIP build of `dsxvideoconvert` takes one progressive, linear VA DMA-BUF
per decoder buffer. Fixed NV12 input produces RGBA and P010 produces RGB10A2
at the displayed dimensions. RGB caps retain the negotiated transfer and
primaries, with full range and an RGB matrix. Unknown YUV colorimetry or
chroma siting fails negotiation. The element finishes its HIP stream and
releases the VA input before downstream receives the pooled output. Each
packed frame carries its negotiated RGB transfer and primaries in copyable
metadata, including across resolution and bit-depth changes and subsequent
packed resampling. The decoder reads each camera buffer's orthogonal display
matrix and reconstructs chroma at the coded position before writing the
displayed pixel. The transpose marker in the input caps swaps width and height
and inverts the pixel aspect ratio. A missing matrix means identity. Duplicate
or nonorthogonal matrices and axes inconsistent with negotiated caps fail
the conversion.

The same element also accepts pitch-linear device batches in
RGBA or RGB10A2. It scales, changes packed precision, crops and clears
the pixels outside a destination crop. The packed converter offers nearest,
bilinear, area, four-point cubic and six-tap Lanczos. Its GPU default and
Algo4 select nearest. The element reports the Algo4 choice at configuration. The caller
supplies the output pool bound and full-range RGB colorimetry. The caps retain the primaries and transfer across the
resample. With unrestricted downstream formats it prefers the input depth.
A depth change matches the SDK's integer packing: RGB gains or drops two low
bits, while alpha carries its low two bits numerically in either direction.
For example, opaque RGB10A2 alpha code 3 becomes RGBA alpha byte 3.
The element also accepts BGR10A2, the high-bit stitcher's blue-first output,
on its sink alone. Its one output for that input is RGBA, by the same
packing with red and blue in each other's place, as the SDK converts it.
The NVIDIA application uses its converter this way on the Program path when
the stitcher feeds a ten-bit stitched archive. For that one input the caps
need name no colorimetry: the stitcher's name none on this backend, each
frame carries its colour, and the application's builder puts nothing between
the stitcher and the converter that could name one. Caps of it that do name
a colorimetry are held to the rule like any other, and the pool bound is
still the caller's to give.
The SDK-compatible pool labels packed 10-bit surfaces 709 even
when the caps carry other primaries. A downstream consumer of this element
needs the caps to recover the complete colorimetry; behind the stitcher,
whose caps name none, it has the colour each frame carries.

A converter with nothing to do to the picture hands each buffer on as it is,
makes no pool, and is asked for neither a colorimetry nor a pool bound. That
is a converter with no crop and no flip, whose pass-through is not disabled,
and whose caps say one picture on both of its sides
(`hip/PassThroughCaps.h`): equal caps, or caps that leave out
`interlace-mode`, `block-linear` or both where the converter's own output
caps name them `progressive` and `false`. The converter writes those two
fields, the memory type and the device into every output caps. A stage before
it that fixes its caps with the converter's answer in hand names all four; the
play tracker, once it knows its size, fixes its caps by itself and names only
the last two. So the converter that the one application has before its
Program cropper is handed such caps once the stitcher has sized its canvas and
said its caps again. Caps that name no memory type or no device are a
conversion, like everything else, and a crop or a flip that is set on a
converter while it passes through is validated at its next buffer.
`pass_through_caps_test` and `pass_through_set_caps_test` hold which caps pass
through, with no device; `pass_through_test` and `amd_cropper_bin_graph_test`
hold the element and the application's bins on a Radeon, under
`make test-amd-video`.

`//src/gst-plugins/gst-dsxvideoconvert/hip:packed_resample_test` loads the
selected backend's actual module and checks both depths, partial batches,
metadata, pixels outside the crop and color tags. For all seven `flip-method`
values it checks output quadrants and transformed object rectangles from
a full-frame input on both backends. For a rotated crop with nonzero origin,
the shared metadata code follows the SDK. For example, the NVIDIA metadata
probe's horizontal mirror places the object at x=53 while its pixels start
at x=73. Display primitives also retain the SDK's scale and translation.
The test runs under `make test-amd-video`.

The saved-calibration stereo graph can run `hmfieldmask` before the Program
tee. It uses the same rink pruning library as the NVIDIA field-mask element.
The first frame binds the saved mask to its stitched generation, Hugin
calibration, dimensions and publication authorization. Frames from that
calibration reuse its immutable mask in memory. A new generation must qualify
its own mask. Missing or stale masks stop this graph. The existing analysis
scan continues to revalidate the file and its authority for each sample.

The field-mask element reads object metadata and attaches the mask, centroid
and arena bounds to the same buffer on inferred and skipped frames. It never
maps video pixels. The stereo graph test checks that the pre-filter detector
snapshot survives, off-ice objects are removed, and the stitched buffer and
GPU allocation survive forward and backward seeks. The shipped AMD CLI
runs this element in the launches it gives the shared graph; its default
runner keeps its own rink filter.

The stitched archive bridge draws the shared SportsAI and HockeyMON mark
on the private VA output before encoding. NV12 and P010 carry the negotiated
matrix and range through the sparse draw. A missing font or failed GPU draw
stops the branch. The ordinary Program archive bridge leaves its input mark
to the full-resolution cropper, as NVIDIA does. These bridges write the shared
graph's archives; the default runner keeps its own output loop.

The stitched archive bin takes a separate bounded queue off the raw panorama
tee. A zero-copy demux restores the stitched frame's packed color metadata and
the bridge timestamps HEVC from its frame PTS. The selected VA device's NV12
or P010 encoder bounds determine the fitted even dimensions. On both AMD cards
the saved stereo graph keeps its 449×192 RGBA panorama on the sibling branch
and decodes both cameras from the Lanczos-fitted 448×192 HEVC archive.
The same archive branch takes native BGR10A2 from the high-bit stitcher. With
matched Rec.709 or BT.2020-10 camera inputs it converts the fitted panorama directly to the VA
encoder's P010 surface. The hardware test reads the encoded profile and pixel
format from the MP4, then verifies each decoded frame's timing, transfer,
primaries, luma and chroma. The packed RGB10A2 input route also remains
covered. Mixed-camera colorimetry remains open. `hstream-cli-streaming`
selects this archive, and so does a launch the standard CLI gives the shared
graph for telemetry, a rotated output or the variable, once it names the
archive's scaling filter; the default runner refuses the sink
([the two structural files](#asking-the-standard-cli-for-the-shared-graph)).

The archive bridge’s cubic and Lanczos modes use the same reconstruction
when resizing RGB directly into the sink’s NV12 or P010 surface. The cubic
kernel uses the four-point Lagrange basis and Lanczos uses a normalized
Lanczos-3 window. Both clamp taps at the image edge. The surface tests compare
edge and interior impulses against the installed DeepStream GPU on x86 and
Jetson for eight-bit RGB. AMD reconstructs each channel of packed ten-bit
RGB independently. The SDK resizes the storage bytes in that case. The
shared archive preflight resolves the 4K and mobile filters independently.
A sink-local override wins at the same layer. The VA bridge resolves the
method once at startup and reports the nearest fallback for Algo4.
The default runner still draws its archive crops at the target resolution.

`//src/gst-plugins/gst-dsxvideoconvert/hip:decode_element_test` follows a
retained old output across a size and depth change. It also negotiates an
independently sized P010 camera after the real lossless mux has published
caps from the first NV12 camera and verifies both packed surface entries.
It passes consecutive coded camera chapters through all eight display
orientations, with nonsquare pixels, nonuniform chroma and a CPU reference for
each output component. The test exercises all three VA import modes. The ROCm
CLI's default runner still selects its own graph; the shared graph decodes
through this element. Heterogeneous in-graph batch geometries remain open.

The batching test feeds raw frames through a test-only element,
`TestSurfaceUploadHip.cpp`, where the NVIDIA run uses `nvvideoconvert`: AMD has
no converter that takes raw input.

`batch_metadata_test` and `surface_behaviour_test` are also built for CUDA,
where they run against the SDK's own libraries. They state what first-party
code relies on, so the two backends are held to one behaviour. On NVIDIA
`surface_behaviour_test` is run by hand like the other hardware tests. It
asserts what a caller depends on and prints the rest: the plane layouts and
the pool's format for each caps and colorimetry, which are the same on both
backends for everything an element uses. `surface_layout_test` holds the AMD
rules to the values recorded from DeepStream 9.2 on an RTX 3060 Ti.

The first-party libraries that use the batch metadata and nothing else of the
SDK build on this for both backends: `decoded_frame_sequence_meta`,
`stitching_frame_pair_meta`, `detection_snapshot_meta`, `preview_overlay_meta`
and `track_color_meta` in `src/libs/common`, `player_analytics:frame_meta`,
`stitching:stitched_output_generation_meta`, and above them
`draw_display:player_overlays` and, in `src/apps/apps-common`,
`preview_overlay_scene_data` and `preview_capture_receipt`. They name the SDK
as `//src/libs/dsbase:deepstream`. Their tests run on AMD against this
library, as they run on NVIDIA against the SDK's.

`gst_cc_plugin` now has an opt-in `portable = True` mode. It selects the
shared batch API and the CUDA/HIP runtime through their portable aliases;
the default preserves existing NVIDIA plugin builds. A loadable test plugin
checks runtime and metadata linking and that the plugin and host share one
metadata registry. Two production plugins have opted in, both AMD-only: the HIP
`dsxvideoconvert` (`gst-dsxvideoconvert/hip`) and the AMD videoprep plugin
(`gsthstreamvideoprep`). NVIDIA's plugins keep the default, with their
dependency and provenance fences in place. `//buildfiles/tests:portable_plugin_test`
passes on `rocky` with ROCm and no NVIDIA SDK, on `meshy` with CUDA, and on
`stubby` with the native Jetson configuration. This checks the build and loader
boundary; it adds no AMD processing or preview feature.

The AMD executable and loadable elements link the same
`libhstream_va_import.so.1`. It owns the process's VA import mode, active
uses and kept imports. Bazel supplies it through each consumer's runfiles.
A relocated runtime must put this SONAME on the loader path. The staging
test checks the mapped file's identity and the hardware import test checks
that a loaded module and the host enforce the same admission rules.

## Application work still required

On December 24, 2026 the owner chose one application for both backends
([the decision](gpu-backend-parity-design.md#open-questions-for-the-owner),
[the plan](gpu-backend-one-application-plan.md)).
[The plan's list](gpu-backend-one-application-plan.md#what-is-built) says
which of its units are built and what each changed. This paragraph tells
the eight that were built by December 25, 2026, and its telling ends with
them: a later unit says what it changes for an AMD build in its entry of
that list and in the section of this document that describes what it
changes, and adds no sentence here.
Units 1 to 3 are the manifest's two kinds of line and
the tools, fourteen files of the NVIDIA application that are now the pinned
DeepStream commit's own, and seventeen of its headers that are built on that
commit's files and say so. With unit 4 nineteen of its configuration parsers
are built on that commit's files in the same way. With unit 5 thirteen more
of its sources are, and `WebRtcSignaling.cpp` no longer carries the tag.
None of the five changes anything an AMD build compiles or runs. With unit
6 three sources of the NVIDIA application that carried no notice,
`deepstream_app.cpp`, `PipelineApp.cpp` and `deepstream_dsfieldmask.cpp`,
open with the notice of the sample file each came from and say that they
were changed here. An AMD build compiled none of them until unit 22. The pin's file
group names them, for the manifest's check, which reads them. With unit 7
the two structural configuration files the NVIDIA application parses are
built on that commit's sample configuration, with no key or value of either
changed, and the licence check of a ROCm build lost its last exception, as
[Files a ROCm build may not have](#files-a-rocm-build-may-not-have) tells.
With unit
10 the three libraries the application's four
shared files call build for both backends, as
[Implemented paths](#implemented-paths) says of `common:utils`. The
four shared files build for AMD since unit 22, for two manual programs:
[The one application's ROCm target](#the-one-applications-rocm-target).
This document still describes what the ROCm build does: the AMD launcher
with its two runners, which ships until the one application does what it
does. The
remaining work below divides accordingly. What belongs to an element or an
owner under the launcher continues: codecs, devices, numerical qualification,
appearance reassociation. What is the launcher's own stops, and comes from
the one application instead: the default runner's cutover to the shared
graph, and the launcher's catching up with what the NVIDIA application
already has. Until the cutover the runtime half of a change that lives in
the NVIDIA application's own files has its AMD half in the one
application's units and is not also built into the launcher. Everything
else such a change touches, and any shared element, library or plugin,
keeps the lock-step rule as written
([what ships meanwhile](gpu-backend-one-application-plan.md#what-ships-on-amd-meanwhile)).

Both columns describe the default ROCm CLI, which plays a launch on one of two
runners: the shared graph when the launch records telemetry, when its stitched
output is rotated after stitching, when it draws or reads a scoreboard without
saved corners or when `HSTREAM_AMD_PROGRAM_RUNNER=streaming` asks, and its
default runner otherwise. A row names the runner where an item is one runner's
alone. What a row gives the streaming CLI, a launch of the default CLI on the
shared graph has too, with one exception: a launch that plays there for the
scoreboard's selector alone is admitted as the default runner admits it, with
the Players layer alone, no preview rink map and no stitched archive. Where the
opt-in `hstream-cli-streaming` has a row's remaining item whole, the row says so.
It has part of some of the others — the stitched archive sink, the stitcher's
three tone properties, and the live controls less one property, the
scoreboard's corners, which Program refuses (`scoreboard-reselect` opens the
selector there; Stitched playback, which has no cropper, refuses both) — and
the feature table in
[the parity design](gpu-backend-parity-design.md#feature-ownership) is what
separates the two runners item by item.

| Boundary | Current implementation | Remaining AMD work |
| --- | --- | --- |
| Decode and encode | VA H.264/HEVC stereo readers, HEVC/MP4 output and the mobile copy's H.264/MP4 in the ROCm CLI | Additional application sink modes, including RTMP/RTSP network output and its configured branch dimensions |
| Allocation and pairing | Bounded VA DMA-BUF pools, HIP imports and exact stereo clock | Broader codec/device qualification |
| Stitching | Whichever runner plays: fresh or saved alignment, every saved-view edit the desktop saves, timed ice mask and HIP `hm-cupano` playback. On the shared graph alone: a saved post-stitch rotation and a rotation during Play | A rotation during Play on the default runner, which plays a launch that records no telemetry, is not rotated, needs no scoreboard selector and is not asked for the shared graph |
| Model execution | Native MIGraphX inference in the ROCm CLI | Broader numerical qualification and optional analytics |
| Tracking | Native geometric association, shared rink filter and camera policy | Appearance reassociation; telemetry-backed seek history, which the streaming CLI has |
| Crop and preview | Shared HIP crop into VA output; native-window EGL Program preview with tracked-player boxes | Source/Stitched channels, the Play and Rink diagnostics and the preview mini-map, which the streaming CLI shows |
| Desktop, jobs and publication | Saved Program playback and managed Program, 4K and mobile archives | Additional live controls, which the streaming CLI takes; exported job launch and highlight export |

`make perf-rocm` builds the optimized AMD `hstream-cli`, `hstream-ui`, and
`hstream-experiment-task` after preparing the private patched GStreamer VA
runtime and the private MIGraphX core. Run the AMD qualification Make targets
in the Build and test section
to exercise the kernels, video, inference, and tracking paths.

### Which backend a target belongs to

A target that only one backend has says so in two attributes, both from
`bazel/backend.bzl`: `tags = ["nvidia-only"]` with
`target_compatible_with = NVIDIA_ONLY`, or `"amd-only"` with `AMD_ONLY`. A
target with neither is portable and builds for both.

Bazel leaves a target out of a configuration it is incompatible with. So
`--config=rocm //...` builds nothing that needs CUDA, DeepStream or TensorRT,
and needs no NVIDIA SDK on the host. `make build-rocm` builds what `//...`
names and `make test-rocm` runs its tests. `//...` does not name targets
tagged `manual`: the AMD hardware tests are among those, and the
qualification targets in Build and test still run them.

Bazel also leaves out, without a word, whatever depends on a target it left
out. `make check-target-kinds-rocm` and `make check-target-kinds-cuda` ask
Bazel what each configuration leaves out and fail unless that is exactly what
is tagged for the other backend, so a portable target cannot drop out of a
build unnoticed. The one thing allowed for is a rule that a constraint of its
own leaves out on the host, such as a test for one CPU: Bazel is asked what
that constraint came to, and a rule left out only through what it depends on
is never excused. A new target only one backend has gets its kind in the same
change. That is a target that does not build without the backend's SDK. It
is also an executable or a test whose own sources ask for what only NVIDIA's
build has, even where it would compile: one of NVIDIA's GStreamer elements or
NVMM memory in a pipeline it builds, or an option or a command that the AMD
application refuses. `dual-record`, `video-player` and the drivers of the
NVIDIA application's inspector and calibration are of that kind. A target
with a branch for each backend stays portable, and so does one with a mode
for NVIDIA that has to be asked for, as `hstream_ui_test` has behind
`HSTREAM_UI_E2E_GAME_ID`. A library is judged by what it needs to build.

NVIDIA-only consumers still name their C++ dependencies through
`bazel/cuda_dependencies.bzl`, which keeps that dependency graph on CUDA in
HStream, hm-cupano and jetson-utils through the `cuda_only` build setting.
The wrappers are NVIDIA-only themselves. A ROCm build therefore configures
none of them and builds nothing for CUDA beside its own targets. Before, a
ROCm build of `//...` compiled the NVIDIA-only consumers too and needed both
SDKs; those targets are built and tested in the CUDA configuration only.
None of this provides an AMD implementation of DeepStream, TensorRT or NPP
workflows.

### Files a ROCm build may not have

`LICENSING.md` says what `LicenseRef-NvidiaProprietary` means. A file that
carries the tag belongs to NVIDIA's build. A ROCm build names none.
`build:rocm` applies the `licence_check` aspect of `bazel/licence.bzl` to
everything it builds. For each target, `scripts/check_licence_tags.py` reads
every source file of this repository that the target names, in `srcs`,
`hdrs`, `data` or any other attribute, and the build fails if one carries the
tag. It reads what the configuration selects, so a file that a `select` names
for NVIDIA alone is not in question, and it follows a generated file to the
sources of what made it.

No tagged file is allowed. `TAGGED_ALLOWED` names a tagged file with the
targets that may name it, and it is empty. Its last entry was
`configs/ds_hockey_app_config.yaml`, which the ROCm CLI, `hstream-job`, five
tests of `src/libs/program` and five of `src/apps/hstream-ui` name as data.
It is structural configuration that the AMD application and the desktop read;
nothing compiles it. It is built on NVIDIA's published sample configuration
since unit 7 of [the plan](gpu-backend-one-application-plan.md#unit-7-the-structural-files)
and carries no tag, and its entry went out in the same change: a target on
the list that stops naming its file fails the build, and so does a listed
file that loses its tag. A target that goes
on naming a file nobody reads any more is what the check cannot see:
`configs/ds_hockey_configure_stitching.yaml` was a second allowed file,
for four of those desktop tests, because the desktop passed it to its
`hstream-cli --clean` helper. The desktop invalidates in its own process now,
so the four tests no longer name the file and it is off the list.

What it covers and what it does not:

- A C++ compilation runs in a sandbox that holds the files its target and
  what it depends on declare. A header of this repository that nothing
  declares is not there to include, so reading every declared source covers
  it. Only an include path written as an absolute path into the checkout
  could reach such a header, and none is written that way.
- The HIP kernel compilations run in the sandbox as well, and each checks
  that for itself: before the compiler starts, `bazel/gpu_library.bzl` looks
  for the BUILD file of the kernel's package, which no kernel declares, and
  the compilation fails if it is there. So a kernel that is compiled outside
  the sandbox fails, whether a strategy on the command line, a mark on the
  rule or Bazel's fallback put it there. `build:rocm` asks for the sandbox
  for them by name, `--strategy=HipCompile=sandboxed`, so that a build given
  another strategy for the rest still compiles its kernels. The compiler's
  dependency file would not have done: the file a HIP compilation leaves is
  the host pass's. A debug build's kernel objects give `/proc/self/cwd` as
  their compilation directory, as its C++ objects do, since the sandbox is
  gone when the compilation ends. Two genrules of jetson-utils run outside
  the sandbox; they compile that repository's own kernels.
- Bazel does not carry this aspect into the toolchains a target resolves. A
  toolchain's own files are read when it is built, as part of `//...`. A
  `cc_toolchain_suite` no longer names toolchains at all: Bazel 9 makes one a
  `filegroup` with nothing in it, so the aspect's refusal of that rule kind
  has nothing to match; there is none in this repository.
- A target tagged `manual` is read when it is built.
- A file is tagged when its head gives the tag as its SPDX licence
  identifier. A file that quotes that whole line in its first 4,000 bytes
  counts as tagged and has to be reworded.
- A Python rule's `main` is not read: it picks one of the rule's sources by
  base name and need not exist where its label points.
- No AMD package is staged yet. The check of a staged package comes with it.

CUDA discovery honors
`CUDA_PATH` first, then `CUDA_HOME`, before it looks for `ptxas` on `PATH` and
then takes `/usr/local/cuda`. That `PATH` is the one `tools/bazel` starts Bazel
with, which holds no toolkit's own directory, so a `ptxas` found on it is in
the user's scripts directory or is a distribution package's, in `/usr/bin`.
A ROCm build has no target that depends on the toolkit's repository, and it
analyses with no toolkit installed. Debian's `nvidia-cuda-toolkit` package is
not a usable toolkit for an NVIDIA build: rules_cuda globs the whole toolkit
directory, that package maps `lib64` to the system library tree, and a
directory symlink cycle there, which HDF5 installs, fails the glob. A host that
has that package beside a toolkit under `/usr/local` names the latter in
`CUDA_PATH`. NVIDIA builds need CUDA 13 under `/usr/local` in any case.

### The one application's ROCm target

From [unit 22](gpu-backend-one-application-plan.md#unit-22-the-application-links-for-amd)
of the one application's plan a ROCm build compiles the NVIDIA application's
own sources. `//src/apps/hstream-cli:hstream-cli-one` is those sources with no
line changed, linked against `src/apps/hstream-cli/amd_sides/`: an AMD side
of every function the link asks of a seam, which answers what the AMD
backend says today or refuses by name what it does not do yet. The program
compiles three of the four shared files and links the fourth,
`deepstream_dsfieldmask.cpp`, from
`//src/apps/apps-common:deepstream_apps_common_amd`, an AMD-only library
that is not manual. The program is AMD-only and `manual`. No package ships
it and nothing starts it: the ROCm build's `hstream-cli` is the launcher
this document describes, unchanged. From [unit
24](gpu-backend-one-application-plan.md#unit-24-sources) it plays [a
stitched playback into the sink that
discards](#the-one-applications-stitched-playback), and from [unit
25](gpu-backend-one-application-plan.md#unit-25-detector-mask-tracker)
[Program into that sink](#the-one-applications-program). From [unit
28](gpu-backend-one-application-plan.md#unit-28-preview) it shows [Program
in a preview](#the-one-applications-preview). From [unit
30a](gpu-backend-one-application-plan.md#unit-30a-calibration-the-stages) it
calibrates [a game it has to calibrate
first](#a-calibration-in-the-one-application). From [unit
31c](gpu-backend-one-application-plan.md#unit-31c-the-benchmarks) it runs
[the decode benchmark and the application's detection
benchmark](#the-one-applications-benchmarks). From [unit
31f](gpu-backend-one-application-plan.md#unit-31f-the-player-scan) it runs
[the player scan of Stitching
Experiments](#the-player-scan-in-the-one-application). From [unit
31g](gpu-backend-one-application-plan.md#unit-31g-the-exported-job) it runs
[the job `hstream-job` exports](#an-exported-job-in-the-one-application).

```sh
bazelisk build --config=opt --config=rocm //src/apps/hstream-cli:hstream-cli-one
"$(bazelisk info --config=opt --config=rocm bazel-bin)/src/apps/hstream-cli/hstream-cli-one" --version
```

It answers five words: `--help`, `--version` and `--version-all`, and
`--benchmark-backend` and `--program-batch-capabilities`, which `main` answers
before the start-up. A command line is a question only when every word of it
is one. From [unit
23](gpu-backend-one-application-plan.md#unit-23-configuration) the AMD
start-up follows the launcher's `main` step by step: it reads the command line
with the launcher's parser, runs a valid `--clean` or
`--clean-from-control-points` with the launcher's cleaner, the text of
`AmdCleanStitching.inc` that both programs include, without selecting a
runtime, and selects the private runtimes for every other launch. A launch
that is neither a question nor a cleanup, neither of the two playbacks below
nor one of [the two benchmarks](#the-one-applications-benchmarks), nor one of
[the player scan's two lines](#the-player-scan-in-the-one-application), still
ends there, before diagnostics, before GStreamer and before a game is claimed,
with status 78 and one line:
`The AMD application does not yet support starting a launch: ARGUMENTS
(hm::application::StartUp)`. Three one-question forms that `main` answers
through a seam's function pass the start-up and are refused by that function.

A command line that both programs take gets the launcher's answer but for two
kinds. A help word beside other words: `-g GAME --help` is a launch here and
is refused, and `-g GAME --clean --help` ends with the launcher's parser's
`Unknown option --help` and status 1, where the launcher prints its usage for
both. The usage of this program is the application's option table, and a line
that names a cleanup is never handed to the application, whose table has a
cleaner of its own behind the word. And a line with an option nobody has: a
refused launch, status 78, where the launcher's parser ends it with status 1.
A refused launch has selected its runtime first, as a launch that the
launcher's parser turns down has: it writes nothing to a game, and where it
names no GStreamer registry it leaves the directory the selection makes,
`~/.hstream/gstreamer-1.0`, and nothing else.

`//src/apps/hstream-cli:configurator_guard_one` is the same sources and sides
compiled to capture the configurator's resolved document, AMD-only and manual.
Of the two programs it alone lets a launch go on to the configurator whatever
the start-up makes of the line, and only a launch that is given the place for
the document and that does not ask for the game to be configured anew. The
configurator then runs
on AMD as it does on NVIDIA. From [unit
25](gpu-backend-one-application-plan.md#unit-25-detector-mask-tracker) model
preparation compiles the detector of a launch that plays Program and keeps it
for the builder of its bin; a section that runs any other model is still
refused by its name.
[reference-run.md](reference-run.md#the-configurators-document-on-amd) has the
capture and its comparison with NVIDIA's document.

`amd_sides_test` holds each side's words, `amd_resolved_document_test` the
resolved document and model preparation, and `amd_clean_only_one_test` the
launcher's clean cases against the new program. `one_application_launch_test`
launches the two built programs, which are its data, so `make build-rocm` and
`make test-rocm` link them: a function that a seam's header gains and a source
of the application calls needs its AMD side in the same change, where a
refusal by name is enough until the unit that owns the seam.

#### The one application's stitched playback

`hstream-cli-one` plays a saved game's stitched panorama into the sink that
discards, the launch the launcher makes for the same words:

```sh
hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=FAKE \
  --stitching-calibration-only --start-time=270 -t=0.251
```

It prints the launcher's two records, `HSTREAM_AMD_FRAME sequence=N time-ns=T`
for each stitched picture that reaches the sink and `HSTREAM_AMD_COMPLETE
frames=N track-observations=0` once the stream has ended and the pipeline has
stopped, and for the same command line they are the launcher's, byte for
byte. A run bounded by `-t` or `--clip-end-time` holds `ceil(length × rate)`
pairs; one that is not plays to the recording's end; `q` with its line's end
and an interrupt stop it behind the pairs already taken, with status 0 and
the last record.

The graph is the NVIDIA application's, made by its own code: the cameras, the
lossless stream mux, the stitcher's bin, the batch demux and the sinks' bin.
AMD's sides supply two of its parts. The cameras are one element,
`program/VaStereoSourceElement.h`: the launcher's decode and conversion chain
(`VaStereoSourceBin`) with a thread that reads the two recordings, where the
launcher's runner reads them itself. Each camera is converted on its own pad
there, so the stitcher's bin has no converter of its own. The sink is a
`fakesink` in a bin laid out as NVIDIA's.

The start-up lets the launch on only in a form both programs' option tables
read alike (the playback's own options; a value that is a word of its own
may not begin with a dash; the game, the sinks and the sources each named
once; the stitched output's rotation at most once, as a plain decimal),
only into `FAKE` alone or under a window
([below](#stitched-playback-under-a-window-in-the-one-application)), only
where both programs
would read the same structural file, which `HM_CONFIG_ROOT` naming another
directory undoes ([the line's remaining
forms](#the-lines-remaining-forms-in-the-one-application) has the rule),
and only in an environment that asks for no managed run. The
stitched-only job ([below](#an-exported-job-in-the-one-application)) is the
one exception to three of these: it holds the job's flag, which the
launcher's table does not read, goes into the stitched archive alone, and
is a managed run. A launch under the launcher's runner variable
(`HSTREAM_AMD_PROGRAM_RUNNER`) is played: the application has one Program
graph, and says one line of it. A game
the application has to calibrate first is calibrated, from [unit
30a](gpu-backend-one-application-plan.md#unit-30a-calibration-the-stages)
on: [a calibration in the one
application](#a-calibration-in-the-one-application) has the lines, what the
start-up asks of them before the game is claimed, and what stays refused. A
game whose saved state says complete and whose files are there, but which
the configurator's own check, made with the game's lock, finds stale (a file
of the alignment older than what it was made from), is marked for a
calibration by the configurator, as on NVIDIA, which removes its rink mask
and stitched still, and is calibrated like any other. The launcher's
stitched playback refuses such a game and changes nothing in it but three
times, the state directory's and the two journals'.

A rotation may be named on the line (`--stitch-rotate-degrees`), and
`--options`, a settings overlay, the account's settings or the game's own
can give one. The start-up resolves the launch's settings as the launcher
would, without writing anything, and refuses a line whose settings do not
resolve, which a line on an account whose settings cannot be read is. Where
the rotation is not the one the game's saved output is of, the application's
configurator drops the game's saved rink mask, its stitched still and the
scoreboard's corners, as on NVIDIA, where the launcher's stitched playback
of the same line leaves them. Such a launch goes on from [unit
30c](gpu-backend-one-application-plan.md#unit-30c-a-turned-output) on: [a
turned output in the one
application](#a-turned-output-in-the-one-application) has what the start-up
asks of it before the game is claimed.

A line, this one or Program's, names of the settings the stitching's
calibration is made from only what its tables open, from [unit
25](gpu-backend-one-application-plan.md#unit-25-a-setting-of-the-calibration)
on. An option or an overlay that names another key under `stitching`,
`hstream_ui` or `pipeline.hmstitcher`, or `game.videos`, `game.stitching`,
`video_in.projection` or `video_in.rotate_degrees`, ends the launch with
status 78 before the game is claimed (`calibrating: the launch's options or
overlay name KEY, ...`). With such a key the application's configurator, as
on NVIDIA, can replace the game's selected-frame plan, publish the game as
pending or delete its calibration's files. What a line that may calibrate
may name beside a playback's is listed with [the
calibration](#a-calibration-in-the-one-application). What a playback reads
among them stays open: `stitching.blend_mode` and
`stitching.blend_feather_fraction`, `stitching.use_cuda_pano_n`,
`stitching.canvas_renderer`, the stitched output's rotation, and the
stitcher's `gpu-id` and `num-output-buffers`. One game is refused by what
its saved state holds: one whose saved maps do not fit the launch's limits
where a choice of the launch's solve is not the one the layers below its
line give (`calibrating: the AMD launcher would calibrate GAME before it
plays its stitched panorama (...)`): the stitcher would make the alignment
again from its input. Where the solve's choices are those layers', as where
an account's settings name another width, the configurator frames the saved
alignment again, a view edit, which the application plays into the sink that
discards and under a window ("A view edit in the one application", below). A
game whose settings keep a rotation that was authorized during Play and
never finished is opened where nobody holds the authorization, which the
configurator settles when it loads the game, and refused where the
authorization's process still runs and the launch would write the game (`a
rotation of the stitched output that is in progress: ...`).

The saved configuration's converter name is served by the build's one
converter: a game or a baseline that says `nvvideoconvert` plays through
`dsxvideoconvert`, and the log says so once. An AMD launch runs on one
device: a graph section whose `gpu-id` is not `runtime.amd.gpu_id` is
refused with both numbers.

What differs from the launcher's playback of the same line, beside the two
records, is listed in [the plan's
section](gpu-backend-one-application-plan.md#unit-24-sources): the other
lines each program prints (the application prints its playback record only
as a desktop's child, one every five seconds), the stitcher's output depth,
the stitcher's workspace on a card that reports more than 8 GiB, where the
application has none and the launcher has the compact one (below), the rink
model the application's
asset stage fetches into a home that lacks it, the settings file the
application writes again with the same document at every playback, and a
termination, which the application does not take: it dies by SIGTERM with
its claim left on the game, where the launcher releases it. The line also
plays under a window, with the recorded sound
([below](#stitched-playback-under-a-window-in-the-one-application)): there an
archive beside the window is refused by name, and any other set of sinks is no
line the start-up opens. A stage that runs a model is part of
[Program](#the-one-applications-program), but for the detector under the
detection benchmark, which runs behind this line's graph ([the
benchmarks](#the-one-applications-benchmarks)).

The stitcher's output buffers are the launcher's, and its workspace is a
launch's own choice. The application's configurator resolves
`runtime.gpu_memory_profile` for the card, as on NVIDIA: one output buffer
and the compact workspace on a card of at most 8 GiB, the structural file's
two buffers and no compact workspace on a larger one. A launch that chooses
the low profile (`runtime.gpu_memory_profile=low`, the desktop's Low-memory
choice) gets the one buffer and the compact workspace on any card. The
launcher has two
buffers on every card and the compact workspace by
`runtime.amd.compact_stitch_workspace`, which the baseline has on. Model
preparation writes the launcher's count into the stitcher's section in place
of the profile's (`amd_sides/LauncherStitcher.h`): the count the launcher
reads from the launch's layers. A chosen low profile loses its one output
buffer for the launcher's two as the automatic one does. The step says what
it wrote in a plain line on stderr, with no record's prefix, once a model
preparation: `The AMD
application gives its stitcher 2 output buffers, as the AMD launcher does
(pipeline.hmstitcher.num-output-buffers), in place of the configurator's 1
(GPU memory profile: low)`. A launch that names nothing therefore prints the
line under the low profile and none under the standard one. The workspace
stays the profile's unless a layer
above the baseline chooses it: by the stitcher's own
`private-properties.compact-workspace`, or else by the launcher's key. The
baseline's value of that key decides nothing for the application: on the
Radeon 780M, which reports more than 8 GiB, Program read above the
launcher's default runner without the compact workspace and under it with
it. The cropper's pool and the sources' and the detector's settings stay the
profile's.

One answer that differs from the launcher's is read from the code and shown
by no launch: a layer that writes `pipeline.hmstitcher.num-output-buffers`
as something that is no count. The launcher's shared graph ends such a launch
where it sets its stitcher's properties. In the one application the
start-up's reading of the launcher's answer fails, keeps nothing and says
nothing, so the step writes no count, and no workspace either where the same
launch chose one by the launcher's key; the application's own parser of the
section then says `Error setting value for key 'num_output_buffers'` and
sets no count.

`amd_stitched_playback_one_test` plays the launch on a Radeon with both
programs and holds the application to the launcher, and holds what a stale
game leaves whose calibration ends behind the claim. It and
`amd_stitched_playback_lifecycle_test`, the
same cases for the launcher alone, need a saved game as the lifecycle tests
do (`HSTREAM_AMD_TEST_GAME_ID`, `HSTREAM_AMD_TEST_START_SECONDS`).

#### The one application's Program

`hstream-cli-one` plays Program of a saved game into the sink that discards:
the stitched playback's line without the stage's word.

```sh
hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=FAKE \
  --start-time=60 -t=60 \
  --options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=DIRECTORY
```

It prints the launcher's two records, the last with what the tracker tracked
(`HSTREAM_AMD_COMPLETE frames=N track-observations=M`). Where the launch names
a directory for the play tracker's database, as above, it leaves the recording
the launcher leaves there: one sample for each stitched frame, with its
detections, its tracks and the camera's rectangles.

The graph is the NVIDIA application's, made by its own code. Between the
stitcher and the play tracker stand the detector, the field mask and the
object tracker, each the launcher's own element (`hminfer`, `hmfieldmask`,
`hmtracker`) in a bin the application asks its backend for, under the names
NVIDIA's bins have; the play tracker's bin and the cropper's are the
application's. Model preparation compiles the detector before the graph is
built, through the launch's model cache, and keeps it for its bin. It loads
GStreamer's VA plugin first, as the launcher has by then: the cache's key
takes in which SDK libraries are loaded when the cache is asked, and Mesa's
LLVM comes with that plugin. So the two programs name one compiled detector
by one key: whichever is launched first on a host compiles it, and the other
loads the entry. The detector stays kept while its bin has it: a pipeline
that the application makes again on the same context gets the same element
once the first is gone. The cache is asked once in a pass that prepares a
detector, which is once a launch today: every launch the one application
plays has one such pass. The stitcher's
output buffers are the launcher's, as in the stitched playback above.
Program's size is the launcher's too, whatever the stitched canvas: model
preparation writes the launcher's Program box, 3840 by 2160 as shipped, as
the cropper's size in the place of the size the configurator made from the
canvas, also under `no-crop` and for a box that is not 16 by 9, where the
launcher maps the panorama, or the camera's 16 by 9 rectangle, onto the box
each axis by itself. That holds on a line that names nothing in the
cropper's own property maps, which the application's builder reads and
the launcher does not read for a size.

From [unit 24c](gpu-backend-one-application-plan.md#unit-24c-the-reader-made-beside-the-models)
the launch's cameras are opened beside the detector's preparation. For a
launch that has a detector to make, model preparation begins the
recording's reader on a thread of the process's own, placed where the first
source will begin, and that source is given it when it is made
(`amd_sides/ReaderAhead.h`); before, the first source opened and placed its
cameras once its pipeline was started, behind the models, where the
launcher makes its reader ahead of them. Nothing a launch says changes, and
the model cache is asked with what it was asked with. On the Radeon 780M
the first pair of Program from second 60 comes 2.1 s behind the start of
the stage that plays where it came 3.5 s behind it, and 8.3 s from the
launch where it came 9.4 s (the launcher's 7.3 s); the models' step is
later, by 424 ms from second 60 and 36 ms from the recording's beginning,
the cameras being opened beside the detector's load. On the Radeon RX 9060
XT it comes 0.44 s behind that start where it came 1.66 s, and 10.2 s from
the launch where it came 11.4 s (the launcher's 9.6 s); the models' step is
later by 10 ms and 22 ms. A stitched playback, a
replay of a recording's tracks and a pass of a mask's preparation open
their cameras as they did, and gain nothing. `amd_reader_ahead_graph_test`
holds the step on a Radeon, with two synthetic cameras and a small model,
and is in `make test-amd-video`.

The start-up decides what it opens before the game is claimed, from a
reading of the launch that writes nothing. A game the application has to
calibrate first [is calibrated](#a-calibration-in-the-one-application).
Every other Program launch is refused by what it asks for: what
the launcher's admission refuses (a scoreboard in use is played, the
board's own recorded camera among them, and the selector opened:
[below](#a-scoreboard-in-the-one-application)), a size that the launcher's
layers and the resolved settings give
two ways, and a setting of the calibration named on the line (as for the
stitched playback, above). Program of a game whose saved output is rotated,
played at that rotation, is opened: the admission is asked as of a runner
that turns its output ([a turned output in the one
application](#a-turned-output-in-the-one-application)). A game that the
configurator's own check finds stale is calibrated, as in a stitched
playback.

What differs from the launcher's Program into `FAKE`, and is kept:

- `FAKE` is a plain discard sink, as NVIDIA's is. The launcher's discard
  output converts each picture and reads the sound, so the two programs' rates
  into `FAKE` are not one measure.
- A line on which the launcher's layers and the resolved settings give two
  boxes for Program is refused, where the launcher plays it by its layers.
  The box is the launcher's: a number of `video_out.output_width` or
  `output_height` stands in for the configured one where a layer above it
  gives one, and one of the two alone takes the other from the configured
  shape; model preparation reads it from the resolved settings, which have
  no layers.
- The stitcher's workspace is the memory profile's unless a launch chooses
  it, as in the stitched playback above: none on a card that reports more
  than 8 GiB, where the launcher has the compact one.
- Every stage's section has to name the launch's device,
  `runtime.amd.gpu_id`. The launcher reads that key alone.
- MIOpen has to be able to write the directory it keeps its compiled kernels
  in: `MIOPEN_CUSTOM_CACHE_DIR` where it is set, else `.cache/miopen` below
  the home. Where it cannot, a detector runs and its results are wrong, with
  status 0: on the RX 9060 XT the launcher's reference minute from one
  compiled entry gave 205,825 detections where MIOpen could write and 92,916
  where it could not, one launch each, and an entry that was compiled while
  MIOpen could not write gave 205,831 in a launch where it could. The launcher
  runs such a launch. The one application refuses it before its detector is
  made, with the directory. The look is of whether the directory can be
  written, and a launch that names `MIOPEN_CUSTOM_CACHE_DIR` has another key
  in the model cache and compiles its detector anew. It also refuses a
  `MIOPEN_CUSTOM_CACHE_DIR` that holds a `~`:
  MIOpen reads each `~` of the name as the home, so the directory it keeps
  its kernels in is not the one that was looked at.
- A detector's interval is its section's, `pipeline.primary-gie.interval`,
  bounded as the launcher's admission bounds it
  ([below](#the-rink-map-rink-framing-an-interval-and-the-launchers-bitrate-in-the-one-application)).
  An interval that only the inference file names is refused in model
  preparation's words, which the start-up asks before the claim; the bundled
  structural file's section names an interval, so no launch of the one
  application has one.
- The application's configurator writes the play tracker's generated
  configuration into the game, as on NVIDIA
  (`_hockeymon/hstream-runtime/play_tracker_config-<digest>.yaml`). The
  launcher resolves it in memory and writes no such file.
- Four settings that no launch here names are taken differently by the two
  programs, by their lines and in no launch.
  `pipeline.primary-gie.gie-unique-id`: the application takes the section's
  number and puts it in the inference file's place, the launcher takes the
  file's own; a section's 0 ends the application at model preparation where
  the launcher plays. The mask's two ratios: a layer's native
  `pipeline.ds-fieldmask.properties.raise-bbox-center-by-height-ratio` or
  `lower-...` stands over the canonical key for the application, and the
  launcher reads `ice_boundaries.*` alone. A relative
  `pipeline.primary-gie.config-file`: the application starts it at the
  structural file's directory, the launcher at the naming layer's own root
  first. And a `secondary-gie*` section with no `enable`: it is on for the
  application, which refuses it before the claim, in model preparation's
  words, where the launcher refuses only a flag that is set.

What a detector detects depends on its compiled entry. The same entry repeats
to the bit: on the RX 9060 XT in every recording compared, and on the Radeon
780M in all but one sample of one of four recordings of a minute, two by each
program, which differed from the other three in that sample's detections and
tracks and in no camera rectangle. Another compile of the same model does not
repeat: the launcher's
own two compiles of the reference detector gave 205,840 and 205,824
detections of the reference minute on the RX 9060 XT, 56,298 of them not equal
to the bit, and other camera rectangles. So the two programs are compared
under one compiled entry, which both name by one key, and
under it the one application's recording of the reference minute is the
launcher's to the bit on both Radeons: every sample, camera rectangle,
detection and track.

A compile also leaves something on the process: the SDK's compile of a model
leaves `std::cout` in fixed notation with two decimals, and a model that is
loaded from the model cache leaves the stream as it was. A number written to
that stream afterwards with no notation of its own then reads one way behind
a compile and another behind a load. The stitching library writes the record
of a leveling's angles and of a crop's edges so, with a precision of 17:
`pitch=0.5` as a rule, and `pitch=0.50000000000000000` in a launch that
compiled its detector ahead of its prompt, which Program's line does in a
graph the application keeps
([outputs on a graph that calibrates](#outputs-on-a-graph-that-calibrates)),
where the models are prepared ahead of the calibration. The desktop reads
either form. The one application keeps the flags and the precision of
`std::cout`, `std::cerr` and `std::clog` over the making of its detector
(`amd_sides/PreparedDetector.*`, `MakeWithStreamFormatsKept`), so its launch
prints the same numbers whether its model cache had the model or not
(the plan's unit 30m, second part). The recording's reader, which is made
on a thread of its own beside the compile (the plan's unit 24c), writes none
of the three streams. The AMD launcher keeps no such state:
behind a compile its later numbers on that stream are in fixed notation.
And on both backends the stitching library's own precision of 17 stays on
the stream for the rest of a run, as it did.

`amd_program_fake_one_test` plays the launch on a Radeon with both programs,
bounded, stopped by `q` and by an interrupt, and holds the application's
recording to the launcher's that way, and the application to a hit on the
launcher's key, with what each launch leaves in the
game; it also holds a launch that model preparation refuses and a stale
game whose calibration ends behind the claim. It and
`amd_program_fake_lifecycle_test`, the launcher's own cases,
need a saved game as the lifecycle tests do, a directory MIOpen can write, and
take a model cache to keep between runs in `HSTREAM_AMD_TEST_MODEL_CACHE`.

#### A pause and the desktop's commands in the one application

From [unit 27](gpu-backend-one-application-plan.md#unit-27-pause-and-commands)
`hstream-cli-one` takes a pause of its process, the keys `p` and `r`, and the
commands the NVIDIA application's own handlers answer.

A desktop pauses a run by stopping its process between `@process-pause N` and
`@process-resume N`. The application says `HSTREAM_PROCESS_PAUSE
status=prepared generation=N` once the AMD sides have made the pause
(`amd_sides/RunPause.h`): the cameras are held between two pairs and each
archive's output is paused behind the picture it has, and no output is opened
until the resume. An output that is being opened or finished as the pause
comes, or whose stream ends in that moment, is waited for first: it runs
against deadlines of its own, which a stopped process would run out. A
stream's end that reaches a paused output waits with it for the resume. The
pairs that were under way stay in the graph and come out after the resume, so
the acknowledgment comes within about a tenth of a second, with one archive or
with four, where the launcher settles first and answers after half a second
and more on the Radeon 780M. Where Program's picture has no output to wait
behind (the stitched archive alone, the sink that discards) the pairs under
way are reported after the acknowledgment. A run stopped for longer than
`runtime.amd.operation_timeout_ms` goes on when it is continued: the one
deadline of the sources' side, the wait for its last pairs, is measured on a
clock that stands while the process is paused, while the application's
pipeline is paused, and while a stage calibrates or waits for its operator
(`amd_sides/WaitReasons.h`).

Two things are the application's and not the launcher's. A run with a time
limit or a clip's end that stands paused for a minute is stopped by the
application's own watchdog when it is continued (`Timed run saw no video-time
progress for 60 wall-clock seconds; stopping`): it ends with status 0 and an
archive of the pairs played until then, where the launcher plays on. And the
keys `p` and `r` pause and resume the application's pipeline; the launcher
refuses them as no command. A stop behind the key `p` ends as any stop does:
the application plays the paused pipeline again and says nothing of that to
its sources, so the sources' graceful stop ends the pause the key said.

No sink of the application's sinks waits for a picture when its pipeline
changes state, with a render sink or without, as NVIDIA's file sinks do not
([unit 26d](gpu-backend-one-application-plan.md#unit-26d-the-archives-sinks-wait-for-no-picture)).
The pipeline has arrived in PAUSED in the call that asks, whatever stands in
the graph before a sink: at the start, where on a device that is no APU's
graphics the application starts its main loop only then; at the key `p`; and
at a pause of the process where the scoreboard's layout is asked for, which
pauses the pipeline first. So the application's pipeline plays, and its
commands are read, before a first picture has to come, on either Radeon and
into every set of sinks: in the unit's launches into an archive on the Radeon
RX 9060 XT the first picture came 1.2 to 2.0 s later. Nothing makes that
order. There a pause that stood in the input at the launch of a run into an
archive was prepared before the run's first pair, where without that unit
the run's first three pairs came first.

The commands are `@set-property` and `@set-properties` for the properties
of `RuntimePropertyAllowlist.h`, the typed tone transaction
(`@query-tone-controls`, `@set-tone-controls`), `@set-player-drawing`, the
Pipeline tab's three and `@reset-progress-rate`. Where the launcher answered
one in words or by a rule of its own, the application gives NVIDIA's answer:
a tone property addressed to the cropper is applied to the cropper and not to
the stitcher, the scoreboard's corners are taken as a command, a refusal has
the application's words, and a playback record comes an interval and not a
pair, only as a desktop's child or under a browser. [The plan's
section](gpu-backend-one-application-plan.md#unit-27-pause-and-commands) has
the table. `--progress-ui` draws the application's screen: its rows come with
its first playback interval, five seconds into the run, and its graph panel
draws the stages of the configuration.

After `@set-player-drawing` the Program cropper draws each tracked player's
box in the colour the player's object carries. The detector's and the
tracker's bins of the AMD side give every object of the detector's component
the border an object has when it leaves NVIDIA's elements: width 3, red and
opaque, no background. `hminfer` and `hmtracker` give none, and the launcher
has its play tracker colour the players instead: its boxes have each track's
colour, the application's the detector's, unless the play tracker colours
the players there too.

`amd_pause_commands_one_test` plays the cases on a Radeon against
`hstream-cli-one`, and `amd_pause_commands_lifecycle_test` against the
launcher on its shared graph; both are manual and need a saved game as the
lifecycle tests do. Each case holds a program to its own answer where the two
differ (`ANSWERS` in `AmdPauseCommandCases.py`).

#### The one application's preview

`hstream-cli-one` plays Program of a saved game into a preview: the render
sink alone, beside the sink that discards, or beside the archives.

```sh
HSTREAM_AMD_PREVIEW_OFFSCREEN=1 \
hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=RENDER \
  --ui-preview-windows=program:1001,stitched:1002,source0:1003 \
  --ui-preview-active=program --render-realtime --start-time=60 -t=20
```

Without `--ui-preview-windows` the launch has one window, the preview's own
or the one `--render-window-id` names, and it shows Program. With it the
launch has the desktop's channels, Program, Stitched and one for each
camera, and the application selects among them by `@set-preview-active`,
sets their layers by `@set-preview-overlays`, mutes the sound by
`@set-render-audio-muted` and captures what a channel's window presents by
`@capture-preview-frame`, as the NVIDIA application does. With
`HSTREAM_AMD_PREVIEW_OFFSCREEN=1` every preview draws into no window and a
window's number only names its channel. With `--render-realtime` Program's
preview keeps the source's pace and plays the recorded track of one camera;
the other channels show each picture as it comes and play nothing.

Behind each channel stands the launcher's own output, a `VaProgramBridge`
over a `VaProgramSink`, with the launcher's sizes
(`hm::preview::NativePreviewSize` over `desktop_preview`), layers, rink map,
capture and pacing: what this document says of them for
[the streaming runner](#opt-in-streaming-program-archive-cli) holds for the
one application too. Program's preview is the render sink's branch of the instance's sinks,
one more output beside the archives: a pair is reported when it has taken
its picture too, and the stream's end waits until it has drawn what it was
given. Stitched's channel takes the tracked panorama and a camera's the pair
before the stitcher. The application's key `p` pauses the picture and the
sound with its pipeline, and `r` lets them go on.

What differs from the launcher's preview, and is kept:

- The launch's channel is armed under request 2 and answered `GPU preview
  branch re-armed`, where the launcher says request 1 and `activated`; every
  later request of a desktop is one more than the launcher's. The
  application's own.
- A request sent before the first pair is answered once the graph plays.
- A selection in a launch without the desktop's channels, and a mute in a
  run without sound, are answered with an error line on stderr and no
  record, where the launcher says `status=unavailable` and
  `HSTREAM_RENDER_AUDIO muted=1 branches=0`. The application's own.
- A selection counts from the channel's own next picture, where the launcher
  counts from the next pair its source is given.
- The application does not wait for the outputs to take what the source was
  given before a capture, as the launcher does.
- A capture of `main` in a launch without the desktop's channels is a
  picture without an identity and without a receipt, as on NVIDIA, where the
  launcher says its three records under request 0.
- A capture's receipt names the two camera frames only where the launch
  names the stitcher's private property for them
  (`--options=pipeline.hmstitcher.private-properties.emit-frame-pair-meta=1`),
  as an NVIDIA launch does; the launcher asks its stitcher itself.
- A layer that names the size, the clock or the lateness of a render sink by
  the sink's own section (`width`, `height`, `sync`, `qos`) is refused. The
  launcher never reads that section and plays such a launch.
- A rink map that cannot be read is said on stderr, in the words NVIDIA's
  builder says it with.
- A window for a camera the graph has not is answered `unavailable` by the
  builder, in NVIDIA's words.
- A Stitched or camera preview that cannot be made, or whose output ends on
  what is no failure it keeps (caps it cannot take, a frame without its
  metadata), does not end the launch. The channel says `status=failed`
  under the request it is shown under, and the run plays on and ends with
  its stream. The launcher ends such a launch by name before it plays, and
  such a run when the output ends. Behind the failure the application takes
  no seek and its keys `p` and `r` do nothing: the channel's error has
  passed the pipeline, whose last state return reads as a failure from then
  on, and the application asks that return first. A pause of the process
  under the scoreboard layout's variable asks the pipeline to wait, so it
  is refused the same way for the rest of such a run ("runtime process
  pause failed: paced pipeline did not quiesce"); read, not played.
  Program's own preview failing ends the run in both.

What the render sink's own section would name comes from elsewhere: the
picture's size is `desktop_preview`'s, the pace is `--render-realtime` or
`playback.realtime`, and what a preview does with a late picture is its
sink's rule.

A launch's three drawing switches are played. With the debug switch the
archive is the players' one, and with the moving boxes' switch the plain
one, as in the launcher: the play tracker's own drawing is shown by a
preview's Play layer alone.

A preview that stands alone or beside archives plays what a line without it
plays of a recording
([unit 31e](gpu-backend-one-application-plan.md#unit-31e-managed-runs-and-recordings-under-a-preview)):
a recording the launch makes, a replay of a recording's tracks or of its
detections, a camera planned over the replayed tracks, a managed run for the
telemetry alone or into archives, and a recorded game played again under the
finalizer. A seek sent into a run that records or replays is carried out by
neither program: each refuses it in its own words. A desktop's launch whose
own layer switches its recording off records nothing there either. Such a
preview also plays the rink map on the archives, a camera framed by the rink
map, a detector that passes frames by and an archive at the launcher's
bitrate key
([below](#the-rink-map-rink-framing-an-interval-and-the-launchers-bitrate-in-the-one-application)).

Refused by name at the start-up, before the game is claimed: beside a
preview and the sink that discards (`RENDER,FAKE`), a recording's replay, a
managed run, a telemetry directory the launch names, a camera framed by the
rink map and a detector that passes frames by, each of which the launcher
plays and the desktop does not send
([unit 31e](gpu-backend-one-application-plan.md#unit-31e-managed-runs-and-recordings-under-a-preview));
an `HSTREAM_AMD_PREVIEW_OFFSCREEN` that is neither 0 nor 1, a GL
platform that is not EGL and, for a window the launch names, a window system
that is not X11, each in the launcher's words. `--show` is a word of a line
with `RENDER` among its sinks, from
[unit 30e](gpu-backend-one-application-plan.md#unit-30e-the-solves-stitching-experiments-asks-for)
on: Program's preview line says the same pairs and the same last record with
the word and without it. Named, each by its own form
([the line's remaining forms](#the-lines-remaining-forms-in-the-one-application)):
`--show-scaled`, which is the panorama's line's own,
`--source-render-window-ids`, `--web-preview-run-id` and
`--headless-render-video`. Refused as a launch: the desktop's channels
without a window for Program. A launch that is to leave a paused picture for the scoreboard's
layout is [the scoreboard's](#a-scoreboard-in-the-one-application). A seek
under a preview is
[unit 29](gpu-backend-one-application-plan.md#unit-29-seek)'s, and a stitched
playback under a window
[unit 29b](gpu-backend-one-application-plan.md#unit-29b-stitched-playback-under-a-window)'s:
[below](#stitched-playback-under-a-window-in-the-one-application).

`AmdPreviewCases.py` holds the launcher's preview cases as functions of a
program and its role, with a table of what each program says where the
answer is the launcher's own: `amd_preview_lifecycle_test` plays them with
the launcher and `amd_preview_one_test` with `hstream-cli-one` (both manual,
on a Radeon), `amd_preview_case_test` against a stand-in program without a
device, and `amd_preview_capture_one_test` is the preview's capture by the
one application. They need a saved game as the lifecycle tests do, with its
rink mask and, for the rink map's case, a reviewed rink map; a directory
MIOpen can write; and take a model cache to keep between runs in
`HSTREAM_AMD_TEST_MODEL_CACHE`. `amd_preview_outputs_graph_test` opens the
four kinds of output on a Radeon with made-up pictures, and is in
`make test-amd-video`.

#### A seek in the one application

From [unit 29](gpu-backend-one-application-plan.md#unit-29-seek)
`hstream-cli-one` takes `@seek` and `@seek-relative`: in stitched playback
and in Program into the sink that discards, and in Program under a window.
A run that writes an archive, records its telemetry or replays a recording
refuses a seek, as the launcher's does, in the application's words.

The application's seek replaces its sources. The stereo source element that
stands is flushed behind, stopped and removed, and a new one is made at the
place asked (`amd_sides/SeekSteps.h`); the launcher seeks its readers in
place. From
[unit 29d](gpu-backend-one-application-plan.md#unit-29d-the-reader-lent-across-a-seek-and-a-restart)
the new element is given the cameras the old one had open and seeks them to
the place, as the launcher does, where it made a reader of its own before
(`amd_sides/LentReader.h`); a calibration's restart, which makes the
pipeline again, hands them on the same way. It takes them only where every
chapter's file is still what it was when they were opened, asked by one
stat a chapter; where one was touched, linked or replaced since, it opens
the cameras anew, as every seek did, and plays the chapter as it is. The
launcher's one reader keeps a chapter as it was at the launch, and ends the
run where it next opens one that changed. The new source is held until the
application has published the replacement, so that its first pair is the
picture the seek completes on. The run's outputs retire their work on the
old place when the flush begins (`amd_sides/RunSeek.h`), and none is paused
while the pipeline waits in PAUSED for the new source. Each seek begins a
new run of pairs: `HSTREAM_AMD_FRAME` counts from nought again, and
`HSTREAM_AMD_COMPLETE` counts the pairs of every run of pairs.

What the application answers is what NVIDIA gets from the same lines, and
twenty-four of its answers are not the launcher's; [the plan's
section](gpu-backend-one-application-plan.md#unit-29-seek) has the table.
The ones a desktop or a script meets first: a seek past the run is moved to
the last place a seek can go to, a second before the run's horizon, where
the launcher refuses it; a seek sent before the answer of the one before it
is `rejected ... seek-in-progress`, where the launcher carries both out; the
answer comes once the application has seen the new place's first picture,
in no fixed order with that picture's frame record, where the launcher
answers first; under a time limit or a clip's end the run ends by its
position, where the launcher counts the pairs of every run of pairs; and
under the desktop's channels with none shown a seek is `rejected ...
local-render-disabled`. No command is read while the sources are replaced.
A seek that is asked once the stream's end has reached an output is
`rejected ... nonlocal-output-active`, with a line that says why: an AMD
output shows its run once, and the run ends as it was ending.

On the Radeon RX 9060 XT a seek's first pair comes, at the median, after
1,126 ms by the one application in Program into the sink that discards,
after 1,122 ms under a window and after 1,140 ms in a stitched playback,
where the launcher's comes after 1,204 ms into the sink that discards and
after 1,086 ms in a stitched playback. Its answer comes after 1,164, 1,148
and 1,194 ms, the launcher's after 1,121 and 1,039 ms in those two kinds;
the launcher has no counted reading under a window. No single seek of the
application took more than 1.4 s to its answer. That is the reading of
[unit 29d](gpu-backend-one-application-plan.md#unit-29d-the-reader-lent-across-a-seek-and-a-restart),
which hands the cameras on to a seek's new source: before it the
application's first pair came about 0.2 s later in each kind. On the Radeon
780M, read once and not as a timed reading, the application's first pair
comes after 1.6 to 1.8 s and the launcher's after 1.8 to 2.3 s. The plan's
sections of [unit 29](gpu-backend-one-application-plan.md#unit-29-seek) and
of unit 29d have the readings and their parts. No check holds a seek's
time.

Two answers that are no seek's are the stereo source element's from this
unit on. A launch started where the recording has no pair, at its length or
behind its last pair, is refused by name with the launcher's words; at
master the one application does not end there. And a run that is stopped
before its first pair plays that pair and ends in order with its last
record; at master the one application waits five seconds for the stream's
end and ends with no last record. The launcher plays no pair of a stitched
playback stopped so, and cancels a Program launch. The application reads a
stop every 40 ms and stops its sources when the stage is taken down, so the
pairs that come out before that are played too: behind a stop it shows one
pair at least, in order, and no fixed number of them.

`amd_seek_one_test` plays the cases on a Radeon against `hstream-cli-one`,
and `amd_seek_lifecycle_test` against the launcher on its shared graph; both
are manual and need a saved game as the lifecycle tests do. Each case holds
a program to its own answer where the two differ (`ANSWERS` in
`AmdSeekCases.py`), and `amd_seek_case_test` holds the cases to a stand-in
on either backend. `amd_seek_steps_graph_test` replaces a real source
through the nine steps on a Radeon (manual, in `make test-amd-video`). The
preview's cases (`AmdPreviewCases.py`) seek under a window: `seek_render`,
`seek_paced` and `desktop_seeks`, the desktop's own sequence of commands.

#### Stitched playback under a window in the one application

From
[unit 29b](gpu-backend-one-application-plan.md#unit-29b-stitched-playback-under-a-window)
`hstream-cli-one` plays a saved game's stitched playback under a window:

```sh
HSTREAM_AMD_PREVIEW_OFFSCREEN=1 \
hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=RENDER \
  --stitching-calibration-only \
  --ui-preview-windows=stitched:1002,source0:1003,source1:1004 \
  --ui-preview-active=stitched --render-realtime --start-time=60 -t=20
```

A launch that only stitches builds the application's graph without the
stages that take the panorama for Program, so what an instance hands its
sinks is the panorama, and its render sink is the stitched monitor: the
launcher's own output for this stage
(`VaProgramBridge::CreateStitchedMonitor`) behind the branch Program's
preview has on a Program launch (`amd_sides/StitchedMonitor.h`). It shows
the whole panorama with the brand mark at the size the desktop's preview
budget allows, or, on a line with `--show-scaled` and a ratio above nought,
at the size the configurator writes for the ratio
([the line's remaining forms](#the-lines-remaining-forms-in-the-one-application)),
is opened as the launcher's paced output with
`--render-realtime` and plays one camera's recorded track. Without
`--ui-preview-windows` the launch has that one window, the preview's own or
the one `--render-window-id` names.
With it the monitor is the channel `stitched`, and each camera the desktop
names a window for has its channel behind the sources. Such a launch has no
Program, and no other Stitched is attached: Stitched's own channel takes the
tracked panorama, which this stage does not make. The sink that discards
may stand beside the render sink. The commands, the pause, the capture and
the seek are the ones of [the preview](#the-one-applications-preview) and of
[a seek](#a-seek-in-the-one-application), and what those sections say the
application answers in its own way holds here too: the launch's channel
under request 2, a selection or a capture in a launch without the desktop's
channels, the key `p`, a seek's answer.

What differs from the launcher's stitched playback under a window beside
that, and is kept:

- The launcher says the size of the monitor's picture before the run
  (`HSTREAM_AMD_STITCHED_PREVIEW width=W height=H`). The application says no
  such record: its monitor opens at the first panorama, and the channel's
  `ready` names the size.
- A capture of `main` under the desktop's channels is the render sink's
  picture as the application reads it on NVIDIA, with no identity and no
  receipt; the launcher answers it as it answers `stitched`. A capture of
  `program`, which the stage has no channel for, is refused without a
  reason, where the launcher says `This run has no preview of that channel`.
- The layers' command in a launch without the desktop's channels is
  `failed ... reason=preview-unavailable`; the launcher applies it.
- The sink that discards beside the render sink is a branch of its own; the
  launcher plays the monitor alone. Either reports every pair once.
- The monitor is given the stage's stream, which is eight bits unless a
  stitched archive is written, as on NVIDIA; the launcher asks its stitcher
  for the ten-bit panorama. Either is one conversion of the stitcher's, and
  the monitor fits either into the same ten-bit picture. The stitcher cuts
  the eight-bit panorama where no tone is applied and rounds the ten-bit
  one, so without a tone the application's picture is the launcher's less
  one level in 45 to 47 of 100 samples, and never more than two levels off.
  The plan's section has a capture of each program's monitor against its
  camera frames, the two pictures' means with a tone and without, and one
  pair compared sample by sample.
- The desktop's Rink checkbox (`HSTREAM_UI_PREVIEW_RINK_MAP=1`) brings no map
  on this line in either program, whatever its other variables hold, and
  neither says a word of one: the monitor draws none.
- The stitched monitor plays about two percent under the launcher's on a card.
  On the Radeon RX 9060 XT, under Stitched's window with the fit by area and
  not paced, the application read 54.78 pairs a second where the launcher read
  55.94 in the same two readings, six runs of each (0.979); into the sink that
  discards the two played one rate, in runs that are no counted reading. The
  two queues of the sinks' bin, behind which the panorama reaches the monitor,
  are not where the time is: a bin laid out without them read the same rate.
  The line has five users of the HIP runtime's four hardware queues in both
  programs, and the application's output shares a camera converter's queue
  where the launcher's two converters share one. With five queues or more
  named by the launch's environment (the runtime's `GPU_MAX_HW_QUEUES`) the
  application's line read 0.993 to 0.997 of the launcher. No mend is made:
  [unit
  26d](gpu-backend-one-application-plan.md#unit-26d-the-archives-sinks-wait-for-no-picture)
  has the readings, and it is a row of the cutover's gate.

Refused by name at the start-up, before the game is claimed: an archive
beside the window where the line names it among its sinks, which the
launcher's parser turns down too (an option of the line that switches an
archive's section on is refused by the option's name); a window for
Program among the desktop's, which the launcher plays
beside Stitched's window and has no channel for; a managed run, which the
launcher refuses once its finalizer has made the manifest (`Archive
publication requires a video sink`, or `Publication requires telemetry
capture` for the telemetry alone); and the stitching benchmark with the
render sink, which plays into the sink that discards alone. `--show` is a
word of the line, from
[unit 30e](gpu-backend-one-application-plan.md#unit-30e-the-solves-stitching-experiments-asks-for)
on: the Stitching Experiments dialog's preview says it. `--show-scaled`
with a ratio above nought is a word of the line too, as the desktop writes
it beside `--show`
([the line's remaining forms](#the-lines-remaining-forms-in-the-one-application));
a ratio of nought is named. A
calibration's four options may stand on the line: what the application then
opens, and what it refuses, is under
[Outputs on a graph that calibrates](#outputs-on-a-graph-that-calibrates).

`AmdStitchedPreviewCases.py` holds the cases as functions of a program and
its role: `amd_stitched_preview_lifecycle_test` plays them with the launcher
and `amd_stitched_preview_one_test` with `hstream-cli-one` (both manual, on
a Radeon, with what the preview's cases need), and
`amd_stitched_preview_case_test` against a stand-in program without a
device. `amd_preview_capture_one_test` captures the monitor's picture in its
`calibration` case, and `amd_preview_outputs_graph_test` opens the monitor
among its four kinds of output.

#### A recording in the one application

From [unit 31a](gpu-backend-one-application-plan.md#unit-31a-recordings)
`hstream-cli-one` replays a recording, plans its camera over one, and is run
by the finalizer for the telemetry alone or to play a recorded game again
into its archives.

```sh
hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=FAKE \
  --start-time=60 -t=1 --require-telemetry-replay \
  --options=telemetry.reuse.mode=tracks \
  --options=telemetry.reuse.database=GAME_telemetry-1.db \
  --options=telemetry.reuse.run_id=RUN
```

The replay is the NVIDIA application's own code: it opens the recording once
it has claimed the game, switches its detector off and puts the shared
`hmtelemetryreplay` element in the detector's place, or in the tracker's for
a replay of tracks, and says `HSTREAM_TELEMETRY_REPLAY mode=tracks run=RUN`.
Under a replay of detections the tracker is the launcher's `hmtracker` on
the component the recording's detector had, after the launcher's own check
that the recording's detector passed fewer frames by than the tracker keeps a
lost track. No detector is compiled or loaded. What a replay records
is the recording's own for the part it plays, to the bit, and both programs'
replays of one recording are the same to the bit on both Radeons: no
compiled detector stands between them there.

With `--options=rink.camera.look_ahead.enabled=true` on such a line that
replays tracks, the application plans the camera over the recording and says
`HSTREAM_LOOK_AHEAD_CAMERA status=planned run=RUN ms=N`
([the look-ahead camera on AMD](#the-look-ahead-camera-on-amd)).

Under `hstream-finalize` a line into the sink that discards is a run for the
telemetry alone (`--telemetry-only`), which publishes the play tracker's
database and nothing else, and a line into archives may replay a recording:
the archive, its sidecar and the run's own database are published under the
game's next number, and under `--lookahead-N` where the camera was planned
([output labels](output-labels.md)). With the launcher given the
application's bitrate by its own key, the two programs' published 4K copies
of one replay are equal by `amd_sides/ArchivePairs.py`.

What the start-up refuses of such a line, before the game is claimed: a
replay the line requires and no setting selects, and a selection that does
not read, in the launcher's words; a planned camera without a replay of
tracks or beside rink framing, in the shared resolver's words; a line whose
sinks are not its manifest's kind, in the publication's words; a telemetry
directory set to null; and a structural file (`-c FILE`) other than the
bundled one.

What differs from the launcher, and is kept:

- The launcher refuses the planned camera's key; the application plans.
- A desktop's launch that switches its recording off
  (`hstream_ui.job.capture_telemetry=false` on the launch, with no manifest)
  records nothing in either program, whatever directory is named, the game's
  saved one or the line's own. The launcher plays it with its default runner;
  the application has one graph, takes the directory out of the play
  tracker's settings and says so in one line.
- A termination while a run records (SIGTERM): the launcher cancels, with
  status 143, its claim released, nothing under an archive's name and its
  database marked failed. The application has no handler for the signal in a
  playing stage, as on NVIDIA: the process dies by it, its claim stays in the
  game, the archive's file stays as far as it was written, and the database
  is left incomplete and holds no sample, where the launcher's holds the
  samples it had.
- The configuration a recording stores with its run is each program's own:
  the launcher's has the time of its first sample, the three configuration
  files the launch read and a layer of defaults; the application's is the
  configurator's, with the documents it read. Both store the camera files a
  replay finds its recording by.
- A managed run's manifest: the launcher takes the manifest's lock once it
  has claimed the game; the application reads the manifest before it claims
  and takes the lock where it registers an output.

`amd_rest_one_test` plays the cases on a Radeon against `hstream-cli-one`
with the launcher beside it, and `amd_rest_lifecycle_test` against the
launcher on its shared graph; `amd_managed_telemetry_one_test` is the managed
telemetry test with `hstream-cli-one`. All three are manual and need a saved
game as the lifecycle tests do. Each case holds a program to its own answer
where the two differ (`ANSWERS` in `AmdRestCases.py` and in
`AmdManagedTelemetryTest.py`).

#### The rink map, rink framing, an interval and the launcher's bitrate in the one application

From [unit 31b](gpu-backend-one-application-plan.md#unit-31b-the-rink-map-rink-framing-the-detectors-interval)
`hstream-cli-one` draws the game's reviewed rink map on its archives, frames
its camera by that map, runs a detector that passes frames by, and opens its
Program archive and its 4K copy with the bitrate the launcher's own key
names.

```sh
hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE \
  --enable-sinks=ENCODE_FILE,ENCODE_PROGRAM_MOBILE_FILE,ENCODE_STITCHED_FILE \
  --start-time=60 -t=60 --options=output.rink-map.enable=true
hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=ENCODE_FILE \
  --start-time=60 -t=60 \
  --options=pipeline.ds-playtracker.private-properties.rink-camera-enable=1
hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=ENCODE_FILE \
  --start-time=60 -t=60 --options=pipeline.primary-gie.interval=1
hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE \
  --enable-sinks=ENCODE_FILE,ENCODE_PROGRAM_4K_FILE \
  --start-time=60 -t=60 --options=runtime.amd.output.bitrate_kbps=20000
```

With `output.rink-map` on, the game's map is loaded once when the sinks of
an instance that writes an archive are made, and each archive's output draws
it on its own picture, as the launcher's outputs do: no AMD archive has an
encoder in the graph for the NVIDIA application's `hmrinkmap` element to
stand before. The tracked players come onto the Program archives' maps with
the second frame, and the stitched archive, which leaves the graph before
tracking, has the outline alone. A map that cannot be loaded is said in one
line (`HSTREAM_OUTPUT_RINK_MAP status=unavailable message=REASON`) and the
archives are written without it. An instance that writes no archive loads no
map and says nothing.

Rink framing is the shared play tracker's, given the game's directory by the
application's configurator, as on NVIDIA: the play tracker says
`HSTREAM_RINK_CAMERA status=prepared` and then `status=ready`, and a
recording holds the frame it framed with as `program` and the native
policy's as `program-native`. A detector's interval is the section's
number: the detector reads a pair and passes that many by, and the tracker
carries its tracks over them.

What the start-up refuses of such a line, before the game is claimed: what
the launcher's resolver refuses of the play tracker's rink-framing settings
(framing with no adjustment, a name of the group that is no setting, a
setting outside `private-properties`), in its words; a framed launch of a
game that has no saved rink map, in the sentence the launcher ends such a
launch with; an interval the launcher's admission refuses (below nought, of
the tracker's lost-frame budget or more, beside two-tile inference), in the
admission's words; and what the launcher's resolver of its archives refuses
of a line that names the bitrate key, an H.264 Program archive among it, in
its words. A map that is there and cannot be used ends a framed launch once
the game is claimed, in the same sentence, as in the launcher and on NVIDIA.

The bitrate key decides an archive's bitrate where a layer above the
baseline names it and no bitrate of the archive's own sink outranks it, by
the launcher's own rule, which the start-up asks the launcher's resolver
for. A number the device's encoder does not take is refused when the sinks
are made, in the launcher's sentence. An archive whose bitrate the key does
not decide keeps the application's own rule: its sink's bitrate, or the
cameras' bits a pixel, held at the encoder's highest.

On a line with the render sink each of the four is played as without it
where the preview stands alone or beside archives
([unit 31e](gpu-backend-one-application-plan.md#unit-31e-managed-runs-and-recordings-under-a-preview)).
Beside a preview and the sink that discards a framed camera and an interval
are refused by name, before the game is claimed: `a preview and the sink
that discards beside a camera framed by the rink map` and `a preview and the
sink that discards beside a detector that passes frames by`, each with its
key and `with RENDER and FAKE` in parentheses; the rink map and the key need
an archive, which that line has not. A launch that draws the game's rink map
on its archives and on its preview (the desktop's Rink checkbox) loads the
map once: the preview's side takes the map the sinks' side loaded. What the
launcher's resolver refuses of the rink map's settings (`output.rink-map`: a
size, a position or a count of pool frames it does not take, a value that
does not convert) is refused of every Program line before the game is
claimed, in the launcher's words, whatever the line's sinks and with the map
off too, as the launcher refuses it of every Program launch.

The cases for these are seven more of `AmdRestCases.py`, played where a
start gives it `--settings` and names none (`rink_map`,
`rink_map_unavailable`, `rink_map_managed`, `rink_framing`,
`rink_framing_unmapped`, `detector_interval`, `bitrate_key`); they need a
game with a reviewed rink map. `amd_rest_settings_one_test` plays them on a
Radeon against `hstream-cli-one` with the launcher beside it, and
`amd_rest_settings_lifecycle_test` against the launcher on its shared graph
(both manual). Under one compiled detector and one bitrate the two programs'
archives with the map, of a framed run and with an interval are equal by
`amd_sides/ArchivePairs.py`, and their recordings are the same to the bit.

The cases for the four beside a preview are ten of `AmdRestPreviewCases.py`,
played where a start gives it `--settings` and names none: the seven above
with a preview on every line, a launch with the map on its archive and on its
preview whose loads of the map are counted, a preview alone beside a
recording, and the two lines beside the sink that discards.
`amd_rest_preview_settings_one_test` plays them on a Radeon against
`hstream-cli-one` with the launcher beside it and
`amd_rest_preview_settings_lifecycle_test` against the launcher (both manual);
`amd_rest_preview_settings_case_test` holds them to a stand-in.

#### The one application's benchmarks

`hstream-cli-one` runs two benchmarks, and the benchmark drivers can measure
it in the launcher's place.

```sh
hstream-cli-one --benchmark-decode GAME --seconds=20
hstream-cli-one --benchmark-detection -g GAME --enable-sources=URI-MULTIPLE \
  --enable-sinks=FAKE --time-limit=86400 \
  --options=pipeline.primary-gie.config-file=CONFIGS/config_infer_yolov8m_hockey_roles_fp16.yaml
make benchmark-detection GAME_ID=GAME GPU_TYPE=amd BENCHMARK_ARGS=--shared-graph
```

The decode benchmark is the one the launcher runs: the start-up selects the
runtime, starts diagnostics, GStreamer and the selected runtime's VA plugin,
and hands the command line to the shared benchmark
([decode benchmark](decode-benchmark.md)). It claims no game and writes
nothing into one.

The detection benchmark is the application's, as on NVIDIA: the stitched
playback with the MIGraphX detector on every stitched frame, into the sink
that discards, and no stage that consumes a detection. The launch says what
it measures in the launcher's record, the card it runs on, and at its end the
frames that reached the sink and the objects the detector's component put on
the frames that left the detector, a seek's runs together:

```text
HSTREAM_PIPELINE_MODE mode=detection-benchmark downstream-video-stages=disabled
HSTREAM_DETECTION_BENCHMARK backend=amd source=va-stereo config=FILE precision=fp16 tiled=0 sink=discard model=ONNX
HSTREAM_BENCHMARK_DEVICE name=NAME node=NODE
HSTREAM_AMD_COMPLETE frames=N track-observations=0
HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=N detections=M
```

It is another graph than the launcher's `--benchmark-detection`, which is a
loop of the launcher's own over raw pairs: the two programs' numbers are not
comparable.

Where the two programs differ:

- The line. The application's is a stitched playback's line with the
  benchmark's flag in the stage's place: the cameras named
  (`--enable-sources=URI-MULTIPLE`), the sink that discards alone, and a time
  limit. The launcher's names no sources and takes a clip's end for a limit.
- What is refused, and when. Before the game is claimed the application
  refuses what the launcher's benchmark ends a launch for, in the launcher's
  words (a rotated stitched output, stitching that is off, a replay of a
  recording), and everything a stitched playback's line is refused for;
  a game the launch would calibrate first, which a stitched playback's line
  calibrates, is refused by the game's name. A
  detector AMD does not prepare ends the launch at model preparation, with
  status 3 where the launcher's is 1, behind the claim: the game is left as
  a playback leaves it, six paths of its state changed, with no claim.
- The record's inference file. Named through a link of another name, it is
  said by the name the launch's settings give it in the application's record
  and by the link's target in the launcher's. For a file named by its own
  name the two records are the same line.
- The progress screen's option. The launcher's parser takes `--progress-ui`
  on a benchmark's line and its benchmark draws no screen; the application's
  line admits the option, and the application is handed it.
- `--benchmark-stitching` is the launcher's. The application's stitching
  benchmarks are its stitched playback, which the stitching driver's
  streaming suite measures with `--shared-graph`, and the repeated pair
  (`--benchmark-stitching-only`).
- A plain stitched playback says no device record, and a benchmark's launch
  does. The drivers read a run without the record by the host's one AMD
  display device.

`amd_detection_benchmark_test` holds the functions behind the two answers
and the count without a device, `amd_sides_test` asks the two answers
themselves of a file named from a directory, `amd_benchmark_text_test` holds
the statements the start-up finishes the decode benchmark with, its handler
of GLib's log, the VA plugin's file it hands that benchmark and the three
refusals to the launcher's text, and the manual
`decode_benchmark_one_test` runs the decode benchmark's hardware test against
`hstream-cli-one` on a Radeon.

#### A stop, a termination and what a run writes in the one application

[Unit
31d](gpu-backend-one-application-plan.md#unit-31d-both-lifecycle-lists)
plays by both programs the cases of the lifecycle harness's two lists that
no file played by a program's role and that wait for no unit still open: the
stops of an archive's run, the clips and the archives a run writes; and one
the lists have not, a managed run that an interrupt stops. Most of it the
two programs answer alike: a stop in order (`q` at its first pair or at its
twentieth, an interrupt) ends an archive's run with status 0, a last record
and an archive that is whole, with a picture for each pair the run reported;
a clip says how it ended (`HSTREAM_CLIP_RESULT reason=end-boundary`,
`interrupted` or `source-eos`); three archives of one run have the sizes and
codecs the launch names; and the stitched archive is the panorama in its own
shape, in ten-bit HEVC, toned once.

What follows is where `hstream-cli-one` answers as the NVIDIA application
does and the launcher otherwise. Each is the application's answer and is
kept.

- **A termination.** The launcher takes SIGTERM: it says that it is
  cancelled (`hstream-cli: CANCELLED: Program aborted`, or another word for
  the moment the signal came at), ends with status 143, leaves nothing under
  an archive's name and gives the game back. The application has no handler
  for the signal while a stage plays, as on NVIDIA: the process dies by it
  and says nothing. Each archive's file stands as far as it was written,
  with the configurator's lock file (`NAME.hstream-lock`) beside it, and the
  game stays claimed (`_hockeymon/game-operation.yaml`). An interrupt that
  comes together with the termination changes neither answer.
- **The next launch of a terminated game.** The launcher's game is free. The
  application's is owned by the run that the signal ended: its next launch
  is refused before anything plays, `FAILED_PRECONDITION: Game is owned by
  pipeline ID; wait for confirmed completion or cancellation cleanup`,
  status 9, and the claim stays as it was until the owner is reviewed
  ([ownership recovery](ownership-recovery.md)): the desktop's **Review
  ownership…** offers **Force release** for a recorded process that cannot
  be verified.
- **The input's end in a pause.** The launcher cancels a paused run whose
  input closes (`hstream-cli: CANCELLED: Runtime input closed while Program
  was paused`, status 1, nothing under the archive's name). To the
  application the input's end is nothing: in the two seconds the case
  watched it, the run reported no pair and did not end, and an interrupt
  then ended it in order. A run with a time limit or a clip's end, as the
  case's is, is the watchdog's after sixty seconds with no picture out
  ([above](#a-pause-and-the-desktops-commands-in-the-one-application)): the
  case did not wait for that.
- **A stop that is in the input at the launch.** The launcher reads its
  input before it plays a pair and cancels an archive's run (`Program
  stopped before its first completed frame`, status 130, no archive). The
  application reads its input once its graph plays: it ends in order behind
  the pairs it has played, with status 0 and an archive of them.
- **A seek in a run that writes an archive** is refused by both:
  `HSTREAM_SEEK status=failed ... reason=local-render-required` by the
  launcher, `status=rejected ... reason=nonlocal-output-active` by the
  application.
- **Program's channel selected with no preview.** The launcher answers a
  record (`HSTREAM_PREVIEW channel=program status=unavailable ...
  message=Desktop preview windows were not configured`); the application
  answers a line of its log (`runtime preview activation failed: GPU-native
  UI previews are not configured`). A selection of a preview's layers is
  refused by both in the same record (`HSTREAM_PREVIEW_OVERLAYS
  status=failed ... reason=preview-unavailable`).
- **The stitched archive's scaling filter.** The launcher refuses a stitched
  sink that names none (`pipeline.sink5.interpolation-method`); the
  application takes the sink with the default filter.
- **Records.** `HSTREAM_AMD_PANORAMA` and a playback record a pair are the
  launcher's; the application says the stitched archive's size in the
  archive's own record and prints playback records an interval, and only as
  a desktop's child or under a browser.
- **A managed run whose program is interrupted.** The launcher completes the
  run and the finalizer publishes its archive. The application ends in order
  too, with its archive whole in the working directory, and completes the
  run as failed, as on NVIDIA: the finalizer publishes nothing, says
  `Encoding did not complete; working data retained at DIRECTORY` and ends
  with status 1. An interrupt sent to the finalizer itself fails the run
  with either program, status 130.

`amd_list_one_test` and `amd_list_outputs_one_test` play the cases on a
Radeon against `hstream-cli-one`, and `amd_list_lifecycle_test` and
`amd_list_outputs_lifecycle_test` against the launcher on its shared graph;
all four are manual and need a saved game as the lifecycle tests do, and the
outputs' two need `hstream-finalize`. Each case holds a program to its own
answer where the two differ (`ANSWERS` in `AmdListCases.py`), and
`amd_list_case_test` holds the cases to a stand-in with no device: of its
host it needs Python with PyYAML and the kernel's process table, and it was
run so on x86-64 under both builds and once on the Jetson.

#### A calibration in the one application

`hstream-cli-one` calibrates a game before it plays it, from [unit
30a](gpu-backend-one-application-plan.md#unit-30a-calibration-the-stages)
on: a game that is new, whose calibration is pending, that lacks a file of
its alignment or its rink mask, whose mask is of another frame time than the
launch asks for, that its line forces (`--force-reconfigure`), or that the
application's configurator finds stale. The calibration is the
application's own, as on NVIDIA: its configurator decides what a launch has
to make, its stages run the passes and the restart, and the shared stitcher
does the work behind the AMD sources.

```sh
hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=FAKE \
  --start-time=60 -t=0.25 --options=stitching.max_output_width=2048 \
  --options=pipeline.hmplaycropper.show-scoreboard=0
```

On a game that holds its two cameras and nothing else, that line makes the
alignment and the rink mask and then plays a quarter of a second of Program;
a new game has no scoreboard corners, so the line switches the board off:
with the board on, the selector's page would open at Program's first picture.

Either line calibrates, the stitched panorama's or Program's, into the sink
that discards. Where the rink mask is of a selected time, the baseline's
choice, the application makes the alignment and the mask in passes of their
own, each into a sink that discards, and the graph the launch asked for
plays a saved game, with whatever outputs its line names. Any other
calibration is made in the graph the line asks for, and from unit 30b on
that line too may name Program's archives, Program's preview or, on the
panorama's line, the stitched monitor: see [outputs on a graph that
calibrates](#outputs-on-a-graph-that-calibrates). Four options more may
stand on a line:
`--stitching-calibration-with-ice-mask`, `--force-reconfigure`,
`--stitch-frame-time` and `--clean-expected-invalidation-id`, the saved
calibration's owner. The environment may ask for a calibration's completion
with `HSTREAM_CALIBRATION_PENDING=1`, the one value both programs take for
the request, and may name the owner (`HSTREAM_CALIBRATION_INVALIDATION_ID`)
only where the line's option names the same.

What a launch that calibrates may name is one closed table
(`kOpenCalibrationSettings` in `amd_sides/CalibrationLaunch.h`); on the
desktop's main window's two lines that window's own table stands beside it
(below in this section: "Where the start-up sees the window's line
calibrate"). Where the
start-up sees the launch calibrate, a forced one included, its options and
its overlay name the settings of those tables and no other, and a key below
one of them is none. The closed table's: the matcher (`stitching.control_point_matcher`), its two
filters (`stitching.control_point_filtering.epipolar_ransac` and
`.homography_consistency`), the method its control points are selected with
(`stitching.control_point_selection`), the number of frame pairs by both keys
(`pipeline.hmstitcher.calibration-frame-count`, as the launcher reads it,
and `stitching.calibration_frame_count`, as the application does: a line the
two would read as two numbers is refused), the canvas width
(`stitching.max_output_width`), the rink mask's frame time and the reference
(`stitching.rink_mask_frame_time`, `stitching.stitch_frame_time`), the
stitched output's rotation by the two settings `--stitch-rotate-degrees`
writes (`stitching.post_stitch_rotate_degrees`,
`pipeline.hmstitcher.post-stitch-rotate-degrees`), the
blend's two (`stitching.blend_mode`, `stitching.blend_feather_fraction`),
six that the calibration's cases and a managed run's line name on such a
line (`telemetry.enabled`, the job's switch of its recording,
`hstream_ui.job.capture_telemetry`, the cropper's `show-scoreboard`, the
detector's inference file, the model cache's directory and the sound device
of a preview), and six settings the
desktop writes itself, the Stitching Experiments dialog on every line it
makes and the main window on a stitched stage's line and with a calibration
pending, each open at the one value those sources write and at no other:
`pipeline.streammux.batch-size=2`,
`.sync-inputs=0`, `.batched-push-timeout=2147483647`,
`.frame-num-reset-on-stream-reset=0`, `.frame-num-reset-on-eos=0` and
`pipeline.hmstitcher.show=0` (`kDesktopConstants`; `amd_calibration_launch_test`
reads `StitchingExperimentDialog.cpp` and `HStreamWindow.cpp` for them).
Three more are what an exported job's line names: the switch of the recorded
sound (`pipeline.hmaudio.enable`, as 0 or 1 where the line names it, and
held to 1 by the window's table on a line without the job's flag; a lower
layer's value there ends no launch and is asked nothing), and the stitched
archive's filter and bitrate (`pipeline.sink5.interpolation-method`,
`pipeline.sink5.bitrate`), read of whichever layer names them where that
archive is among the line's sinks, the filter as a name the application's
parser knows and the bitrate as a whole number above nought that an int
holds.
Each value is read before the game is claimed with the reader the
application reads it with: a filter spelled `1` is no YAML boolean, a
reference has to be `[-]HH:MM:SS` with an optional `.mmm`, a blend the live
stitcher does not run is refused, and a map or a list at one of the keys is
refused whichever layer made it. A line the start-up sees play may name
those settings beside what a playback reads; of the desktop's six it is held
to the value of the stitcher's own preview alone.

The Stitching Experiments dialog's two lines for a candidate are opened, from
[unit 30e](gpu-backend-one-application-plan.md#unit-30e-the-solves-stitching-experiments-asks-for)
on. Its solve is the stitched stage into the sink that discards, under the
candidate's owner, with the desktop's variables for a completion
(`HSTREAM_CALIBRATION_PENDING=1`, the owner, the start stage, the
inspection's frames and the two counts); its preview is the stitched stage
under the dialog's window with `--show`. The application takes `--show` for
"the render sink is on", which a line with `RENDER` among its sinks has said
already: the word is opened there, and refused where a layer holds a render
sink of the other type, which it would switch on. The calibration's case for
the two lines captures the configurator's document of the preview's line,
less the desktop's two words for its window, with the word and without it,
and holds the two the same. Program's preview line and a stitched playback
under a window take the word as well, where the units before refused it as
a launch.

Three rules hold for the lines the start-up opens. A line's sinks and
sources are named by `--enable-sinks` and `--enable-sources` alone: the
application applies a line's other options after it has switched the
pipeline's `sink*` and `source*` sections by those two, so an option that
names such a section's `enable` or `type`, however its key is spelled
(`pipeline..sink5.enable` is that setting too), is refused, and so are the
overlay's `type` of such a section, its `enable` of one without a type, its
`config-file` of one, and the two settings that bring sources of another
kind. No two options name one setting, or a setting and one below it: the
AMD launcher applies a line's option groups in the line's order and the
application applies every option in the order of its key, and such a pair
can make two documents of one line. And no layer asks for the sample
application's timed remake of its pipeline
(`pipeline.tests.pipeline-recreate-sec`). The first rule and the third hold
but for four lines: they are asked of the pipeline as the application leaves
it, and for the two benchmarks' lines, a player scan's and a
materialization's the application shapes the pipeline with a function of its
own after everything of the launch, which writes each sink's switch and type
and sets the timer to nought. An option that names one of those is not
refused on such a line as a sink the line names or as a timed remake; a
source's switch, and a sink's own file by the overlay, are refused there as
on any line.

A launch that calibrates writes its game before the first AMD side is asked
about it. The configurator publishes the calibration as pending under an
owner, deletes the files of a generation that is pending already and marks a
game it finds stale, and only then are the models prepared and the graph's
bins built. So the start-up asks before the game is claimed, of every line it
opens, what a side could still refuse of the launch as it resolves
(`amd_sides/CalibrationLaunch.h`): the settings the options name, the AMD
launcher's own checks before it drops a mask, and model preparation's steps
and the builders' rules for each pipeline the launch can make, shaped as the
application shapes it (a recording's replay switches the detector's section
off, and the tracker's for a replay of tracks). By what it
sees of the calibration in the game's files and its saved state it asks
three things more: for a solve Hugin's tools, each by the variable that can
name it (`HM_PTO_GEN`, and with the NONA mapping `HM_AUTOOPTIMISER` and
`HM_PANO_MODIFY`, then `HM_PANO_TRAFO`, or `HM_NONA` and `HM_ENBLEND` for
Hugin's renderer), and the model of a matcher whose model is never fetched
(DeDoDe with LightGlue's, and any matcher's that `HM_NATIVE_MODEL_DIR` or
the matcher's own variable names), in the stitching library's words where
the file is not there; for a calibration the two variables a desktop sets
(`HM_MAX_CONTROL_POINTS`, `HM_STITCH_CALIBRATION_FRAME_COUNT`), which have to
be the settings' numbers; and for a game whose cameras are saved where two
of the calibration's frames are in the recording: the reference pair,
whether its time is counted from the recording's end or from its beginning
(with the launch's start, for a reference at the beginning), and the frame
of a rink mask of a selected time. For a reference counted from the
beginning and for the mask's frame the chapters' lengths are read only as
far as the place needs them (`amd_sides/RecordingLength.*`,
[unit 30j](gpu-backend-one-application-plan.md#unit-30j-the-recordings-length-as-far-as-it-decides)):
the place is inside once the chapters read so far, from each camera's first
on, pass it by a second, and every chapter is read only where they do not.
The chapters it leaves are read behind the claim, once each.
Each refusal ends the launch with status 78 and leaves the game as it was.

No solve is opened that a changed choice asks for, but on a forced line. A
line whose matcher, filter or selection's method of the control points is
not the saved calibration's own is refused before the claim: in the
configurator's words where the calibration is saved under an owner
(`Stitching backend choices were superseded for this calibration
generation`), by name where it is not, because the configurator would then
make an alignment whose rink mask it cannot publish. A forced line
(`--force-reconfigure`) of the game's own reference makes the calibration
again with the launch's own choices and at its canvas width: its clean
removes the saved output first. But where it names an owner whose claim
records another choice, the configurator reserves the line's choices under
that owner and the stitching library refuses them: that line is refused
before the claim, in the same words.
A line whose reference is another time than the game's, forced or not, makes
the calibration again with the saved calibration's choices and at the saved
maps' width alone. With another choice or another width it is refused by
name. A launch of such a line that was not forced solved at the new
reference, framed the saved alignment again in a pass of its own, made its
mask in a third pass (`Ice surface calibration is ready`) and ended there
with status 10, by the application's count of preparation passes (`Rink mask
preparation did not produce a reusable mask`). The forcing word does not
reach the pass that frames again, and no launch has played a forced line of
another reference. So are a line whose reference is another time
than the game's and whose frame count is not the one the configurator then
saves, a solve that could not replace the game's saved output (a game
without an owner that has lost every mapping file), and a launch that a
saved claim binds to another reference, start or owner. What the saved game
holds is read with the stitching library's own readers where it publishes
one.

The selection's method is compared with the one the saved calibration was
made with: its claim's or its canvas record's, and `legacy` where neither
recorded one. The stitching library writes a launch's method into the
game's settings wherever it is not the saved one, so a calibration from
before the method was recorded would be made again by a line that names
none. That line is refused, and its words name the line that plays the
calibration as it is (`--options=stitching.control_point_selection=legacy`).
Where the saved calibration's claim records no method the configurator
would not refuse the launch: the library records the launch's method in
such a claim, and the calibration is made again with it. The refusal's
words say that. A saved method that does not read, a claim's that is null
or no method's name, ends a launch once the game is claimed: it is refused
before the claim in the stitching library's words. The stitching
benchmark's line is not asked for the method: the configurator neither
writes nor reserves a choice there, so a game from before the method was
recorded is measured as it is. That line names of the calibration only what
the benchmark varies (`stitching.enabled`, the blend's two,
`stitching.use_cuda_pano_n`, and the stitcher's preview, precision, device
and output buffers): any other setting of it the configurator turns down
once the game is claimed, and the start-up says that first, in the
configurator's words (`The stitching benchmark cannot override a calibration
setting: KEY`).
The desktop's Play is not that line: the main window writes its control's
method into the game's settings at every Play and plans the calibration
again itself where that is not the saved one.

A solve from what a game saves for one is opened where the stitcher would
take it. A game can save the frame pairs its calibration is solved from
(`stitching.calibration_frame_selection`) with the bundle of their retained
frames, and an edited match set (`stitching.manual_control_points`). The
stitcher reads both from the game's own settings where it starts, after the
launch has written the game, and ends the launch on a precondition that
fails; the start-up asks the same preconditions before the claim, in the
stitcher's words (`SavedSolveInputsRefused`). It asks the frame store for
its inspection validation and loads a match set without its images, so a
still that was changed since it was retained ends the launch behind the
claim, with the game left pending. An edited match set on a line whose
reference is another time than the game's is refused by name: the
configurator would publish the game at the line's reference with the set
kept, and the stitcher refuses a set that was edited at another. A saved
plan on such a line is refused in the configurator's own words, and on a
line that names a count which is not the plan's by name: for another count
the configurator removes the plan. A plan without its retained frames is
opened where it records the wrapped scan's clock, as a player scan's plan
does: the stitcher reads such a plan's stills from the recordings where the
solve wants them (unit 30i, below). The Stitching Experiments dialog asks
for no launch that retains a plan's frames, so its own first solve of a
Players candidate is that line. A plan that names no clock stays refused:
the stitcher would take its pairs from the stream.

What the start-up cannot know stays behind the claim, and a launch that ends
there leaves the game pending for the next launch to calibrate: a game only
the configurator finds stale that then meets a refusal in a side, or that
the launch replays a recording over (the application ends a replay on a game
it has to calibrate, as on NVIDIA); the frames' places in the recording of a
new game and of other source starts, whose cameras are found or synchronized
only then; a tool that is there and fails, and `nona` and `enblend` where
the in-process renderer declines a view; a section of the pipeline that the
application's own parser does not take; a matcher's model that has to be
fetched; the detector's compile; the graph's plugins; a chapter's header;
the device's memory. Four ends leave more than a pending game, and the
plan's sections for units 30a and 30e tell each. A forced line whose
reference or whose start lies outside the recording removes the calibration
and makes none, as the launcher's does on the same line; so does a forced
line on a game whose own file spells its reference in a way only a hand
writes, which the launcher calibrates; and so does a forced line whose
matcher's model has to be fetched (SuperPoint with LightGlue's, LoFTR's)
where the fetch fails: the forced clean has removed the saved calibration by
then. A solver's choice that a
lower layer or the game's own settings changed since the game was
calibrated, other than the matcher, the filters and the selection's method,
makes the alignment again on a game without an owner and cannot publish its
mask: every later
launch that makes its mask then ends the same way until one with
`--force-reconfigure`. That is the shared configurator's end, as on NVIDIA.

Refused by name before the claim, what of a calibration the plan's [unit
30](gpu-backend-one-application-plan.md#unit-30-calibration) has not played
yet, each said with the unit that owes it or that none does: a view edit on
a launch that turns the saved output (a row of the cutover's gate; no unit
yet), before a scoreboard that would find no corners behind it where nobody
can be asked (the cutover's list; no unit yet), in the launch's own graph
over four real corners of its board (a row of the cutover's gate; no unit
yet), or of a board in use at corners the launch's overlay names
(final); saved maps that do not fit the launch where a choice of its solve
is not the one the layers below its line give, on a line that is not forced
(no unit); and a saved frame plan without its retained frames that records
no scan's clock, on a line that solves from it (no unit: the plan a player
scan writes records its clock, and is opened from unit 30i on). A
calibration that is asked a prompt in the line's own graph under an archive
or a preview, or in a managed run, is played since the second part of unit
30g, a solve's prompts with a reframe's; on a graph the application keeps
it is played under a preview alone, and a view framed again with it, and an
archive, or a preview in a managed run, stays refused for both, each by its
own name, as does a prompt on a launch that turns the saved output there
(below). A calibration under a prompt's variable that
has no owner is refused too, and that refusal is final (below). Two things
of a launch that calibrates are refused by name and are no later part's as
they stand: a recording's replay on a launch of Program that calibrates, in
the application's own sentence (`Historical telemetry requires completed,
unchanged stitching calibration`), which the application says once it holds
the game; and a camera framed by the rink map on a launch that makes its
alignment or frames it again, because the reviewed map is of the alignment,
or of the view, that the launch replaces. A managed run of the panorama's
line stays no line: it writes no archive and records nothing. A scoreboard
whose saved corners a new alignment retires is played into the sink that
discards: the page comes behind the calibration
([below](#a-scoreboard-in-the-one-application)), under a preview and into
archives alone; in a managed run that page is played under a preview behind
a calibration made in passes and is refused by name otherwise, on a graph
the application keeps it is refused by name under an archive or a preview,
and so is a scoreboard that would find no corners behind a view framed again
where nobody can be asked, prompts disabled or a detached run, and one
behind a view framed in the launch's own graph where the launch's settings
hold four real corners: with an operator to ask, the page behind a view
framed again in passes is played into the sink that discards, into archives
alone and under a preview, and the page behind a view framed in the launch's
own graph, where the launch's settings hold no four real corners, into the
sink that discards
([unit 30n](gpu-backend-one-application-plan.md#unit-30n-the-windows-lines-whole)).
A launch
at another rotation of the stitched output than the saved mask's goes on
from unit 30c on ([a turned output in the one
application](#a-turned-output-in-the-one-application)), and its scoreboard
is asked the same way, because a turn retires the corners too: the page
behind a turn is opened on every set of sinks, and in a managed run it is
asked as the page behind any calibration is there; a view edit on such a
launch stays refused by name. Three lines
never calibrate. The stitching benchmark (`--benchmark-stitching-only`)
plays a saved calibration, so on a game the start-up sees calibrate it is
refused by the game's name before the claim (`the stitching benchmark of a
game that would be calibrated first: ...`); the configurator's own refusal
of it, behind the claim and before it writes, stands behind that for what
the start-up does not see. The detection benchmark (`--benchmark-detection`)
is refused the same way (`the detection benchmark of a game that would be
calibrated first: ...`), and no refusal behind it is the benchmark's own:
the configurator asks its benchmark's rule of the stitching benchmark alone.
A [player scan](#the-player-scan-in-the-one-application) reads a saved
calibration and makes none: on a game the start-up sees calibrate it is
refused by the game's name too, in the sentence the application ends such a
scan with behind its configurator's writes (`a player scan of a game that
would be calibrated first: ...`).

The desktop's main window names two settings of the calibration on every
line it writes: the cameras' synchronization method (`stitching.sync_method`)
and the stitcher's precision (`pipeline.hmstitcher.properties.high-bit-depth`,
as `auto`, `1` or `0`). On a line the start-up sees play, the one application
opens each where naming it changes nothing of the game that its configurator
decides (`amd_sides/WindowLine.*`,
[unit 30h](gpu-backend-one-application-plan.md#unit-30h-the-desktops-line-that-plays)).
The method is open where it is the method the launch resolves without the
line's own word. The precision is open where its mode is the mode the launch
resolves without the line's word, which is what the window's own Play names.
Where the operator moved the box, the precision the line gives is open where
nothing compares it (the panorama alone, a mask of the first frame, a game
that names no kept frame) or the frame the game's rink mask keeps is of that
precision, eight bits as ten. Refused by name before the game is claimed:
another method (`synchronizing the cameras again: ...`), for which the
configurator can drop a game's saved camera roles and offsets and
synchronize its cameras again; and a precision that is not the kept frame's
(`making the rink mask again at another precision: ...`), for which the
configurator makes the rink mask again. Eight bits with the stitched archive
on the line are refused in the sinks' words. What a game's own settings give
is asked by the start-up's question of every line (the paragraph on eight
bits, below).
The AMD launcher reads neither key on a line that plays: it stitches at ten
bits whatever the line says and plays a line with another method as it plays
any. `amd_sides/WindowLine.py` lists the window's words, keys and variables
with what the application makes of each, a test holds that list to the
desktop's sources in the places it reads (`amd_window_line_statements_test`),
and `AmdWindowLineCases.py` plays nine of the window's lines by either
program in its role (`amd_window_line_lifecycle_test`,
`amd_window_line_one_test`, manual on a Radeon; `amd_window_line_case_test`
with a stand-in). A case's line has `--show` on a line with a preview, the
stitched preview's whole group on the stitched line, the reference's word on
every line of a game whose reference is not the baseline's, and the
scoreboard layout's variable at a directory of the case's own. It does not
have three things the window writes on a line that plays: the calibration's
owner, which the window reserves in the game's settings before every Play
and names by `--clean-expected-invalidation-id` and in the environment; the
failure analysis' binding (`HSTREAM_FAILURE_BINDING`); and a managed run's
`HM_OUTPUT_WORK_DIR`. No case pauses its launch, so the layout's directory
has to stay empty, and no launch may write a scoreboard timeline: a Play
without an archive is told to keep none, and the game reads no board. The
game of the cases has no board in use, and the application's Program archive
of the line that writes one is held, picture for picture, to its own without
the layout's variable, and compared with the launcher's of the same line; on
the RX 9060 XT the encoded pictures and the encoded sound of the three
archives are the same bytes, 1,361,018 bytes a file, though the two programs
name rates of their own. A rotation on the window's line: the window's
Stitching Calibration mode with its Rotation control moved is a launch that
only turns the saved output, and is played as the window launches it, with
the scoreboard layout's variable
([unit 30n](gpu-backend-one-application-plan.md#unit-30n-the-windows-lines-whole)).
The window writes the rotation's word in Program's mode too, where the
launch makes the turned output's rink mask; with the baseline's board that
launch comes to the selector's page behind a turn, which typed lines play
on every set of sinks where the launch is no managed run and, under a
preview beside the Program archive, in a managed run through the finalizer;
with no preview a managed run's page is refused by name (the fourth part of
the plan's unit 30d). No launch has played the window's whole line there.

Where the start-up sees the window's line calibrate (Play of a game the
window has still to calibrate, the same in Stitching Calibration mode, and
Restart Stage, which the window forces for a run in that mode alone), the
window's settings that are no calibration's are a second table beside the
calibration's closed one (`kWindowCalibrationSettings`,
`amd_sides/WindowCalibration.*`,
[unit 30i](gpu-backend-one-application-plan.md#unit-30i-the-desktops-line-that-calibrates)).
The sound's switch is open at the one value the window writes; the closed
table holds that key too, as 0 or 1 of the line's own word, which is the one
rule asked of an exported job's line. The settings
of the graph that plays are open at every value the application's own
reader takes, and are read before the game is claimed: the outputs' label,
which the parser makes a key of from the window's `--output-label=`; the
pace; the tone; the camera's and the tracking's; the detector's tiling, with
the batch's size two tiles need; the drawings; which sweater is Home's; and
the session's memory profile by each of its three words, with no device
asked. Two of the table's settings are refused by a parser of the
application whatever the launch does, behind the game's writes on a launch
that calibrates: the path of NVIDIA's compiled detector
(`pipeline.primary-gie.model-engine-file`), which the detector's parser
resolves though no AMD side uses it, and the game's name in the play
tracker's database (`telemetry-game-id`), which the parser of the play
tracker's private properties refuses with `=`, `;` or a NUL in it where the
launch records nothing and so nothing has replaced or refused the name
before. Both are asked before the claim as their parser reads them, of every
line the start-up opens for Program or for the panorama, a line that plays
too, whichever layer holds the value (`ParsersRefuse`).
Three settings a calibration is made from have a rule each. The cameras'
synchronization method is open by each of its three words where the launch
synchronizes the cameras, and is held to the method the launch resolves
without the line's word where it keeps their offsets. The stitch's precision
is open at each mode: a calibration is made at eight bits as at ten (the
application makes a calibration's stills and the frame its rink mask keeps
at the stitch's precision, where the AMD launcher calibrates at ten bits
whatever the key says), and the precision's question of every line stands
before the table's. One launch is left to the table: the stitched archive on
a launch that calibrates a game that saves no cameras yet, under `auto`.
The question of every line reads the cameras a game saves, and the sinks'
side would refuse an eight-bit panorama behind such a game's calibration:
the chapters are found in the game's directory as the configurator will
find them, and one whose header says fewer than ten bits refuses the launch
before the claim, in the sinks' side's words with the chapter's name.
Without the stitched archive on the line no chapter is opened for the
question. The AMD launcher stitches such a game at ten bits and writes the
archive. The
renderer of the maps is open as `native` and as
`hugin`. Program's line may name every key of the table, and the panorama's
the ten the window writes on both lines; a key of neither table is refused
with both tables' names. A launch that frames a saved view again
([unit 30g](gpu-backend-one-application-plan.md#unit-30g-the-view-edit)) is
one the start-up sees calibrate, and the window's table is asked of it as of
any such launch: its cameras' offsets are kept, so the method the line names
is the one the launch resolves without its word. The window's own Play of a
saved view edit carries the scoreboard layout's variable, which a launch
that frames a view again keeps since unit 30g's second part. The panorama's
own scaled window
(`--show --show-scaled=R`, which the window writes where it embeds none) is
asked on a line that calibrates what a calibration under a window is asked.
A pace the application does not read, a memory profile that is none and two
tiles over another batch size than two are refused for every line ahead of
the tables, in the words of the question of a line's forms.

The scoreboard's settings are lines of the window's table on Program's line
([unit 30n](gpu-backend-one-application-plan.md#unit-30n-the-windows-lines-whole)):
Keep timeline's word, which the window writes on a Program Play where the
box and the line's archives together are not what the game saves
(`rink.scoreboard.readings.record=false` on a Play without an archive, or
with the box off, of a game whose settings keep a timeline, as the
baseline's do, and `=true` where the box and an archive stand against a
saved `false`), and each control of the board the operator can
move: the scale, the two flips, the position, the display, the reading
layout, the rate and the generated graphic's two sides. Each is read before
the claim as the configurator's mapping of the scoreboard's settings reads
it, which runs ahead of a calibration's first write. A launch that only turns
the saved output names the window's table too, as the window's Stitching
Calibration mode with its Rotation control moved does, and so does an
exported job's line that calibrates. A launch that only turns is asked the
table's readers in a turn's words, the memory profile's and the renderer's
among them, and that the synchronization method it resolves, whichever
layer holds it, is one of the method's three words: the configurator drops
the saved rink mask, the stitched still and the scoreboard's corners of
such a launch before it reads the tone and before it gathers the game's
playlists. It is not asked the window's constant: the sound's switch on a
turn stays the closed table's, 0 or 1. Two readers read a tone before the
claim: the AMD launcher's own resolver of the outputs, asked of every
playback's line, reads the tone's two native keys in one order, the
stitcher's own over the cropper's own, as floats, and the table's reader
reads both orders, as doubles, because which key the application reads is
the stitch's precision's. A game whose file holds the stitcher's own
exposure in bounds and the cropper's own out of them passes the first and
is refused by the second, on a turn as on a line that calibrates; a ten-bit
stitch plays that game, and until unit 30n a launch that only turned it
was opened.

With those the window's first Play of a new game is played whole, in one
launch: a managed run with the DriveGPT database on, both dialogs answered,
the baseline's board, whose corners are chosen at the selector's page behind
the calibration, the scoreboard layout's variable, the calibration's owner
by its word, its variable and the game's pending state, and the failure
analysis' binding. It is played once as the baseline's window writes it,
from the recording's beginning, with Render on under the embedded windows
and no export, the page left open a minute and a half before it is
answered; and from a minute into the recording without an export, where the
run publishes the play tracker's database alone and keeps no timeline, and
with the Program archive, each with Render on and with Render off. With
Render off a window that embeds its previews keeps the render sink and
shows no channel. A window that embeds none writes the Program archive
alone, or the sink that discards alone, under a manifest, and that launch
is refused by name: no launch has played the selector's page in a managed
run without a preview. The calibration of that line is made in passes of
their own, since
the baseline's rink mask is of a selected time, whatever the start and the
pace. The pure baseline reads no board, its reading layout being the rink's
own and a game without a catalog having none, so with an export its run
would write no timeline either: that is read from the application's own
statement, which writes a timeline only for a run with readings
(`PipelineApplication::write_scoreboard_timeline`), and no launch has
played it. The launch with the Program archive is of a game whose settings
hold a reading layout: it has readings, and the application publishes their
timeline with the archive, where the AMD launcher keeps none. The window's
Play behind a saved view edit is played with the baseline's board as well:
the view is framed again in a pass, the mask made in the next, and the page
comes behind them. A view framed in the graph the launch asks for (a rink
mask of the first frame, by a typed line) asks at one page too where the
launch's settings hold no four real corners of the board, in the graph the
application keeps and in the one it makes again. Over four real corners
that launch is refused by name before the claim: the configurator hands
that graph's cropper the corners of the view the launch replaces, and the
cropper would ask nobody and draw or read the board at them. The AMD
launcher makes its alignment again for such a launch, in passes, and asks.

The Stitching Experiments dialog's first solve of a candidate whose frames a
player scan selected is a solve from a saved frame plan without its retained
frames. The start-up opens it where the plan records the wrapped scan's
clock: the stitcher then reads the plan's stills from the recordings where
the solve wants them, by `ffmpeg`, and retains them, so the dialog's next
solve of the selection is one from retained frames. What that planning
refuses (no `ffmpeg` on `PATH`, a PNG compression level outside 0 to 9,
cameras' flips that do not fit) is refused before the game is claimed, in
the stitching library's words, by the library's own function; a count that
is not the plan's is refused ahead of it, in the stitcher's sentence. A plan
that names no clock stays refused by name.

`amd_sides/WindowLine.py` has a second column for a line that calibrates,
which `amd_window_calibration_list_test` holds to the two tables. Kept
records of what a desktop gave its runner for such a launch
(`amd_cases/window_records/`, written down by `AmdWindowRecorder.py`) are
held to the list's builder word for word
(`amd_window_calibration_record_test`) and can be made again from a desktop,
which asks for no GPU (`amd_window_calibration_recorded_test`, manual; each
desktop is a launch in a session of its own that ends with the test).
`AmdWindowCalibrationCases.py` plays twenty-two of the window's lines that
calibrate by either program in its role
(`amd_window_calibration_cases_test`,
`amd_window_calibration_cases_one_test`, manual on a Radeon;
`amd_window_calibration_case_test` with a stand-in). No case's line has the
desktop's claim of the game. The failure analysis's binding, which the
window makes for every launch, is given by the cases of the window's whole
line and of its Play behind a saved view edit and by no other; a managed
run's variables are given where a case is a managed run, under the
finalizer; and every launch of a case is given an output root of the case's
own, which the window gives a managed run alone. A case's line carries the
scoreboard layout's variable at a directory of the case's own, which every
launch that is not paused has to leave empty. The six cases of the plan's
unit 30i have the scoreboard switched off; unit 30n's play the corners' page
on the window's line of a new game and behind a saved view edit. In
Stitching Calibration mode under its embedded windows the Play of a new game
is one where the application keeps the graph it calibrates in: at the
baseline's settings the window's line starts at the recording's beginning
and is not paced. The window gives that launch the scoreboard layout's
variable and, as shipped, both dialogs. Three cases play the window's lines
from the recording's beginning (the plan's unit 30m, second part):
`kept_stitched` plays that mode of a new game with both dialogs answered,
pauses the process while the graph calibrates and again while it plays, each
time as the desktop does, and holds where each program prepares the first
pause and what each pause keeps for the layout's editor; `kept_restart`
plays the mode without a pause and Restart Stage there; and `kept_program`
plays Program's line of a new game whose rink mask is of the first frame by
the game's own settings, under its preview with the ice mask's review,
paused the same way. Their games have the scoreboard switched off and hold
no corners. A fourth, `kept_restart_corners`, plays Restart Stage there of a
game that has played and whose scoreboard's corners were chosen (the plan's
unit 30d, fourth part): the window's planner, the window and its cleanup each
write those corners null before the forced line is launched, so the line
resolves none; the case holds that the cleanup leaves none, that the line is
not refused, and that its one pause, in the playback, keeps the stitcher's
sentence for an output without corners and no picture.
The AMD launcher calibrates each line in passes and plays it.
The application still refuses four Plays of the mode by name. With an export
on, which in this mode is the stitched archive beside the window in a
managed run, the stitched playback's own question refuses the line from its
words, on every graph. On a kept graph: under the panorama's scaled window,
which the desktop writes where it embeds no window; at another rotation
than the game's record; and Restart Stage of a game whose scoreboard's
corners were chosen.
The mode's first case under the windows plays from behind the recording's
beginning, where the application makes the graph again. A smoke of the
Stitching Experiments dialog does not pass with ALSA's bare null device as
the default: a paced preview presents nothing there, in either program. With
the null device behind a wrapper that offers linear PCM, which the cases
use and which keeps no time either, both present; the repository says of
the bare device that GStreamer's ALSA sink does not finish probing it
(`scripts/sessions/silent-sound.conf`).

The one application plays a stitch at eight bits ([unit
30k](gpu-backend-one-application-plan.md#unit-30k-eight-bits)). Its
configurator, as on NVIDIA, takes the precision from the stitcher's key
(`pipeline.hmstitcher.properties.high-bit-depth`, the desktop's ten-bit box)
and, where that says `auto`, from the cameras' own depth: a game of eight-bit
cameras under the baseline's `auto`, a game saved with the box off and a line
that says `0` are stitched at eight bits, with the tone in the cropper
instead of the stitcher on Program's line and with none on a stitched
playback. The AMD launcher stitches at ten bits whatever a game or a line
says and reads neither key, so on such a game the two programs make different
pictures; the pairs, their times and the last record's count of pairs are the
same. Before the game is claimed the start-up asks the precision of every
line (`amd_sides/StitchPrecision.*`). A launch at eight bits with the
stitched archive on its line is refused in the sinks' side's words: that
archive is ten-bit HEVC of the stitcher's ten-bit panorama. And where the
game's rink mask is of a selected time, the game keeps the stitched frame the
mask was made from, in the format of the stitch that made it; the
configurator makes the mask again, in passes of their own, for a kept frame
of another precision than the launch's, and that pass replaces the kept frame
and the mask's files. A game the launcher calibrated keeps a ten-bit frame
whatever its cameras, so the first Program launch of the one application on a
game of eight-bit cameras with such a mask makes the mask again. The start-up
sees that launch make its mask, and it goes the way of a launch that does:
into the sink that discards, into archives and under a preview it is played,
and a line that names what a calibrating line may not is refused by name. A
player scan makes no mask and is not asked the kept frame. The kept frame's
format is read from its manifest, held to the name the game's record gives
the frame and to the limits the launch's settings give a kept frame
(`stitching.rink_mask_input`), and no byte of the frame is read
(`amd_sides/KeptFrameFormat.*`); a frame over those limits is refused by
name, because the configurator would not load it and would make the mask
again under the same limits. A mode of the precision that names no mode is
refused in the configurator's sentence, which the configurator would say once
the game is claimed. The sources' side reads the stitcher's precision as
well, from the switch the configurator writes over its own key as 1 or 0,
under each spelling of the stitcher's typed property, which has four: the
stitcher's bin finds a property as GLib does, with `_` for `-` at each place.
So that the start-up and that side read one precision, a launch whose
settings, in a layer under its own options and overlay, name the switch any
other way (another spelling of that property than the configurator's
`high-bit-depth`, or `high-bit-depth` or `high_bit_depth` among the
stitcher's private properties) is refused by name before the game is claimed,
on every line. The AMD launcher reads none of those names and plays such a
game at its ten bits. `AmdEightBitCases.py` plays a game that resolves to
eight bits by either program in its role (`amd_eight_bit_lifecycle_test`,
`amd_eight_bit_one_test`, and with `--cameras` for a game of eight-bit
cameras `amd_eight_bit_cameras_lifecycle_test`,
`amd_eight_bit_cameras_one_test`, manual on a Radeon;
`amd_eight_bit_case_test` with a stand-in).

The run's two records are the playback's. The launcher says them of the
playback that follows a calibration and never of the calibration, and the
application makes four kinds of graph (`amd_sides/CalibrationRecord.h`). One
that calibrates nothing, and is no player scan's, says every picture and its
end, as before. One that prepares a calibration and is retired for it says
nothing: a pass of a mask of a selected time, a graph the application makes
again once its calibration is complete, and the graph of a launch that only
retains a frame plan's frames. A [player
scan's](#the-player-scan-in-the-one-application) says neither record and
counts, with the pictures at its sink, the pictures its gate took out at the
detector. And one that calibrates and is kept, which the
application does where the playback is not paced and both its start and the
calibration's reference are the recording's beginning, says the playback's
records from the stitcher's first output on. While a stitcher calibrates it
takes batches and hands none on, so in such a graph the source counts the
batches an output shows will not come with the pictures that have come out
(`amd_sides/CalibrationPairs.h`); for a graph that plays the count is the
pictures and, from the first epoch that carried an authorization, the
batches a turn makes its stitcher pass over. A graph that prepares a
calibration takes no seek, a kept
one from its first picture on and a scan's none, and an archive or a render
sink on a scan's graph is refused by the sinks' side.

##### Outputs on a graph that calibrates

From [unit
30b](gpu-backend-one-application-plan.md#unit-30b-outputs-on-a-graph-a-calibration-retires)
on a launch that calibrates in the graph it asks for may have Program's
archives, Program's preview and, on the panorama's line, the stitched
monitor, and Program's line may be a managed run's. The application retires
that graph once the calibration is complete and makes it again on the same
context, with the same archive paths and the same windows. `OutputsOf`
(`amd_sides/CalibrationRecord.h`) says of a graph's record what its outputs
are, and the sinks' side and the preview's side both read it.

In the graph that is retired every output is closed. Each branch drops its
pictures and counts them. No file's place is taken and no archive's record
is said, no window and no sound device is opened, nothing of the game is
read for an output (neither a rink map nor the Rink layer's mask), and no
sink waits for a picture when the pipeline changes its state. Every channel
of the desktop is published and shows nothing, where on NVIDIA Program's and
a camera's channel can show that graph.

The graph that replaces it writes and shows. Its archives hold a picture for
each pair the run says. Its selected channel says its first picture once,
under the request the desktop's selection stands at: the application arms
that selection once, at the first graph's channel, so the channel that takes
its place owes the answer. Its Rink layer reads the mask of the stitched
output the game has saved by then. On the RX 9060 XT the retired graph of
such a launch reached PAUSED in 10 to 11 ms, and the second graph wrote
Program's archive and the stitched archive, the second from the ten-bit
stitch, with the run's 15 pictures each. The calibration's cases
`restart_outputs`, `completed_outputs` and `monitor` play such lines
(`AmdCalibrationCases.py`).

Where the application keeps the graph instead, the launch's outputs are that
graph's own: they open at its first picture, behind its calibration, under a
manifest as without one. The application keeps a graph that calibrates where
all of this holds:

- the calibration is made in the graph the line asks for: a new game, a rink
  mask of the first frame that is owed
  (`stitching.rink_mask_frame_time: auto`), a forced line whose mask is
  automatic or that makes none, a completion a desktop asks for. A mask of a
  selected time, the baseline's, is made in passes and is not this;
- the launch is not paced: no `--render-realtime`, and `playback.realtime`
  false, the baseline's;
- it plays from the recording's beginning: `--start-time` at nought, or none
  with `playback.start_seconds` at nought, the baseline's;
- the calibration's reference is the beginning. The reference is the
  line's `--stitch-frame-time`; else the launch's own option; else the one
  the saved calibration's claim is bound to, which the application's
  configurator writes over the settings when it loads the game; else the
  settings'. A calibration that is pending under its claim is resumed at
  that reference too, whatever a layer below the game names.

A kept graph is made before its calibration. Where the alignment stands (a
rink mask of the first frame that is owed, a completion a desktop asks for)
its stitcher starts with the game's saved maps, has its canvas there and says
its caps once. Where the launch makes the alignment, the stitcher says its
caps twice, with the cameras' size where it starts and with the canvas's
when its first output is sized, and the batch demux makes nothing of the
second (`gstnvstreamdemux.cpp`: a caps event at the sink pad replaces the
caps it keeps, and `set_src_pad_caps` returns at once for video; a source
pad's caps are made at the mux's `update-caps` event, once a stream). The
launcher's output holds a surface to the caps its branch was last given
(`program/VaProgramBridge`: `Program surface disagrees with its negotiated
caps`), so behind a batch demux the stitched monitor and the stitched
archive would end such a launch at their first picture, with status 13,
behind the calibration it made.

The sides hand the second caps on. `amd_sides/LaterCaps` is a probe for
events at a batch demux's sink pad: where a caps event names another size
than a source pad's caps, it pushes on that pad the pad's own caps at the
event's size, on the thread that brings the event and ahead of the first
picture of that size. Its function is called for no picture. It stands in a
graph that calibrates and is kept, and in no other: at the application's
demux of a stage whose stream is the panorama, behind which the stitched
monitor stands, and at the demux of Stitched's preview channel. The stitched
archive's branch is the launcher's element with a batch demux of its own
inside: the sinks' side hands that element one caps event, the last of the
ones that came before its first panorama. On Program's line the
application's own demux stands behind the cropper, whose caps are Program's
from the graph's start. `amd_later_caps_test` holds what the batch demux
makes of a later caps event by itself, with events alone: nothing.

Stitched's channel stands behind the play tracker, and there the stitcher's
second size does not come by itself. The play tracker's source caps keep the
size of its first negotiation: an element of the shared video plugin whose
output size nothing names takes it from its input once and keeps it, unless
its algorithm sizes its output while it runs, as the stitcher's and the
cropper's do and the play tracker's does not (`gstvideoprep.cpp`,
`gst_videoprep_fixate_caps`). Behind a stitcher that sizes its canvas after
it started they name the cameras' size for pictures of the canvas's. Nothing
of that element is changed here. Stitched's channel asks the stitcher: each
caps event at its entry is given the size the stitcher's own source caps
name, before the channel's opener and its demux see it
(`PreviewChannelParts::picture_size`). It asks in every graph; where the
stitcher starts with the game's maps the two sizes agree, and the event
passes as it came. The picture that opens the channel's output asks once
more, so that the channel does not count on a second caps event: one comes
today because the play tracker's second source caps are another text than
its first (without `interlace-mode` and `block-linear`), though they name
the same size. Where the entry keeps another size than the stitcher names,
the entry is sent its own caps at the stitcher's size, ahead of that
picture. Nothing else behind the play tracker takes a size from
its caps on AMD: the cropper's converter passes a picture through on caps
that are equal on its two sides, and the stitched archive's copy is taken at
the stitcher's bin, before the play tracker.

The Rink layer of a kept graph asks for no mask where the graph is built.
What the game's saved settings name there is no output, or, for a
calibrated game whose rink mask the launch makes again, the output whose
mask is about to be replaced. The layer reads the mask of the output the
first frame of the graph's stitcher names, where the channel's output opens.

Under a preview alone, which is the stitched monitor on the panorama's line
and Program's preview on Program's, a kept graph is also paused with the
scoreboard layout's variable, asked its operator's prompts, and frames a
saved view again. With the variable the application asks each pipeline that
plays to wait before it acknowledges a pause of the process. A kept graph
plays before its first picture, because no sink of its sinks' bin waits for
one, so the pause is taken while the stitcher's worker still
calibrates; the pause then keeps a description alone for the layout's
editor, which says that there is no frame yet ("Waiting for a current
scoreboard frame."). Between the owner's first frames and the shown
channel's first drawn picture a pause would keep a third description, "The
displayed scoreboard frame is unavailable. Resume playback and try again.";
no case met it. In the playback, what a pause keeps goes by the corners the
picture's owner holds. On the panorama's line the owner is the stitcher's,
which holds its corners with the name of the output they were chosen on:
behind a calibration that made another output it says that the current
output has no corners. On Program's line the owner is the cropper's, which
holds what the cropper was handed where the graph was made: over a game
whose settings hold no corners it says that there are none; over four real
corners it keeps the picture inside them, whatever output they were chosen
on, which is why a graph that replaces its output is refused them (below).
A kept graph whose calibration keeps its output and the corners chosen on
it, a rink mask alone of the first frame, keeps the stitched picture inside
them. A prompt
is answered while the selected channel has no picture: its first picture
comes behind the last prompt, at the size of the canvas the answers gave.

A launch that turns the saved output is not among them. What was played
under a preview calibrates at the rotation its game has, a new game's at
nought. A launch the start-up sees turn (another rotation than the game's
record of the rotation its mask was made for, or than its saved output's; a
game without a record at any rotation but nought) and that does so in a
graph the application keeps stays refused under a preview for two of the
three, each in a sentence of its own: the layout's variable ("... on a
launch that turns the saved output in a graph the application keeps, under a
preview: no launch has paused such a graph"), and a prompt ("calibrating
with a prompt on a launch that turns the saved output in a graph the
application keeps, under a preview: GAME would be calibrated in the launch's
own graph (WHY) and asked its operator's answer there; no launch has played
one"). That is Program's line, or the panorama's with its mask, at another
rotation where the mask is of the first frame; the panorama alone at another
rotation with a completion asked; a forced line at another rotation; and the
first calibration of a game at a rotation. The prompt's question is asked
ahead of the variable's. The desktop sets the variable on every native
launch and, as it ships, the leveling's and the crop's variables on a line
that solves: its Restart Stage with the Rotation control moved and its
first calibration of a game with the control away from nought are told the
prompt's sentence, and the variable's answers a turn that is asked no
prompt (a mask of the first frame made again with the ice mask's review
off, the panorama alone with a completion asked, or the two dialogs off).
Under the panorama's own scaled window a prompted launch that turns is told
the turn's prompt sentence too, ahead of the window's. A view framed again
on a launch that turns is refused before either. Where the graph is made
again, where the mask is made in passes, into the sink that discards, and
with neither the variable nor a prompt, a turn goes on as before.

Four real corners of the output a launch replaces are not among them
either. The scoreboard's corners are chosen on one stitched output, and the
shared configurator writes the corners a launch's settings resolve into the
cropper's section of every graph it configures, whatever the board's switch
and whatever output the game names; the stitcher is given them from there
where a reading layout is in use. A graph that makes a new output keeps what
it was handed where it was made. Behind a view framed again in the graph
the launch asks for, kept or made again, those are the corners of the view
the launch replaces. With the board drawn or read the launch is refused by
the sentence of a view framed in the launch's own graph ("A view edit in
the one application"). With the board off two readers still take them, and
each is refused by name before the game is claimed. On Program's line under
the scoreboard layout's variable the cropper keeps, at a pause, the picture
inside them: one launch showed it, a view framed again in a kept graph
under Program's preview whose pause kept a picture of the replaced view's
corners, 201 by 101, on the view it had framed ("the picture a paused run
keeps for the scoreboard's layout behind a view framed again in the
launch's own graph: ..."). On either line, with a reading layout in use and
a stitch that is ten-bit or of a depth not known before the claim, the
stitcher would leave their region untoned on the new view ("leaving the
corners of the view a launch replaces untoned on the view it frames: ...");
that one is read, not played. With the variable alone on the panorama's
line the launch goes on: the stitcher is given no corners there, and its
own picture for the layout's editor holds its corners with their output's
name. Framed in passes of their own, and with neither the variable nor a
layout, a view over four real corners goes on as before. Both refusals
close launches that were open where the graph is made again and into the
sink that discards. Behind a new alignment in a kept graph under a preview
the layout's variable and a prompt are opened only where the launch
resolves no four real corners (a new game, corners nobody chose, the four
zeros); over four they stay refused, each in a sentence of its own ("... on
a launch that makes its alignment in a graph the application keeps, under a
preview, where the launch's settings hold four real corners of its
scoreboard: ..."), because the graph may be handed corners of the output
the launch replaces and no launch has played one. A rink mask made alone
keeps its output and its corners, and is played. One reader says whether a
launch resolves four real corners (`ResolvesRealCorners`): by the corners'
own place in the launch's layers, whatever the board's use and whatever
else of the board resolves.

Nine things of a kept graph stay refused by name before the game is
claimed, because no launch has played them: the turn's two, the same two
of a new alignment over four real corners, and five more. Under
an archive or a preview:
the scoreboard's page
([a scoreboard in the one application](#a-scoreboard-in-the-one-application)).
With an archive on the line, alone or beside a preview, or under a preview
in a managed run: the scoreboard layout's variable, which no launch has
paused such a graph with; a view framed again
("framing a saved alignment again in a graph the application keeps, with an
archive on it or in a managed run: GAME would be framed again (WHY) in the
launch's own graph, which then goes on playing with its outputs"); and a
calibration that is asked a prompt ("calibrating with a prompt in a graph
the application keeps, with an archive on it or in a managed run: GAME would
be calibrated in the launch's own graph (WHY) and asked its operator's
answer there, and the graph then goes on playing with its outputs"). Both of
the last two are played under outputs where the graph that calibrated is
made again and where the calibration is made in passes ("A view edit in the
one application"), and on a kept graph into the sink that discards and
under a preview alone. And the panorama's own window, scaled (`--show-scaled`):
"the panorama's own window, scaled (--show-scaled), on a launch that
calibrates in a graph the application keeps: GAME would be calibrated in the
launch's own graph, with the scaled window on it". The launches of that
window play a game that needs nothing made
([the line's remaining forms](#the-lines-remaining-forms-in-the-one-application)),
and the launches of a kept graph's monitor name no ratio.

The three that name an archive or a managed run are met on Program's line
alone. The desktop reaches an archive on a kept graph only through a managed
run, which its Play with an export on, or with the DriveGPT database, is,
and only of a game that calibrates in the graph Program's line asks for: one
whose rink mask is of the first frame, as the shipped settings do not make
it, or one of which the window asks a completion because the game's settings
do not hold the window's record of a complete calibration. Outside a managed
run an archive on that line is a line typed by hand. On the panorama's line
an archive beside the window and a managed run under the monitor are refused
ahead of the three by the stitched playback's own question
([a stitched playback under a window](#stitched-playback-under-a-window-in-the-one-application)),
and the stitched-only job that calibrates in the graph it asks for by the
job's name.

The same line at the source's pace, from a later start or with another
reference is made again and plays. A game that only the configurator finds
stale is not seen by the start-up: on a graph the application keeps, its
outputs open behind the calibration. One more launch comes there so: where a
layer below the line sets the stitcher's own `calibrate-field-mask` to 0 and
a mask of a selected time is owed, the start-up sees passes and the
application calibrates in the line's graph, which it keeps where the launch
is unpaced and from the recording's beginning.

What differs from the launcher's calibration of the same line, and is kept:

- The pairs of a launch whose graph the application keeps. The launcher
  calibrates every line in passes of its own, from any start and at any
  pace, and then plays the line: its records count the pairs of the line's
  limit, and its archives hold them. The application's kept graph is not
  bounded by a count of pairs (`PipelineApplication::bound_playback_frames`):
  the pairs that are in the graph when a picture of the limit has come out
  follow it, the records count them and every archive holds them. Its
  records begin with the last pair its stitcher took for the calibration.
- An interrupt inside a calibration that is made in the launch's own graph
  (a mask of the first frame, no mask). The launcher, which makes that
  calibration in passes too, ends with the signal's status and says
  `hstream-cli: CANCELLED: Stitching calibration cancelled`. The application
  ends with status 0 and says `App run successful`: its one stage ends as a
  run that was stopped, and its status 1 for an interrupted calibration is
  that of a rink mask's preparation pass, which such a line has none of
  (the shared `PipelineApp.cpp`, read; no NVIDIA launch was made for it).
  With archives on the line the application leaves each archive's lock file,
  empty, and no archive's file; the launcher leaves nothing. Either program
  calibrates and plays the same line when it is launched again. In a
  managed run the application writes the run's manifest as failed after an
  interrupt, and the finalizer publishes nothing (read, not played).
- A recording's replay over a game that is still to be calibrated: both
  refuse and make nothing of a calibration. The launcher says `Historical
  telemetry requires its original completed calibration` once it holds the
  game and before it reserves a calibration, with status 1, and a new game
  keeps its claim's lock files and the rink journal. The application's
  start-up says the application's own sentence before the claim, with
  status 78, and changes nothing of the game.
- A camera framed by the rink map on a launch that makes the alignment is
  refused by the application before the claim. The launcher's own runner
  takes no framed camera; on its shared graph it calibrates the game and
  then ends at the map's load (`Rink-aware framing cannot start: ...`),
  which leaves a new alignment under the old map (read from its code; no
  launch).
- The application says `calibration complete` and then `playback-restart
  complete`, as on NVIDIA; the launcher says `playback-restart started`
  between the two. No reader waits for it.
- The launcher reserves an owner for every calibration and saves its state
  (`hstream_ui.stitching_calibration`). The application saves none for a
  solve whose line names no owner and whose reference is the recording's
  beginning: such a game's calibration is its files. The launcher takes a
  game the application calibrated so for uncalibrated and calibrates it
  again; the application plays the launcher's.
- A stale game, one with a file of its alignment newer than what was made
  from it, is refused by the launcher with the game as it was (`Program
  requires compatible saved stitching artifacts`, status 1). The application
  calibrates it and plays.
- A game marked pending from the mask's stage whose mask's file is still
  there: the launcher goes by the saved state and makes the mask again; the
  application goes by the files, plays the mask it finds and leaves the
  saved state as it was marked. With the file gone both make the mask.
- A line's reference (`--stitch-frame-time`) that is another time than a
  complete calibration's: the launcher refuses the line with the game as it
  was; the application solves again at that reference, as on NVIDIA, where
  the reference lies inside the recording and the count the configurator
  saves for it is the launch's.
- A line whose matcher, filter or selection's method is not the saved
  calibration's own: the launcher plays and the choice does nothing; the
  application refuses the line before the claim. For the method that is
  read from the launcher's code, with no launch: its loader chooses its
  stage by the saved inputs, the saved state, the canvas width and the mask
  and reads no method (`program/ProgramLaunchConfig.cpp`). That includes a
  game calibrated before the method was recorded, on a line that names
  none.
- A game that saves a frame plan or an edited match set of which one of the
  stitcher's preconditions fails: the launcher's stitcher ends the launch
  once the game is claimed and written; the application refuses the line
  before the claim. No case plays one on a Radeon.
- A line whose reference is another time than a complete calibration's,
  with another canvas width than the saved maps': the launcher takes the
  calibration's way in for the canvas and calibrates again at the line's
  reference; the application refuses the line before the claim.
- The stitched stage on a game whose calibration is complete and whose rink
  mask was left out, as the Stitching Experiments dialog previews a
  candidate: the launcher writes `rink_mask_status: omitted` at the solve,
  takes the calibration's way in at the preview, makes nothing, says
  `calibration complete` and its restart, and writes the game's settings;
  the application leaves the mask's status as the candidate had it, plays
  the saved calibration, says no record and writes nothing.
- A game the program calibrated itself that has lost every mapping file: the
  launcher's game has an owner and is calibrated again under a new one; the
  application's has none and is refused before the claim.
- A line whose options name a sink's or a source's switch, or the timed
  remake: the launcher plays it by its `--enable-sinks` and does not read the
  timer; the application refuses it before the claim.
- A calibration stopped by an interrupt ends with status 130 in the launcher
  and with status 1 in the application.
- After `--force-reconfigure` the launcher's game has a new owner; the
  application's has none where the game had none.
- A first-frame mask from the recording's beginning: the launcher makes it in
  passes and then plays, from the recording's first pair, the pairs its
  limit allows; the application calibrates in the graph it keeps and says
  its pairs from the stitcher's first output on, which is the last pair the
  calibration took, the fourth with the shipped count, and says more of
  them than the limit's.
- A completion a desktop asks for of a calibration that is complete: the
  launcher has no stage and plays; in the application the stitcher finds the
  mask, says that stage complete, and the pipeline is made again.
- A game edited while its playback restarts: the launcher refuses each of
  three edits by name (`Camera sources changed during calibration`, `Rink
  mask changed before playback could restart`). The application takes no
  fingerprint across its restart: its playback reads the game again and
  plays the mask it finds, an edited picture or an edited selection alike.
  The camera's edit stays the launcher's alone.
- A calibration that is resumed or completed under a claim bound to one
  reference, where the settings below the game resolve another and the line
  names none: the application takes the claim's reference, which its
  configurator writes over the settings when it loads the game, and goes on,
  as on NVIDIA. The launcher takes the reference its own layers resolve and
  refuses where it reserves the calibration, once it holds the game
  (`Calibration reference time changed for the current generation`,
  `program/ProgramCalibrationGeneration.cpp`; read from its code, no
  launch).
- A game whose own `stitching.stitch_frame_time` is another time than the
  one its claim is bound to: the application refuses every launch of it
  before the claim (`Stitch-frame time differs from the reserved calibration
  reference`, the library's sentence, which its configurator's load of the
  game says behind the claim). The launcher loads no game that way: a line
  that plays a complete calibration plays it, and a line that reserves a
  calibration is refused there by the launcher's sentence above (read from
  its code, no launch).

**The prompts of a calibration.** A calibration can stop for its operator
three times: for the rink's leveling, for the crop, and for the review of
the ice mask, which is painted. The stitching library asks each where one
variable of the launch's environment is exactly 1
(`HSTREAM_RINK_LEVELING_FLOW`, `HSTREAM_PROJECTION_CROP_FLOW`,
`HSTREAM_RINK_MASK_PAINT_FLOW`), says a record that names a directory
(`HSTREAM_RINK_LEVELING status=ready directory-hex=...`, and the same for
`HSTREAM_PROJECTION_CROP` and `HSTREAM_RINK_MASK_PAINT`), and waits there,
with no deadline, for the answer's file: `.rink-leveling-response` (`skip`,
or `use YAW PITCH ROLL`), `.projection-crop-response` (`use AUTO LEFT RIGHT
TOP BOTTOM`), `.rink-mask-paint-response` (`keep`, or strokes). A desktop
shows a dialog for each record and writes the file. All of it is the shared
stitcher's work on its worker, inside a calibration phase, so the one
application plays a calibration under its prompts with no side of its own:
the source's one wait against a clock stands while the operator is asked. A
prompt held for 35 seconds in the alignment's pass and again in the mask's
pass, each longer than `runtime.amd.operation_timeout_ms`, is answered and
the launch goes on to its end. A prompt under outputs is played too, since
the second part of the plan's unit 30g: a calibration that is asked a prompt
in the graph its launch asks for, with an archive, a preview or the stitched
monitor on the line, and one in a managed run ("A view edit in the one
application", below). The prompt is asked in the graph that calibrates,
whose outputs are closed where the application retires it, and is answered
through its file as without them.

What the application's start-up decides before it claims the game is the
owner (`amd_sides/PromptLaunch.h`). The library answers a leveling and a
crop only for a calibration that has one, and ends a solve without where
the prompt would be asked (behind the matching, before the optimizer), after
the game is written. So a launch that would calibrate under
one of the three variables is opened where the configurator will give its
stitcher an owner: the one its line names, a pending or a complete
calibration's own, a new one for a forced line of a game that had one, for a
line's reference that is another time, or for a first capture at a reference
that is not the recording's beginning. Where it has none the launch is
refused by name (`calibrating with a prompt and no owner: ...`), whichever
variable asks; that is final. A launch that is asked its leveling or its
crop is also asked for Hugin's `nona` and `enblend` (`calibrating with a
prompt without Hugin's tools: ...`): an answer can ask for the crop by the
content, which those two render whatever renderer the settings name. So is
a launch that is asked the ice before a crop by the content; and every solve
whose framing crops by the content is asked for the two with no prompt at
all (`calibrating without Hugin's tools: ...`). A line that plays is asked
nothing, whatever the variables say, because no calibration runs; with the
baseline's switches a desktop's main window sets the crop's variable on
every line it launches where the mapping is Hugin's, a view edit's line
without its review apart.

Where the two programs answer a prompted launch differently:

- A calibration that has no owner, a new game by a plain line among them:
  the launcher reserves an owner for every calibration and plays it under
  its prompts; the application refuses it before the claim.
- A saved rink mask that is not marked reviewed
  (`rink.mask_frame.manually_reviewed`), under the review's variable: the
  launcher reviews the saved mask before it plays Program, with no stage of
  a calibration; the application's configurator finds that mask not
  configured and the mask is made again under the review, as on NVIDIA. On
  the Radeon 780M the launcher's launch took 8.5 s and the application's
  17.1 s, each for a quarter of a second of Program.
- An interrupt inside a prompt ends the launcher with status 130 and the
  application with status 1; neither leaves a claim, the prompt's directory
  or a half-written calibration: the alignment's files are all there or none
  is, and an interrupt in the mask's review leaves the alignment published
  with its mask still to make.
- A termination inside a prompt: the launcher ends with status 143 and
  leaves nothing. The application has no handler for it in a playing stage,
  as told above: it dies by the signal with the game claimed, the prompt's
  directory and the review's link where they stood, and, inside a solve,
  the solve's own stills (the stitching library's scratch directory of a
  solve: both cameras' stills, about 167 MB a directory, one for each
  termination inside a solve), which nothing removes afterwards: the
  library's guard does not run in a process that dies by the signal. A later
  launch of that game is refused (`Game is owned by pipeline ...; wait for
  confirmed completion or cancellation cleanup`, status 9) and writes
  nothing, until an operator has reviewed the claim and released it
  (`docs/ownership-recovery.md`). The files of the alignment are all there
  or none is, for both programs.
- A line's reference that is another time than a complete calibration's,
  under the variables: the launcher refuses the line; the application
  solves again at that reference and asks its prompts under the owner its
  configurator publishes.
- A game the start-up reads as complete and only the configurator finds
  stale, under the crop's variable: the launcher refuses it in Program
  (`Program requires compatible saved stitching artifacts`, status 1), the
  calibration as it was. The application calibrates it behind the claim,
  under the saved calibration's owner where it has one. A game the
  application calibrated itself has no owner: its solve ends at `Interactive
  cropping requires a reserved calibration generation` with status 13, and
  the game is left with its maps, without its rink mask and without the name
  of its stitched output. The start-up then sees a game that would be
  calibrated: the next launch under the variable is refused before the
  claim, and one without it calibrates the game and plays it. A desktop's
  operator does not come to that end. The main window plans every Play
  (`HStreamWindow::prepareStitchingCalibrationRun`): it reserves a new owner
  in the game's settings before it starts the process and names it on the
  line, by `--clean-expected-invalidation-id` and in the environment, and it
  publishes a calibration as pending under that owner for every game whose
  settings do not hold the window's own record of a complete calibration,
  which a game the application calibrated itself does not hold. So the
  window's first Play of such a game, and its next after a solve that
  failed, is a calibration under an owner. The ownerless end is a command
  line's, with the variable set by hand. The start-up cannot see such a game
  before; the hole is the stale game's, a shared line's matter, and is named
  here, not closed.
- A tool an answer can call for, `nona` or `enblend`, that is missing: the
  launcher looks for no tool before its solve (read from its code; no launch
  was made with one missing) and starts, and its solve fails where the two
  are needed: for a crop by the content, the operator's or the settings',
  for a geometry the in-process renderer declines or fails to render, and
  on every render where the settings name Hugin's renderer. The application
  refuses the launch before the claim (held without a device).

`AmdPromptCases.py` plays the prompts' cases against either program by its
role, over the calibration's cases below: an operator of the case's own
answers each prompt through its file, with no display.
`amd_prompt_cases_test` runs it against the launcher and
`amd_prompt_cases_one_test` against `hstream-cli-one` (both manual, on a
Radeon, with the calibration's cases' environment; the case of a game edited
while its playback restarts holds the game's settings with a write lease,
which a network file system does not give). `amd_prompt_case_test` holds the
cases to a stand-in and needs no device; it plays that case where its
scratch gives such a lease, and says in a line that it does not where the
scratch gives none. `amd_prompt_launch_test` holds `PromptLaunch.*` on plain
inputs.

`AmdCalibrationCases.py` plays the calibration's cases against either
program by its role, each on a game of its own that holds the two cameras
and nothing else, with what each program answers where the two differ:
`amd_calibration_cases_test` runs it against the launcher and
`amd_calibration_cases_one_test` against `hstream-cli-one`, both manual, on
a Radeon. They need a game's two cameras (`HM_GAME_DIR`,
`HSTREAM_AMD_TEST_GAME_ID`, `HSTREAM_AMD_TEST_START_SECONDS`), Hugin's tools
and a directory MIOpen can write, and take a model cache to keep between
runs in `HSTREAM_AMD_TEST_MODEL_CACHE`. Five of the cases are unit 30e's: a
new game solved with a matcher that runs a model, read from the account's
model store; a forced line and a line of another reference with another
choice and canvas width; the dialog's two lines on a candidate made as the
dialog leaves one, with the seam blend the dialog names on every line; and a
solve from manual control points, whose edited match set
`amd_edited_match_set` makes without the desktop, as the match editor's Save
publishes one. `amd_calibration_case_test` holds
the cases to a stand-in and needs no device, and
`amd_calibration_passes_graph_test` runs a calibration's passes behind the
source element on a Radeon, each stopped first as the application stops a
graph that calibrates (manual). `amd_calibration_launch_test`,
`amd_calibration_record_test` and `amd_calibration_pairs_test` hold the
three new sources without a device.

**A view edit in the one application.** The one application frames the saved
alignment of a calibrated game again (the projection, the maps, the seam and
the panorama made again; the alignment and its control points kept), into
the sink that discards, into archives, under a preview, on the panorama's
line under the stitched monitor and in a managed run. It plays a saved
request to do so (`hstream_ui.stitching_calibration.reframe`, which a
desktop saves and plays by a line that names its owner), and the request its
own configurator stages for a launch on a calibration that is complete; the
review of a view is asked under the leveling's and the crop's prompts. No
side takes part: the stitcher's worker frames again before it loads a map,
and a mask of a selected time is then made in a pass of its own.

The two programs ask two questions of such a launch. The AMD launcher asks
whether the saved maps fit the launch's limits, and where they do not it
makes the alignment again from its input, under a new owner. The
application's configurator, as on NVIDIA, compares the launch with the
layers below its line (the baseline, the account, the game's own file): a
choice of the solve that is not theirs stages nothing; else a view that is
not theirs, or a record of the saved maps that names other limits than the
launch's, number by number, is framed again. The start-up reads that before
the claim (`amd_sides/ViewEditLaunch.h`). So a line that names the width the
maps were made at, where no layer below it names one, is played by the
launcher and framed again once by the application, which writes the view
into the game's settings and plays the same line from then on; another width
by the line is a solve from the input by the launcher and a view edit by the
application, which keeps the alignment; and a line that names no width over
maps a limit narrowed is a solve at the whole canvas by the launcher and a
view edit to the whole canvas by the application.

Refused by name before the claim: a request that does not read, whose owner
is not the launch's, on a line of another reference or on one that names
another canvas width than the request asks for, whose settings the stitching
library would not frame (another mapping than Hugin's, no optimizer, a
canvas that is not the automatic one, under a review too), whose alignment's
files are not there or one of whose tools is missing; a calibration pending
from the stage `canvas` with no request; a view edit of a game whose canvas
record names a frame plan the game's settings do not hold as the record
names it, or whose retained pictures the game does not keep (an alignment
solved from a plan is framed again from the plan's kept bundle alone); a
view edit under a value the stitching library does not know for one of its
four switches (`HM_STITCH_ARTIFACT_FORMAT`,
`HM_STITCH_VALIDATE_STAGED_FILES`, `HM_STITCH_HANDOFF`,
`HM_STITCH_VERIFY_HANDOFF`), which a reframe refuses where it begins as a
solve does; a view edit on a launch that turns the saved output, which the
AMD launcher plays (it leaves a pending view edit to its passes, whose
commit drops the saved output; the application's configurator would do the
same, and no launch of the application has framed a view at another rotation
than its saved output's); a view edit of a game whose camera is framed by
the rink map, whose reviewed map is of the view the launch replaces (the
launcher frames the view again and then ends at its load of the map); and a
launch of Program that would find no corners for its scoreboard once the
view is framed again and has nobody to ask, prompts disabled or a detached
run: a view framed again retires the corners as a new alignment does, and
of the three answers a first picture without corners has, the selector's
page is played behind a view edit
([unit 30n](gpu-backend-one-application-plan.md#unit-30n-the-windows-lines-whole)),
and the other two are not. Where the view is framed in the graph the launch
asks for and the launch's settings hold four real corners of its board, the
launch is refused by name as well: that graph's cropper is handed those
corners, which are of the view the launch replaces, and would ask nobody. A
board in use at corners the launch's overlay
names is refused in a sentence of its own, for good: the view framed again
retires the game's own corners and leaves the line's, which nothing holds to
the stitched output the launch makes. A forced line of a game with a request
is a forced solve by both programs: the configurator cancels the request. A
stop inside a reframe ends the application with status 1 (the launcher 130)
and a failing tool with 13 (the launcher 1); both leave the original
generation and the request, and the same line then completes it: a desktop's
line by the request's owner, and the line whose width the configurator
staged the request from, which names the width the request asks for.

A desktop's Play of Program behind an edit of the view draws or reads a
scoreboard at the baseline's settings, and asks for its corners behind the
view framed again. That page is played
([unit 30n](gpu-backend-one-application-plan.md#unit-30n-the-windows-lines-whole))
where the view is framed in passes: into the sink that discards, into
archives alone and under the preview with no manifest, and under the
preview in a managed run for the telemetry alone, which is the baseline's
window's line. Under the preview beside the Program archive it is opened by
rows of the start-up's tests alone, and a managed run with no preview stays
refused for it. With the board
switched off (`pipeline.hmplaycropper.show-scoreboard=0`) that Play is
played where the application does not keep the graph it frames in: into the
sink that discards, into its archives, under its preview and as the managed
run the window makes of it, with the scoreboard layout's variable that the
window sets for every launch. The Play of the stitched panorama under its
window frames in the line's own graph: from a later start than the
recording's beginning, or at the source's pace, it is played; from the
beginning at the baseline's pace the application keeps that graph, and the
Play is played there under the window too, where an archive on a kept graph
stays refused for a view framed again, in a sentence of its own ("Outputs on
a graph that calibrates").
A calibration that is asked its operator's prompts is played under the same
outputs and in a managed run, a run for the telemetry alone and one that
records beside its archive among them (the unit's second part), and on a
kept graph under a preview alone, where an archive, and a preview in a
managed run, stay refused the same way. A managed run there
has no job's flag:
a job that frames a view again, or that calibrates while a prompt's variable
asks, stays refused by the job's name.

The cases are `AmdViewEditCases.py` by role (`amd_view_edit_cases_test` with
the launcher, `amd_view_edit_cases_one_test` with `hstream-cli-one`, both
manual, on a Radeon; `amd_view_edit_case_test` against a stand-in, with no
device). The cases that are managed runs go through the finalizer their
rules name, as the prompts' do. Their requests are staged by the desktop's
own Save, offscreen and with no GPU in reach, on a game the launcher
calibrated by a line without the control points' two filters, so that the
layers below a line give the choices its calibration was made with. The
plan's section for unit 30g has what each program published and the times.
Four of the cases draw the board, by typed lines (the plan's unit 30n): a
view framed in the launch's own graph before a board that asks, with no
corners in the game's file, with the four zeros and with four real corners,
and the page behind a view framed in passes into the sink that discards,
into archives alone and under a preview. Each page is left open, and the
twin's stand-in serves it with the scoreboard's stand-in's page.

#### A turned output in the one application

`hstream-cli-one` plays a game at another rotation of its stitched output
than the game's saved rink mask is of, and takes the desktop's Rotation
control while it plays, from [unit
30c](gpu-backend-one-application-plan.md#unit-30c-a-turned-output) on.
[Saved post-stitch rotation](#saved-post-stitch-rotation) and [Rotation
during Play](#rotation-during-play) describe the AMD launcher. What the one
application does is the NVIDIA application's own way with a rotation, with
AMD's sides behind it, and the two programs answer several launches
differently: the end of this section lists them.

```sh
hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=FAKE \
  --stitch-rotate-degrees=4 --options=pipeline.hmplaycropper.show-scoreboard=0
```

**At a launch.** A game's rink mask, its stitched still and its scoreboard
corners are of one stitched output, and that output's rotation is part of
its name. At a launch of another rotation the application's configurator
drops them once the game is claimed, as on NVIDIA
(`Configurator::invalidate_rotation_dependent_cache_if_needed`): by its
record of the rotation the last mask was made for
(`stitching.generated_field_mask_post_stitch_rotate_degrees`) first, and
then by the saved output's own name. Program's line, and the panorama's with
its mask, then make the mask for the launch's output with the alignment
kept, as a launch that makes a mask alone does ([a calibration in the one
application](#a-calibration-in-the-one-application)), and play. The launch's
angle is not saved. The panorama's line without its mask calibrates nothing:
it plays the turned panorama and leaves the game without its mask, its still
and its corners, for the next Program launch to make the mask.

The start-up reads the turn before the game is claimed, by the
configurator's rule (`amd_sides/TurnedLaunch.h`, `SeeTurn`), and because such
a launch writes its game it is asked what a launch that calibrates is asked.
The closed table has the two settings `--stitch-rotate-degrees` writes among
its keys (`stitching.post_stitch_rotate_degrees`,
`pipeline.hmstitcher.post-stitch-rotate-degrees`), and a launch that only
turns is refused a setting outside its two tables in the turn's own name:
the closed one and, for a line of the desktop's main window, the window's
([unit 30n](gpu-backend-one-application-plan.md#unit-30n-the-windows-lines-whole)).
The option may stand on a playback's line, once, as a plain decimal. Refused
by name before the claim, with status 78 and the game as it was:

- an angle that six significant digits do not hold, on every line. The
  application's stitcher is given the angle as a float at six digits, as
  NVIDIA's is, and names its output by that: 12.345678 degrees would be
  played as 12.3457, and the refusal says so;
- a rotation under the stitcher's own `properties` or `private-properties`
  that is another angle than the launch's, in the launcher's words;
- a recording's replay on a launch that turns: the recording is of the
  output the launch leaves;
- the detection benchmark of a game whose record or saved output is of
  another rotation than the launch's: its configurator would drop the mask,
  the still and the corners for a measurement. The stitching benchmark of
  such a game is refused in words of its own: its configurator would drop
  nothing, and the benchmark would play the saved maps at the launch's
  angle, which no launch of the one application has measured;
- an option's `null` or `~` at one of the two settings the option writes.
  The launcher's resolver reads either word as a rotation that is cleared;
  the application keeps an option's value as text, and its reader ends the
  launch for a text that is no number once the game is claimed. The refusal
  says that reader's sentence (`Invalid KEY: ...`);
- a launch that would write a game whose saved settings hold the
  authorization of a rotation whose process still runs: a desktop is turning
  that game now. A line that makes a rink mask is such a launch where that
  authorization keeps a saved output of another rotation: the mask the line
  needs is its own output's, and the panorama's line without its mask
  plays.

A scoreboard that is drawn or read at corners of the stitched output is not
refused for the turn. The turn retires the corners, and the launch is asked
as one without them ([a scoreboard in the one
application](#a-scoreboard-in-the-one-application)): into the sink that
discards, under a preview, beside an archive and into archives alone it goes
on and asks for its corners at its first picture, behind the mask; in a
managed run that page is played under a preview behind the turned output's
mask of a selected time and refused by name elsewhere, in the managed run's
sentence; and a launch that page would end is refused. Corners the launch's
own layer names are not the game's, which the turn retires, and a board
drawn or read at them is refused by name ("drawing a scoreboard at corners of
the output a turn leaves: ..."). With the layout's
variable
(`HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR`) a launch that turns the saved output
is opened, Program's line, which makes its mask again, as the panorama's
line, which makes none: until corners are chosen on the turned output a pause
of the process keeps a description that says so, and no picture.

A rotation that was authorized while the game played and neither published
nor taken back, whose process is gone, is settled by the configurator when
it loads the game, as on NVIDIA: it puts back the corners the authorization
set aside and takes the authorization out. Such a game is opened, and so is
one that holds a pending generation with no authorization beside it: a
launch at another rotation turns either by the saved output's name.

**During Play.** The application's handler sets the stitcher's
`stitched-output-epoch` where the desktop's command names it and asks nothing
of it first, as on NVIDIA; on AMD the command's end can wait at the launch's
input, so that the handler has no command yet (below, "An epoch's command
waits"). Given an
epoch of another output, the stitcher's worker makes that output's rink mask
before a frame of it leaves, and publishes it under the epoch's
authorization. The AMD sides learn of a turn from a watch at the stitcher
(`amd_sides/TurnedOutput.h`), which the sources' side makes at its source's
first event, behind unit 30a's count at the stitcher's two pads, and keeps
for the run across a seek:

- A mask whose publication a newer authorization superseded makes the
  stitcher pass over the batches it holds until the newer epoch reaches it.
  From the first epoch that carried an authorization those batches count as
  out for the source, which keeps its cameras open until every pair it took
  has come out, and a bounded run's pairs are answered less them. Ahead of
  the first frame behind them the watch ends the tracker's stream and starts
  it again, as a seek does. The run says them before its last record:
  `HSTREAM_AMD_ROTATION status=dropped pairs=N`.
- No seek is taken while a turn is pending, from an epoch of another output
  until the first frame that names it has left the stitcher: the sinks' side
  says why on the standard error ("A seek is not taken while the stitched
  output is being turned: ...") and the application answers
  `HSTREAM_SEEK status=rejected ... reason=nonlocal-output-active`.
- A run that replays a recording is held to the output the recording was
  made on. An epoch of another angle ends that run by name ("The stitched
  output is not turned while a recording is replayed: ..."), and the watch
  first gives the stitcher back the epoch it had, in the notification of the
  application's own set, so that no mask is begun and the game is left as it
  was once the desktop has taken its authorization back, which it does when
  its run ends. A pair the stitcher's worker reads between the two sets has
  the turned epoch, and its mask would leave the game turned: the plan's
  section names that window, which no test reaches. Every epoch of another
  angle that comes behind the one that ended the run is given back the same
  way until the pipeline stops, and the run's end is said once. The angle
  the run is held to is the one the launch gave its stitcher, not the one
  the stitcher's element answers when the watch begins.
- The preview's Rink layer reads its mask by the output the frames name
  (`amd_sides/PreviewRinkMasks.h`): the launch's, and the turned output's
  from that output's first frame on.

**An epoch's command waits for the frame that still reads its mask from the
game** ([unit
30p](gpu-backend-one-application-plan.md#unit-30p-an-epoch-waits-for-the-frame-that-still-reads-its-mask-from-the-game)).
The stitcher's worker holds the game's artifacts from the first line of a
mask's making to its publication, and the publication names the new output as
the game's saved one. The mask's reader (`hmfieldmask`, under the name
`dsfieldmask0`) reads the game for the run's first frame and for the first
frame of another output than the one whose mask it holds. A frame that has
that read ahead of it when the worker goes on waits out the mask, finds
another output's, and the run ends (`ERROR from dsfieldmask0:
FAILED_PRECONDITION: Field mask does not match the current stitched-output
generation`). A frame can be on its way while the worker begins its next pair
only where a queue stands between the stitcher and the reader, and the
stitched archive's branch puts one there. The launcher gives its stitcher an
epoch only once no such frame is on its way ([when the stitcher is given an
epoch](#when-the-stitcher-is-given-an-epoch)). The application's set is the
shared handler's, and the worker reads its epoch with no lock, once a pair,
so nothing that learns of an epoch where it is set can keep it from the next
pair. What stands before that set on AMD is the launch's input, which the
application is handed a byte at a time (`hm::application::TakeCommandByte`)
and acts on where it reads a command's end. So the end of a command that
gives the stitcher an epoch is kept there while the run
answers that such a frame is on its way (`TurnedOutput::Unread`; the gate is
`amd_sides/EpochGate.h`): the application has the command's text and no
command, and the command's acknowledgment waits with its end, as
the launcher's does:

- *Which frames.* Until a frame has left the reader: the run's first frame
  has its mask to read, whether it is on its way, inside the stitcher or not
  there yet. The watch cannot make its look and the application's set one
  step, so no epoch is let through ahead of the first pair: a run that is
  turned as it starts plays its first frame on the output it was launched on
  and turns behind it. While the last frame that left the stitcher is of
  another output than the last that left the reader: the first frame of a
  changed output is on its way. And while the stitcher holds an epoch that no
  frame names yet and the game's saved mask is that epoch's output's: the
  mask is published, or the epoch turned the run back to the saved output,
  and its first frame is about to leave. A mask that is still being made is
  not waited for, since a newer epoch supersedes it, as at the launcher.
  Nothing is waited for in a graph without a reader (a stitched playback), in
  a run that replays a recording (the watch ends such a run where the epoch
  is set) or behind the stream's end.
  Beside the first frame of a run, the side waits in two places where the
  launcher does not, each on the cautious side. After a seek whose flush took
  a changed output's first frame it waits from the flush on, the launcher
  from the first pair behind the seek. And an epoch of the saved output's own
  angle under another authorization is waited for until a frame names it,
  where the launcher asks that the output be another than the completed one
  and does not wait: a frame's interval in Play, and the deadline where no
  frame can leave the stitcher.
- *A graph that calibrates.* The application records what a command set and
  gives the record back to a pipeline it makes again
  (`reapply_runtime_properties`), a recorded epoch first, behind no gate and
  beside that pipeline's first pair. On AMD the one pipeline it makes again
  is a calibration's: a seek replaces the sources alone, and the timed
  re-creation is refused. So while the run's graph is one that calibrates,
  what leaves that graph's reader does not end the wait, and the wait goes on
  across the remake until the graph that plays has handed its first frame
  past its reader: an epoch that comes late in a calibration is not set in
  the graph that is retired, is not recorded, and is set once, behind the
  playing graph's first frame. Which graph calibrates is the record its
  sources began it with (`amd_sides/CalibrationRecord.h`): one that is
  retired for its calibration, for as long as it is there; one that is kept,
  until its stitcher's first output. Not the calibration phase the stitcher
  says: a rotation's mask in a graph that plays is such a phase too, and a
  newer epoch supersedes it. And never by whether the graph has a reader: a
  pass of a mask of a selected time has none. The way into the record that
  this closes, an epoch handed on once the calibrating graph's first frame
  had left its reader, is by the code and was not played: a poll has to fall
  between that frame's leaving the reader and the remake's start, some ten to
  twenty milliseconds of a forty-millisecond tick, and in three timings and
  four launches without the rule none reached it. The rows hold it
  (`amd_playing_sides_test`: the run's answer by record, and the seam across a
  remake and across passes).
- *What the watch reads for it.* One probe more, at the pad where the mask's
  reader hands its frames on: the output each frame names, from the frame's
  metadata, kept under one short lock, and the stream's end. That probe is
  what a frame pays for the rule. The game's saved output
  (`rink.stitched_output_generation`) is read under the configuration's lock,
  on the application's main thread, and only when the end of an epoch's
  command is asked about while the stitcher holds an epoch no frame names
  yet: at every tick at which that kept end is asked about, where the
  launcher reads it once a command.
- *What is kept.* The command's end: the line feed or carriage return at
  which the application would act on it. The application has the command's
  text and no command. What stands before the command on its line, keys or a
  command that gives no epoch, is handed on as it comes; what stands behind
  the kept end waits with it, in the order it came: nothing is reordered or
  dropped. The input is asked about byte by byte, as the application reads
  it. A command ends at a carriage return as at a line feed. A line longer
  than any command is handed on in pieces that need not end where a command
  does, so a command can begin in one piece and end in the next. And every
  `@` since the last line's end is asked as a command's beginning, 4,096
  bytes back at most: a key can take the byte behind it for its own, and a
  command dropped for its length leaves the application among keys in the
  middle of a line. The application's poll
  asks the input for a byte at every tick of its timer, 40 ms, with new input
  or without, so a kept end is asked about again at every tick. A stop by
  signal is no input and is not kept.
- *Which commands.* A command that sets the stitcher's property, read as the
  application's handler parses one: `@set-property`, `@set-properties` with
  the epoch as any of its assignments, and the Pipeline tab's
  `@inspect-set-property`, the property in each spelling GObject finds it by.
  That is more than sets an epoch today. Only the first two set one, and only
  under the exact names `hmstitcher0` and `stitched-output-epoch`: the
  handler's list of live properties compares names exactly, and the Pipeline
  tab's command refuses every text property. A command of another form whose
  end is kept is refused by the handler a little later; a form the side does
  not read is handed on as it was before the rule.
- *The deadline.* The wait has the run's time for an operation
  (`runtime.amd.operation_timeout_ms`), on the wall's clock and not on the
  clock that stands while nothing can come out: the key or command that would
  end a pause stands behind the kept end. Behind the deadline the end is
  handed on as it would have been without the wait, with one line on the
  standard error (`The AMD application gives its stitcher an epoch that
  waited N ms for a frame to read its rink mask, at the operation's deadline
  (runtime.amd.operation_timeout_ms)`). The launcher refuses such an epoch by
  name; a command's refusal is the shared handler's to give, not a side's.
- *The deadline in a graph that calibrates.* The wait has its deadline there
  too, and an epoch whose wait runs out while its graph still calibrates is
  set as its command names it, and the calibration then takes the epoch's
  output for its own. Behind a calibration's restart the application gives
  the record back to the pipeline it makes again, in the remake and ahead of
  or behind that pipeline's first pair. Behind a pass it makes the next graph
  with new contexts (`replace_stage_contexts`) and gives nothing back: an
  epoch handed on into a pass at the deadline is acknowledged, set on the
  pass's stitcher and recorded, and is not given to the graph that plays (by
  the code, not played; master's behaviour, and NVIDIA's too). The first was
  played. One launch showed it on the Radeon 780M (a first-frame mask made in
  the line's own graph from a later start, both archives, an operation's time
  of two seconds, the authorization written at the program's first line). The
  calibration's own mask was refused under the authorization (`Rink-mask
  inference/publication: elapsed-ms=2 status=ABORTED: A live stitched-output
  authorization owns artifact publication`). The deadline's line came after
  2,004 ms and the epoch was set. The calibration made the epoch's output's
  mask and ended on it. The `runtime property` line was said a second time
  inside the remake, ahead of the new graph's first pair, and the run played
  turned from its first frame: nothing of the output it was launched on was
  played. That is the one run whose first frame is not played on the launch's
  output. The other side of that race, the record given back behind the new
  graph's first pair, is by the code and was not played. It is the shared
  application's replay, which is no command, and it was so before the rule; a
  typed command reaches it, and the window has stopped such a run after its
  three seconds.

What an operator at the desktop meets. The window gives a command's
acknowledgment three seconds (`hstream_ui.runtime_controls.ack_timeout_ms`);
for a rotation's command that outlasts them it stops the run, with an
interrupt, and takes its authorization back once the run has ended
(`HStreamWindow::timeoutRuntimeControlBatch`). In Play there is no wait,
since the reader holds its output's mask, but for an epoch that comes while
the first frame of an output the run has just turned to is on its way to the
reader: a frame's way through the detector. At a run's start the wait is the
first frame's way to the reader, and the window's three seconds run against
it: the acknowledgment of a Rotation moved in the seconds before a run's
first frame waits for that frame (`at_start` on the Radeon 780M answered 5.9
to 6.7 s behind the send with the rule, and 4.5 to 4.7 s without it, by
master's sources in a tree that is not on master), and the window stops a run
whose acknowledgment takes more than three seconds, with an interrupt and no
publication. A Rotation moved while a Play still calibrates waits for the
graph that plays and for its first frame's way to the reader: moved within
the window's three seconds of the calibration's end it is set once, behind
that frame; moved earlier it is not acknowledged within those
three seconds, and the window stops that run; the calibration is made again
at the next Play. The launcher, which calibrates in passes, reads no command
until its playback starts, so the same three seconds stop that run too. A
game without corners that is turned as its run starts is asked for its
corners at its first picture, which reaches the cropper on the output the run
was launched on, with no pair completed before that page (but for an epoch
whose wait runs to its deadline ahead of that picture, which is set as before
the rule and was not played). The stitcher's
worker has a thread of its own, so the turned output's mask is made behind
the page's answer where the page held the worker first, and ahead of the
page's announcement where the worker came to a pair with the epoch first; the
selector waits for the game's artifacts and then announces its page behind
the mask's publication. Where the worker came to such a pair between the
page's announcement and the page's hold of it, the mask is made under the
open page, which nothing has played. A Cancel plays on turned in each. A Save
at a page announced so is not played: that page began on the output the run
has left, which the selector refuses ([a scoreboard in the one
application](#a-scoreboard-in-the-one-application)). Before the rule the
application asked nobody there where its first command came ahead of its
first pair, as on the 780M; where the pair came first it already opened the
page, behind the mask, as it did on the RX 9060 XT. With the rule the page
came first and the mask behind its answer in the plays on both cards.

An epoch that is handed on after its authorization was taken back is set as
its command names it. A typed command can be such an epoch; the window's is
not, since the window takes an authorization back once its run has ended. The
stitcher then refuses the mask before the model runs (`Field-mask publication
superseded: ...`), nothing is turned and the game is as it was. From there
the stitcher passes every batch over until a newer epoch reaches it, so no
pair comes out. A Stop in that state does not end in order: no output says
that those batches will not come, the source's count of its pairs does not
close and the stream's end does not come, so the application stops when it
has given that end its five seconds. Into the sink that discards that run
ended well, with status 0 and without its last record, in each launch that
played it (`epoch_waits`). With an archive on the line the same stop is an
error, by the code (`Pipeline EOS finalization timed out; encoded output may
be incomplete`), and no launch has played it. It is what the listed epoch
that the game does not back comes to.

What differs from the launcher, and is kept:

- A Stop while a rotation's mask is made: the launcher lets the mask finish,
  publishes it, counts the pairs behind it as dropped and ends in order. The
  application gives the stream's end its five seconds, as on NVIDIA, and
  ends the run with an error where the mask outlasts them; the stitcher's
  worker can still publish the mask before the process ends, and the game is
  then left on the turned output.
- The stitched panorama alone at another rotation: the launcher plays it and
  leaves the game as it was; the application's configurator drops the saved
  mask, still and corners for it.
- An angle of more than six digits: the launcher refuses it where a mask
  would be made and plays the panorama at it; the application refuses it on
  every line.
- An epoch as the run starts: each program keeps it until the run's first
  frame has its mask. The launcher holds it in its command's handler and says
  how long it waited; an epoch that is there before the run's first pair it
  gives at once, and that run's first frame is the turned output's; where the
  wait outlasts an operation's time it refuses the epoch by name. The
  application keeps the command's end at its input and says nothing of a
  wait that ends in time; it lets no epoch through ahead of its first frame,
  so a run turned as it starts plays that frame on the output it was launched
  on; and at the operation's deadline it hands the command's end on as it would
  have been without the wait, with one line that says so.
  One run does not play its first frame on the launch's output: one whose
  epoch's wait runs out while its graph still calibrates (above).

- An epoch the game does not back, one during a pause of the process and one
  that is not the last assignment of its command: the launcher refuses each
  by name; the application sets what its command names.
- A seek while a turn is pending: the launcher says `HSTREAM_SEEK
  status=failed ... reason=rotation-pending`; the application rejects it as
  above.
- A pause of the process while a rotation's mask is made: the launcher
  acknowledges it once every pair the cameras gave has come out, and takes
  no pair before the resume; the application acknowledges the pause at
  once, as for any pause, and where Program's picture has no output the
  pairs under way come out during the pause, the ones past the stitcher at
  once and the ones behind its worker behind the mask.
- A rotation in a run that replays a recording: the launcher refuses the
  epoch and plays on; the application ends the run by name.
- A launch at the rotation a rotation during Play left the mask at: the
  launcher goes by the saved output's name and plays; the application's
  configurator goes by its record first, drops the mask and the launch makes
  it again.
- A game whose saved calibration names no owner, at another rotation: the
  launcher refuses the launch; the application's configurator asks for no
  owner and turns it.
- A game the application calibrated itself has no saved state of its
  calibration ([a calibration in the one
  application](#a-calibration-in-the-one-application)), and a launch at
  another rotation writes none: not behind the launch, and not behind one
  stopped in its mask's pass. Where the state is saved under an owner, as
  every game the launcher or a desktop calibrated has it, the two programs
  leave it alike: complete under that owner behind the launch, and the mask
  marked pending behind one stopped in its mask's pass, until the next
  launch makes the mask.
- The launcher says `HSTREAM_AMD_ROTATION status=admitted ...` for each
  epoch it gives its stitcher, and `status=ending` behind a Stop in a mask;
  the application says neither.
- The recorded camera of a seek once the output is turned: the launcher
  passes a recording of the launch's output over; the application holds a
  recording to the launch's own output and takes it.
- A benchmark, at no rotation, of a game whose record or saved output is of
  a rotation: the launcher measures it, from the saved maps alone; the
  application refuses the detection benchmark and the stitching benchmark
  before the claim, each in words of its own.
- An option's `null` or `~` at one of the rotation's two settings: the
  launcher reads a rotation that is cleared and plays; the application
  refuses the line before the claim.

`AmdRotationCases.py` plays the rotation's cases against either program by
its role, thirty-nine of them and thirty-eight by the application, with what
each program answers where the two differ: `amd_rotation_cases_test` runs it
against the launcher and `amd_rotation_cases_one_test` against
`hstream-cli-one`, both manual, on a Radeon, with the desktop's side of a
rotation played by `//src/libs/program:live_rotation_desk`. Each invocation's
game is calibrated by the program under test, so the application's has no
saved state; `amd_rotation_cases_saved_one_test` plays three of the cases by
the application on a game the launcher calibrated, with
`--launcher=LAUNCHER`. They need what the calibration's cases need.
`amd_rotation_case_test` holds the cases to a stand-in and needs no device.
`amd_turned_launch_test` holds the start-up's reading of a turn to the
configurator's own function, `amd_turned_output_test` the watch to a stand-in
stitcher and a stand-in for the mask's reader, `amd_preview_rink_masks_test`
the Rink layer's masks, and `amd_epoch_gate_test` the commands that give the
stitcher an epoch, the gate, the input as the application reads it, and the
text of the application's handler those were read from;
`amd_playing_sides_test` plays the same input through the seam itself, with a
frame on its way to a stand-in reader, and across a calibration's remake. The
case `epoch_waits` holds the rule where `at_start`
leaves it to the card. It holds the run's first frame back at each read of
the saved mask, three and a half seconds inside the stitcher and as long at the
reader, with both archives on, and sends the epoch while that frame's pair is
inside the stitcher: 0.3 s behind the launcher's `ready` record, or behind
the application's record of its first batch. The epoch's answer has to wait
for the frame's reads, no sooner than two seconds behind the send, which
leaves a desk or the case's own reading 4.7 s to be late in, and
the run has to play its first frame on the output it was launched on and turn
behind it, once. A program without the rule answers within a tick, on any
card. What its run does behind that answer is the hazard's own race, and the
case does not rest on it: the worker's next pair has the epoch and takes the
game's artifacts for the mask, and the first frame finds the turned output's
mask there unless it came to the artifacts first. `at_start`, the same launch
without the delay, met the reader's error on the RX 9060 XT, twice of two,
and never on the 780M. The seven cases that open or answer the scoreboard's
selector are played by either program in its role since the fourth part of
unit 30d, which has what each program does where a rotation meets the
selector ([a scoreboard in the one
application](#a-scoreboard-in-the-one-application)); the launches with the
overlay on are still the launcher's own tests'.

#### A scoreboard in the one application

`hstream-cli-one` draws and reads a scoreboard on every line it plays, from
[unit 30d](gpu-backend-one-application-plan.md#unit-30d-the-scoreboards-selection)
on: a board drawn at saved corners, a board read with a layout and the
generated graphic, into the sink that discards, into archives and beside a
preview. And it chooses the corners: the shared cropper opens the scoreboard's
selector at the first picture of a game that has none, and again when a
running game asks for it.

```sh
hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=FAKE \
  --start-time=60 -t=20
# while it plays, on its standard input:
@set-property playcropper0 scoreboard-reselect=1
@set-property playcropper0 scoreboard-position=upper-center
```

A scoreboard asks no seam. The application's own lines give the cropper its
corners, its reader and its timeline's directory, hand selected corners to
the stitcher and record the selection, as on NVIDIA; the selector is the
cropper's (`stitching/ScoreboardSelector`), and its page is answered over
HTTP on the loopback address. What the AMD sides add is three things: what
the start-up asks before the game is claimed, one refusal of a seek, and,
for a board from its own camera, a watch of the cropper's two pads (below).

**Before the claim** (`amd_sides/ScoreboardLaunch.h`). What a launch does at
its first picture is what its cropper finds. The configurator hands the
cropper a launch's corners where they are four points that are not all
nought, the game's saved ones or a layer's: such a launch asks nobody and is
opened. For a null and for the four zeros, whichever layer they are of, it
hands none, and the cropper reads the game's own file: four points there are
drawn at, the zeros there switch the board off, and a file with neither is
asked for. A launch that draws or reads a board whose cropper would find no
corners is opened where an operator can answer: the cropper asks at Program's
first picture. With nobody to ask, the cropper saves the four zeros that
switch the board off (`HM_NO_SCOREBOARD=1`) or asks nobody and saves nothing
(a detached run, `HSTREAM_PROGRAM_BATCH=1`), and both are played, but for an
exported job behind a calibration, which is refused by the job's name
(below). Two
launches would end at that picture, behind the claim, and are refused by name
instead: a reading layout in use with either variable, in the cropper's
sentence, and a bind host the selector turns down (`HM_SCOREBOARD_BIND_HOST`,
with `HM_SCOREBOARD_ALLOW_REMOTE` and `HM_SCOREBOARD_PUBLIC_HOST`), in the
selector's. A launch that makes the game's alignment, or turns its saved
output, is asked the same of the launch without the corners the game has
saved: the configurator retires them with the stitched output they were
chosen on, and Program then asks at its first picture. Corners that such a
launch's own layer names, which its overlay can, are not retired with the
game's and are of no output the launch makes: where its board is drawn or
read the launch is refused by name, for good ("drawing a scoreboard at
corners of the output a new alignment leaves: ..."); over a new game, which
names no saved output, the question before that one answers, in the words of
the launcher's resolver, which the start-up asks of the game as it stands
("Scoreboard requires a saved output-generation identity"). The launcher
plays such a launch and draws the board at the line's corners.
The game's own corners under a new alignment that is made in the launch's own
graph (a rink mask of the first frame) are another question. The shared
configurator hands the cropper of that graph the corners of the document it
has loaded, so that cropper asks only where the configurator took the saved
output out of its document first: for a forced line that is typed with no
owner; for a calibration pending under its owner with its files not yet
removed; and where a file of the alignment is missing while a mapping file is
left. Those launches are opened and ask. By the code there is a fourth such
place, the configurator's rotation rule, which takes the saved output out
for a launch at another rotation than the saved output's: a new alignment
that also turns. Nothing is opened by that rule, because no launch has played
one over four real corners. The desktop's Restart Stage is none
of them: its forced line names the owner the window has just published the
game pending under, with the files marked as removed, which is the one forced
line the configurator makes no clean of its own for, and it resolves no
corners, because the shared planner, the window and the window's cleanup each
write them null before it launches. Every other such launch over four
real corners is refused by name ("selecting the scoreboard's corners behind a
new alignment made in the launch's own graph: ..."), in a sentence with two
endings. One form is shown, and of it the sentence says that the cropper "is
handed" the corners: a calibration saved as complete under an owner with none
of its six mapping files left, launched at the game's own reference and the
saved maps' own width with no turn. Master's application
(`3bc83483b`), launched on such a game on the Radeon RX 9060 XT into the sink
that discards, asks at no
page: with corners inside the new output the cropper of each of its two
graphs says that it loaded them and the run plays its pairs, and with
corners beyond it it ends at its first picture with status 13, the alignment
committed. Of the forms no launch has played (the plan's section for unit 30d
lists them, a new alignment that also turns among them) the sentence says
that the cropper "may be handed" the corners and that no launch has played
such an alignment. The launcher removes what depends on the alignment first,
solves and asks. Two more readers take those corners, whatever the board's use, and
each is refused by name under the same rule, in the words the same two have
behind a view framed again in the launch's own graph but for what is made.
On Program's line, with the
board neither drawn nor read and the scoreboard layout's variable set, which
the desktop sets for every launch, the cropper would keep the picture inside
the old corners at a pause, on the new output ("the picture a paused run keeps
for the scoreboard's layout behind a new alignment made in the launch's own
graph: ..."). Master's application (`29bd3e391`) keeps it, launched so once on
the Radeon 780M: a picture of the old corners' size, cut from the new output
(the plan's section for unit 30d has the launch). On either line, where a
reading layout is in use, the board is
read in the panorama and the stitch is in high bit depth, the configurator
gives the stitcher the same corners to leave untoned for the reader, and the
stitcher keeps that region for the rotation it was given under, not for the
output the corners were chosen on ("leaving the corners of the output a launch
replaces untoned on the output it makes: ...", by the code, no launch has shown
the region): on Program's line such a board is read and the sentence before is
said, and the panorama's line, which has no cropper, comes to this one. An
eight-bit stitch goes on, a depth the start-up has not read before the claim
is said as the condition it is ("where the stitch is of ten bits"), and the
layout's variable alone gives the stitcher
nothing at the
launch. Each of these two sentences has the two endings of the first. Four real corners are read for all three sentences by the corners'
place alone (`ResolvesRealCorners`), whatever else of the board resolves. On a
graph the application keeps, under a preview, the layout's variable and a
prompt stay refused for every new alignment over four real corners, the ones
the configurator would clean for first among them (the plan's unit 30m, second
part): a forced line typed with no owner over a game with corners is one, and
no desktop sends one. Corners that a hand's edit left in a game's own file
under an alias of the cropper's key survive the window's three writes, and the
window's Restart Stage of such a game is refused there.
That page behind a calibration is played into the sink that discards
and under a preview, alone or beside an archive. Where the
calibration is made in passes of their own
(a rink mask of a selected time) the page is the playing graph's. Where the
line's own graph calibrates (a rink mask of the first frame; a completion the
desktop asks for) the application makes that graph again once its stitcher
says the calibration complete, and the page is the cropper's of the graph
that replaces it; from the recording's beginning, where the launch is not
paced, it keeps the graph and that graph's own cropper asks. Both programs
ask once in each, into the sink that discards, under a preview and into
archives alone, and the same behind a turn of the saved output, whose rink
mask is made first. In a managed run the page behind a calibration is played
under a preview behind a calibration made in passes, as the window's first
Play of a new game is, and behind a turn's mask of a selected time, as the
desktop's Play with an export on is once its Rotation control was moved (the
scoreboard's case `turn_page_managed`, through the finalizer); it is refused
by name on every other managed run, in a sentence that ends with which it
refuses: a launch with no preview, or one that calibrates in the graph it
asks for. The page of a graph the application keeps is
played into the sink that discards alone. The outputs of a kept graph are
that graph's own ([a calibration in the one
application](#a-calibration-in-the-one-application)), and the launches that
showed it draw and read no board: under an archive or a preview the page of
a kept graph is refused by name, in a sentence of its own. Program's line into the stitched archive
alone, of a game that is calibrated first, is each program's own: the
application calibrates, asks and writes the panorama's file, and the launcher
refuses the line as written, because its own choice of graph there has no
stitched archive. An exported job whose board is drawn and has no corners
behind its mask's passes or a turn, run detached or with prompts disabled, is
refused by the job's name: no launch with the job's flag has come to a first
picture without corners behind a calibration; one whose board is read with a
layout is refused there as on every line, in the first picture's sentence.
The
start-up also reads
what the application's configurator
reads of the camera's settings on every line in no handler, the camera's
switch (`rink.scoreboard.camera.enabled`) as a boolean and, with the layout's
variable, the layout preview's size
(`rink.scoreboard.camera.preview_max_dimension`) as a whole number, and
refuses by name a value that does not read: behind the claim it would end the
process with the game left claimed. What else the configurator's mapping
refuses of a scoreboard's settings (a size that is no scalar, a scale that is
not positive, a position it does not know, a flip that is no boolean, corners
that are not four points of whole numbers) it refuses in order once the game
is claimed; where the board is drawn or read the launcher's resolvers refuse
such a setting first, before the claim.

The board's own camera, a recorded one (`rink.scoreboard.camera`), is played
on Program's line: the shared cropper decodes the recording itself, as in the
launcher's shared graph, and draws or reads its crop at the game's time,
across a pause of the process, a seek and a Stop. The start-up reads before
the claim what would end such a launch behind it, in the words of whoever
would say it: what the camera's reader refuses of its settings and of its
files' headers; a filter or a sharpening the cropper does not take; a board
the library cannot place in Program's picture, asked with the library's own
plan; and a recording that has ended before the launch's start, where the
board or the layout's editor asks the camera for a frame. It refuses by name
what no launch has played: a live camera, a camera behind a calibration and a
camera behind a view edit; a game with a camera is calibrated by the
panorama's line, which draws and reads no board and is opened with the
camera's switch on. The two programs answer differently in these: the game's
time a camera's picture is asked for is the first pair's own time by the
launcher and the first frame of the game's grid at or after the place by the
application, under one frame apart, at a start and at a seek; a camera a run
cannot play ends the launcher behind its claim with status 1 and the
application before the claim with status 78, a live camera and a recording
that has ended before the start among them; at a Stop the application's stop
cancels the camera, whose cropper then ends its own stream and drops the pairs
under way, where the launcher drains them: Program's outputs end with the
cropper's last picture, and a stitched archive beside them holds the pairs
Program's lack; and five launches that the launcher plays or ends behind its
claim, by its code and with no launch made for it, the application refuses
before the claim: a sharpening spelled `0x0`, a filter of a board that is not
in use, a board the library cannot place, a recording that has ended with the
layout's editor alone to ask the camera, and a camera behind a calibration or
a view edit. At a Stop the application's last record counts the track
observations that had left its tracker, which is more than its pictures hold.
[The plan's
section](gpu-backend-one-application-plan.md#unit-31i-the-scoreboards-own-camera)
has the cause in the shared cropper and the batch demux, which the unit does
not change, and what the sources' side does for it.

**The layout's frame.** With `HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR` the
application pauses its pipeline at a pause of the process and keeps the board
of the picture its preview presents (`frame.json`, `frame.png`), and takes a
layout the editor writes there at the resume. Of a board from its own camera
the kept picture is the camera's frame, and its description names the camera
as its source, by either program. The start-up keeps the variable
on a line it sees play, Program's or the panorama's, where its value is an
absolute path of a directory. Any other value is refused by name, though the
application would take one that does not begin with `/` for no request. The
application's own test of the directory, where it publishes a frame, is the
stricter one: it follows no link and wants the user's own directory with no
bit for anybody else, so a launch whose variable names a link, another user's
directory or one that others may enter is opened, pauses, and keeps no frame. A
launch the start-up sees calibrate is opened with the variable, which the
desktop sets for every native launch, and so are one that frames a saved
alignment again ("A view edit in the one application", above) and one that
turns the saved output; one that calibrates in a graph the application keeps
with an archive on its line or under a preview in a managed run is refused,
where no launch has played the pause that keeps the picture (under a preview
alone such a launch is paused and keeps what its owner has, unless it turns
the saved output there, which no launch has paused and which is refused
under a preview too: "Outputs on a graph that calibrates"); and a
benchmark's line, a player scan's and a
materialization's with the variable are no line.

**A seek while a selection is pending** is not taken
(`amd_sides/SelectionWatch.h`). The cropper holds its process lock for as long
as its operator takes; a seek's flush would wait for that lock, the
application would say that the seek failed when its own time ran out, and the
run would end once the operator had answered. So `sink_type_admits_seek`
answers no while the selector's page is open, which the application says at
the sources' seam, and before the first picture of a launch that asks there:
`HSTREAM_SEEK status=rejected generation=N reason=nonlocal-output-active`,
with a line that says why. The watch does not see a request: the cropper's
`scoreboard-reselect` is a write-only property and the cropper keeps a
request to itself until the next picture reaches it, so a seek read in that
window, one picture's time and longer where the cropper saves a snapshot
first, is taken and meets the page.

**Where the two programs answer differently.** Each is a change of AMD
behaviour at the cutover. Both programs' launches show the seek while a
selection is pending, the setting while the page is open, the restart's
record, the overlay that names another
output, the launch that would end at its first picture, the Stop with the page
open into an archive, an overlay's zeros over a game with corners, the
mapping's refusal of a scale, the graph the line asks for where it calibrates
and a pause sent while a solve runs; the other rows hold the application's
answer by the code, and so does the launcher's for corners a launch's own
layer names; the launcher's refusal of the footer's commands is its default
runner's, which the scoreboard's cases do not launch.

| | The AMD launcher's shared graph | `hstream-cli-one` |
| --- | --- | --- |
| A seek while a selection is pending | `HSTREAM_SEEK status=failed ... reason=scoreboard-selection` | `status=rejected ... reason=nonlocal-output-active`, and its line |
| A seek between an accepted request and its page | refused, as above | taken: it meets the page |
| A setting of the cropper while the page is open (`@set-property`, `@set-player-drawing`, the Pipeline tab) | refused: `the scoreboard selector is open`; the players' drawing is held | the application's main thread waits in the cropper for the operator: no command and no Stop is read until the page is answered |
| An output epoch while the corners are being chosen (a page open, a request whose page is not open yet, a first picture's page owed) | refused by name: `the stitched output is not turned while the scoreboard's corners are being chosen`; the page, the run and the game are as they were | taken. Under an open page nothing comes while the page stands, no mask and no pair; behind a Cancel the turned output's mask is made and the run plays on turned, without corners; a Save is the row below. Behind a request written just ahead of it, the page opened on the turned output, behind the mask, in each play of that case by the application; the case holds neither output. At the start of a game without corners the command waits for the run's first picture ([unit 30p](gpu-backend-one-application-plan.md#unit-30p-an-epoch-waits-for-the-frame-that-still-reads-its-mask-from-the-game)): that picture reaches the cropper on the output the run was launched on, so its page opens, with no pair completed before it, and the epoch is taken while the page's selection begins or under the open page. The turned output's mask is made behind the page's answer where the page held the stitcher's worker first, as in the unit's plays on both Radeons, and ahead of the page's announcement where the worker came to a pair with the epoch first, as the application without the unit did on the RX 9060 XT. Behind a Cancel the run plays on turned, without corners, and the footer's request then gets its page on the turned output, where corners chosen are kept. No case plays a Save at that page: behind a mask made first it is the Save at a page that began on the output the run has left. A row of unit 32's gate |
| A Save at a page under which the output was turned (an epoch set while the page stood open) | cannot come about: the epoch is refused by name while the corners are being chosen, and the run plays on | the selector refuses the Save ("The game scoreboard changed. Reopen the selector to review the current layout and corners.": the rotation's commit retired the corners the page opened on), which ends the selection and not the run ([a Save under a changed game](scoreboard-proposals.md#a-save-under-a-changed-game)): the run says `Scoreboard selection not saved:` with that sentence, then what it says behind a Cancel, makes the turned output's mask behind the page's answer and plays on, on the turned output, without corners. The same line launched again makes that mask again and asks at its first picture. The application's handler asks no side before it sets an epoch: a shared line, on the owner's list. A row of unit 32's gate |
| Corners chosen on a turned output in the run that turned it, at the next launch | kept: the launcher plays the turned output's mask whatever the record says | dropped with the saved output: a rotation during Play writes no record of the rotation its mask was made for, the shared configurator goes by that record first (`invalidate_rotation_dependent_cache_if_needed`), makes the mask again and retires the corners. The way around: choose the corners again at the next Play's first picture, or Play once before choosing. On the owner's list. A row of unit 32's gate |
| The run's two lines for corners it hands its stitcher (`hmstitcher: scoreboard corners to leave untoned: ...`, `... given as its output epoch's own: ...`) | the corners first, then the epoch | the epoch first, then the corners |
| A request for the selector while the output is being turned | refused by name: `playcropper0 scoreboard-reselect: the stitched output is being turned` | taken: the selector begins at once, on the output the run is leaving, and the page it announces once the turned output's mask is published shows the snapshot of the output the run has left. A Save there is refused ("Stitched output changed while the scoreboard selector was open; reopen it on the current canvas"), which ends that selection alone: the run says so and plays on, and an archive it is writing is whole. A Cancel there costs nothing either, and a second request gets its page on the turned output. A shared line, on the owner's list. A row of unit 32's gate |
| One command that holds a request for the selector and an epoch (`@set-properties`) | refused for the epoch, by name; nothing is applied | refused for the request, in the shared handler's sentence (`runtime command failed: property has no rollback snapshot: playcropper0.scoreboard-reselect`): a command of several assignments takes each property's value first, for its rollback, and the request is write-only. Nothing is applied |
| A new alignment made in the launch's own graph (a rink mask of the first frame) over four real corners of the game's own file, of a game under a saved owner with none of its six mapping files left | removes what depends on the alignment first, solves, and asks at its page | refused before the claim by name: the configurator takes nothing out of its document there, and the cropper would be handed the corners of the output the launch replaces and ask nobody. With a mapping file left, on a forced line typed with no owner and for a calibration pending under its owner with its files not yet removed the configurator takes the saved output out first, and the application asks as the launcher does |
| `playback-restart status=complete` behind a calibration, and the page | said when the page opens | said when the pipeline plays, which no sink of it waits a picture for: before the page |
| The graph the line asks for where it calibrates (a rink mask of the first frame; a completion the desktop asks for), with a board without corners | calibrates in passes, whatever the mask's time and the start, then plays: one page | retires the graph that calibrated and makes it again ("Destroy pipeline", "Recreate pipeline"): the page, the preview's first picture and the archive are the second graph's. From the recording's beginning, not paced, it keeps the graph (`HSTREAM_TIMING scope=calibration step=restart ... detail=kept`), and that graph's own cropper asks. One page in each |
| A pause of the process sent while a launch's solve runs | no command is read while it calibrates: prepared behind `calibration=complete`; with the layout's variable a description alone is kept ("Select the scoreboard corners for this recording." where the board has none) | commands are read while a pass runs: prepared at once, ahead of `calibration status=complete`, and the solve goes on at the resume; with the variable the description says "Waiting for a current scoreboard frame." |
| Four points named by the launch's own layer (its overlay), with a board in use, on a launch that makes a new alignment or turns the saved output | played: the board is drawn at them on the output the launch made (its code; no launch) | refused before the claim, by name. Final |
| Corners by an overlay that names another stitched output | refused: `belongs to another stitched output` | no such check: the game's saved name decides |
| The footer's two commands in a run that needs no selector | the default runner refuses both | taken in every run |
| A launch that would end at its first picture | plays to that picture and ends there, with status 1 | refused before the claim with status 78, in the same sentence |
| The four zeros for the corners by an overlay or by the account's settings | handed to the cropper: the board is off and nobody is asked | the cropper is handed none and reads the game's own file: the game's board over a game with corners; a page at the first picture over a game without, or the refusal before the claim of a launch that page would end |
| A setting the configurator's mapping refuses of every scoreboard, on a launch whose board is neither drawn nor read (a scale that is not positive; a size, a position, a flip or corners that do not read) | not asked: the launch plays | ends once the game is claimed, with the mapping's status and sentence and the claim given back; corners with a fraction or as one scalar in the canonical key differ so for a board in use too |
| Program's line into the stitched archive alone, of a game that is calibrated first | refuses the line as written, with status 1 ("AMD Program has no stitched archive sink"): its own choice of graph there has no stitched archive | calibrates, opens the page at its first picture and writes the panorama's file |
| The first pair and the restart's record, behind a calibration with no page | acknowledges the restart at its first pair: the first frame record stands ahead of `playback-restart status=complete` | says the restart's record first |
| The panorama's line at another rotation than the saved output's | leaves the game its corners | retires the corners with the output they were chosen on |
| The selector's page behind a calibration in a managed run | played: behind a turn, under a preview beside the Program archive, by the case `turn_page_managed`; elsewhere by its code | played under a preview behind a calibration made in passes, a turn's mask of a selected time among them; refused before the claim by name where the run has no preview or calibrates in the graph it asks for |
| A Stop with the page open in a run that writes | drains | the pairs behind the cropper have the application's five seconds: in the case's launches the archive was whole and the last record said 0.73 s behind the Stop on the Radeon RX 9060 XT and 0.79 s behind it on the Radeon 780M |

`amd_scoreboard_cases_test` plays the cases on a Radeon with the launcher
asked for its shared graph, and `amd_scoreboard_cases_one_test` with
`hstream-cli-one` and the launcher beside it (both manual): the forms, the
generated graphic at saved corners, the panorama's line with a layout in use,
a setting the configurator refuses of a hidden board, the selector at a first
picture and on request, a Stop with the page open into an archive, a Stop and
a refused Save at a first picture's page into an archive, the unattended
launches, the page behind a calibration, the layout's frame on each set of
sinks, and a pause with the layout's variable while a page on request is
open. The
selector's page is answered over HTTP: no display and no browser. The
proposal's model is named by `HM_SCOREBOARD_ONNX_MODEL`, so that a launch
with a home of its own fetches none. `amd_scoreboard_case_test` holds the
cases to a stand-in (`AmdScoreboardStandIn.py`) and to the same stand-in
doing one thing wrong, `amd_scoreboard_launch_test` what the start-up reads,
and `amd_selection_watch_test` the watch; none of the three needs a device.

#### The player scan in the one application

`hstream-cli-one` runs the player frame scan of Stitching Experiments and
the launch that only retains the frames a scan selected, from [unit
31f](gpu-backend-one-application-plan.md#unit-31f-the-player-scan) on. The
launcher's own scan is described under [The player frame scan of Stitching
Experiments](#the-player-frame-scan-of-stitching-experiments); this is the
application's, as on NVIDIA.

```sh
hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=FAKE \
  --stitching-player-scan-output=REPORT --stitching-player-scan-interval-ms=500 \
  --stitching-player-scan-frame-count=2 -t=10 \
  --stitching-player-scan-reference=-00:00:02 --stitching-player-scan-playback-start=00:01:00
hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=FAKE \
  --stitching-materialize-selected-frames --clean-expected-invalidation-id=OWNER \
  --options=pipeline.hmstitcher.calibration-frame-count=2 --stitch-frame-time=00:01:00 -t=1
```

The scan is the panorama's stage with the detector on every stitched
picture, the game's saved rink mask required, and one sink that discards;
the scan both applications share (`PlayerFrameScan.*`) is attached to that
graph and writes the report. It starts at `--start-time`, or at the
desktop's pair of a calibration reference and Playback start. Where the
reference lies less than the search's length before the recording's end, as
in the line above, the scan wraps: the first pass runs to the recording's
end, the application says `HSTREAM_PLAYER_SCAN status=wrapping
playback_start_ns=N`, makes its graph again, and the second pass runs from
Playback start. A scan says `HSTREAM_PLAYER_FRAME_SCAN observations=K
selected=N report=REPORT` and neither of the run's two records. For a launch
the start-up opens, under one compiled detector, its report is the
launcher's report of the same line, byte for byte: a scan's line is asked
none of Program's questions, and what the two programs would read in two
ways of such a launch the start-up refuses (below).

The scan's gate drops every picture that is no sample, at the detector, so
most of a scan's pairs never reach the sink, and the AMD source keeps its
cameras open until every pair it took has left the graph. The detector's
bin therefore counts the pictures it took and does not hand on
(`amd_sides/GatedPairs.h`), each settled when its push returns, and the
source adds them to the pictures at the sink.

Where the two programs differ:

- The line. The application's names both of the scan's numbers
  (`--stitching-player-scan-interval-ms`,
  `--stitching-player-scan-frame-count`) and says where the scan starts
  once. A line that leaves one out is no line; the launcher takes a missing
  number from the launch's settings. Each is written in plain decimal
  digits: the launcher's option table reads `0500` as 500 and the
  application's, which reads a number in the base it is spelled in, as 320,
  so such a line is no line either. The desktop names both, in plain digits.
  A search's seconds with a fraction the two parsers read differently
  (`-t=4.0000000006`: the launcher's parser cuts it to four seconds, the
  application's reads it to the nanosecond) pass the start-up, and the
  application's own parser then refuses the line (`Invalid player scan
  arguments`), before any game is read.
- What is refused, and when. The application refuses before the game is
  claimed, with status 78 and the game untouched: a game it sees that the
  launch would calibrate first, and saved maps of another canvas width, by
  the game's name and with `Player frame scanning requires a completed
  baseline calibration`; and a launch whose settings turn the model cache
  off, in the launcher's sentence. The launcher ends such a launch behind
  its claim with status 1. A game only the configurator finds stale is ended
  by the application behind the configurator's writes, as on NVIDIA.
- What the application refuses and the launcher scans. Another control
  points' selection than the saved calibration's: the launcher scans and the
  choice does nothing; the application refuses before the claim (`calibrating:
  ...`), because its configurator would take the game for one to calibrate
  again. A scan at another rotation than the game's saved output is of,
  whichever layer names the rotation: the launcher's scan does not ask its
  admission and scans at the angle its resolver reads; in the application
  such a launch would turn the saved output, and its configurator drops the
  saved rink mask once the game is claimed, so the start-up refuses it as a
  scan of a game that would be calibrated first, with the two angles. A
  scan at the rotation the saved output is of is scanned by both, from [unit
  31h](gpu-backend-one-application-plan.md#unit-31h-the-lines-remaining-forms)
  on, and the two reports say one angle, the number the launch's settings
  resolve: the application's scan answers the angle its stitcher is given,
  the stitcher's float written at six significant digits and read back
  (`apps-common/HmStitcherRotation.h`), `17.300000` where the float alone
  prints `17.299999`. And a launch in which a
  layer names one of three settings the two programs read in two places: the
  field mask's two ratios by the mask's own section
  (`pipeline.ds-fieldmask.properties.raise-bbox-center-by-height-ratio`,
  `lower-bbox-bottom-by-height-ratio`), where the launcher's scan reads
  `ice_boundaries` alone, and the detector's component by its section
  (`pipeline.primary-gie.gie-unique-id`), where the launcher's reads the
  inference file's. Each is refused by the key's name (`a player scan whose
  settings name KEY, which the two AMD programs read in two places: ...`);
  a ratio named by `ice_boundaries` is one place to both. What the launcher
  makes of those three settings is by reading: no launch of either program
  has scanned one.
- A cancelled scan ends with status 1 in the application, as on NVIDIA, and
  with 130 in the launcher.
- What a scan leaves in its game. The application's configurator publishes
  the game's settings again at every scan, a cancelled one's too: the
  document as it was, with whether the cameras' optics are frozen
  (`stitching.auto_input_lens_frozen: false`) where the game has no such
  key. The launcher's scan writes no setting. Both renew the game's two
  journals' times and its inventory, and the application's scan the
  settings' file with them.
- The materialization prepares no model and no calibration asset in the
  application, whose shaping has the detector off; the launcher's prepares
  the calibration's assets.

The materialization's line is opened for a game whose calibration is
pending under the line's owner and that saves a frozen frame plan without
its retained frames. The start-up asks the
stitcher's own preconditions before the game is claimed: the owner in the
environment (`HSTREAM_CALIBRATION_INVALIDATION_ID`), which the stitcher
reads, is the line's, the line names the plan's count by one key, and a
reference it names is the plan's. A stitcher has two ways to a plan's
frames, by the scan clock the plan names. For the plan of a scan that
wrapped, which every scan of the present desktop leaves, it captures one
pair as it passes and reads the plan's stills from the recordings, each by
a seek to its keyframe. A plan that names no scan clock, of a scan from a
start time, has its pairs taken from the stream as they pass, through a
source that is fed until the stitcher's selector is complete, and the
selector holds the first pair it is shown to the plan's first: from unit
31h on the line is opened where its stream begins at that pair, which is
where the plan's scan began. The reference the line or the game names has
to be the plan's anchor, or, for an anchor at the recording's beginning,
the launch has to play from there; any other launch of such a plan is
refused by name with the two times, and a clock the stitcher does not know
in the stitcher's sentence. The launch retains the plan's frames, says
`HSTREAM_MATERIALIZATION status=complete selection=FINGERPRINT` and ends
with the calibration still pending. It solves nothing: a solve from the
retained frames is a line of its own, which the launcher runs (`reusing N
retained calibration frame pairs ... without recapture`) and the application
from unit 30e on ([A calibration in the one
application](#a-calibration-in-the-one-application)). The line is the one the
distributed workflow's task writes
without two of its words, the control points' selection among its options
and `--gpu-id`, which the application's AMD start-up refuses on such a
line; that task refuses every GPU stage on a ROCm profile, so no product
path sends the line to an AMD program today.

`AmdPlayerScanCases.py` plays the scan's cases against either program by
its role, on one baseline that the launcher calibrates and both programs
scan, with what each program answers where the two differ:
`amd_player_scan_lifecycle_test` runs it against the launcher and
`amd_player_scan_one_test` against `hstream-cli-one` with the launcher
beside it, report against report, both manual, on a Radeon. They need a
game's two cameras (`HM_GAME_DIR`, `HSTREAM_AMD_TEST_GAME_ID`,
`HSTREAM_AMD_TEST_START_SECONDS`), Hugin's tools and the rink model for the
baseline, one model cache for both programs
(`HSTREAM_AMD_TEST_MODEL_CACHE`) and one directory MIOpen can write;
`HSTREAM_AMD_TEST_KEEP` keeps the baseline for a later run. `amd_player_scan_case_test` holds the cases to a stand-in and
needs no device, and `amd_scan_graph_graph_test` runs the scan's graph on a
Radeon beside the launcher's own scan of the same seconds (manual).
`amd_gated_pairs_test`, `amd_scan_graph_test` and `amd_scan_launch_test`
hold the three new sources without a device, and `amd_scan_text_test` the
words they share with the launcher's and the application's sources. The
cases have one on a second baseline, whose stitched output is turned by
17.3 degrees: scanned at that rotation by a line that names none, with the
two programs' reports the same bytes.

#### An exported job in the one application

From [unit 31g](gpu-backend-one-application-plan.md#unit-31g-the-exported-job)
`hstream-cli-one` runs the job that `hstream-job` exports for a game that
plays: the script starts `hstream-finalize`, which admits a run and starts
the script's line under the run's manifest.

```sh
hstream-job --game-dir GAMES/GAME --runner hstream-cli-one --finalizer hstream-finalize
bash GAMES/GAME/hstream-job.sh < /dev/null
```

The script is given the null device as its standard input: with a terminal
there the job's program is stopped where it sets the terminal's mode for its
keys, in a process group that is not the terminal's foreground group, and the
finalizer waits for it without end
([unit 31g](gpu-backend-one-application-plan.md#unit-31g-terminal)).

The line is Program's line into archives with the job's flag,
`--encode-job`, and the game's saved recipe; a game that saves none gets the
4K copy with the recorded sound from its saved playback start to the
recording's end. The start-up reads the line as the managed run into
archives it already opens. The AMD launcher's parser has no word for the
flag, so the start-up asks it about the line without the flag, and
`amd_sides/JobLaunch.*` refuses by name, before the game is claimed, what
would make the job another launch than that managed run: a sink that is no
file encoder, or none; a Program archive on the panorama's line; a
benchmark's flag, a player scan's words or the frames' materialization
beside the flag; no manifest (`run the script hstream-job exports`); and a
browser's watch (`export the job without --watch-program`).

What the finalizer publishes of the job is what it publishes of the
launcher's managed run of the same line without the flag: the archives are
the same by `amd_sides/ArchivePairs.py`, each with its sidecar, and the
run's recording is published beside them under the game's next number; the
game is left unclaimed and the run's working directory is removed.

With the baseline's settings a game that has saved its scoreboard's corners
draws the board (`rink.scoreboard.display: real`) and reads it where its
rink has a layout (`rink.scoreboard.readings.layout: "@rink"`). A job plays
both, as every line into archives does: the board is in the job's archives
of Program's picture, and a job that reads a board publishes the readings'
timeline with them, `GAME_scoreboard-N.jsonl`, which the launcher's managed
run does not keep. A job whose scoreboard has its own camera is refused by
name before the game is claimed: no launch has played a job with one.

Where the launch draws or reads a board and the game has saved no corners
for it, the shared cropper answers at the job's first picture by the
environment the job runs in, as on the same line without the flag
([unit 31j](gpu-backend-one-application-plan.md#unit-31j-the-jobs-that-are-not-played-yet)).
The exported script neither sets nor unsets the two variables it reads: a
job runs with its caller's.

| The job's environment | At its first picture |
| --- | --- |
| `HSTREAM_PROGRAM_BATCH=1`, a detached run, which the cluster's stage sets for the script it runs | Nobody is asked and nothing is saved: the job plays without a scoreboard |
| `HM_NO_SCOREBOARD=1` | The four zeros that switch the scoreboard off are saved into the game, and the job plays without one |
| Either, with a reading layout in use | The run would end there, so the launch is refused before the game is claimed, in the cropper's sentence |
| Neither | The selector's page opens, and the job waits for its operator for as long as the page lives, thirty minutes. Under the finalizer the page's address is a line of the run's log, `pipeline.log`, whose path the finalizer prints. When the page expires the selector answers the cropper with an error (`Scoreboard selector capability expired`) and the run ends by it; by the code, not run: no launch waited thirty minutes |

So an unattended job is run detached, as the cluster runs it:

```sh
HSTREAM_PROGRAM_BATCH=1 bash GAMES/GAME/hstream-job.sh < /dev/null
```

With neither variable a job waits for its operator for as long as the page
lives, thirty minutes: the shared application's answer on both backends.

A job is played of a game that plays, and of two more
([unit 31j](gpu-backend-one-application-plan.md#unit-31j-the-jobs-that-are-not-played-yet)).
A game that is short of its rink mask alone, where the mask is of a selected
time, as the baseline's is: the application makes the mask first, in passes
of their own that discard, and then plays the job. And a job at a rotation
that is not the saved output's (`--stitch-rotate-degrees` in its recipe): it
turns the saved output as its line does. The stitched-only job plays the
turned panorama and leaves the game without its rink mask, its stitched still
and its scoreboard's corners; Program's job makes the turned output's mask in
passes and plays, and since the turn retires the game's corners it is run
with its board hidden by its recipe
(`pipeline.hmplaycropper.show-scoreboard=0`): with a board in use it would
come to its first picture without corners. With neither variable it would
ask at a page behind the mask's passes, which is refused by name; run
detached or with `HM_NO_SCOREBOARD=1` it is refused by the job's name,
because no job has come to a first picture without corners behind a
calibration. The same holds of a job whose mask is made in passes, of a game
whose board has no corners.

Refused by name before the game is claimed (`an encode job of a game that
would be calibrated first`): a job that would calibrate while a prompt's
variable asks for its prompt (`HSTREAM_RINK_LEVELING_FLOW`,
`HSTREAM_PROJECTION_CROP_FLOW` or `HSTREAM_RINK_MASK_PAINT_FLOW` at `1`,
which a job exported with `--calibration-prompts` keeps: under the finalizer
nobody answers); a job that makes its alignment (a game that is new or
pending, a forced line); a job of a game with a pending view edit, which
would frame the saved alignment again; a job whose rink mask is made in the
graph it asks for, a mask of the first frame, whether the application would
keep that graph or make it again; a job of a game whose rink mask keeps its
frame at another precision than the job stitches at, for which the mask would
be made again; and Program's job of a launch whose settings, in the account's
layer or the game's own, switch the stitcher's own rink mask off
(`pipeline.hmstitcher.private-properties.calibrate-field-mask`): the start-up
sees the mask made and the application would make none. A job that calibrates
and is opened names both tables, as its line without the flag does: the
desktop's own exported job, whose recipe names the settings the main window
writes on every line, is played of a game short of its rink mask and behind
a moved Rotation control
([unit 30n](gpu-backend-one-application-plan.md#unit-30n-the-windows-lines-whole)).
The window writes no rotation's word on a job's line, and the Save that
writes a moved Rotation control into a game, a whole number of degrees,
takes out of the game what depends on the rotation (the stitched output's
name, the mask's frame, the ice's contours, the board's corners), marks the
rink mask owed and removes the masks' files and the stitched still. That
Save leaves the configurator's record of the rotation a saved output was
last dropped for as it was. With no record, or the record of another
rotation, the job's launch is one the configurator finds stale by the
record's rule, a launch that turns; the job's case stages a game with no
record. With the record of the saved rotation, which a Play at that
rotation leaves before the Save, the start-up sees no turn, and the job is
one of a game short of its rink mask. A job under
`HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR` is no line. A
job whose recipe names the two settings the desktop's main window writes on
every line (`stitching.sync_method`,
`pipeline.hmstitcher.properties.high-bit-depth`) is played where its line
without the flag is.

A job whose one encoder is the stitched archive is written on the panorama's
line (`--stitching-calibration-only` `--enable-sinks=ENCODE_STITCHED_FILE`),
and the application plays that too, as a stitched playback into the archive:
it publishes the archive and no recording. The launcher's parser takes no
archive on that line, so the start-up asks it about the line without the flag
and without the stage's word and puts the stage back on what it read; the
outputs' settings and the rink map's that do not resolve, and a container or
a profile that a layer names for the archive's sink and the outputs do not
write, are refused by name, as on Program's line. The published archive is the stitched archive
of the launcher's managed run of Program's line with the same recipe.

Where the recipe turns the rink map on (`output.rink-map`) the job's archive
has the map's panel: the archives' rink map reads the game's directory from
the stitcher's key of the resolved document
(`pipeline.hmstitcher.config-file`), which the configurator writes for every
stage, the panorama's too, whose play tracker is off. The panel is the
shared application's for a stage without a tracker: its install of the map's
players gives every panorama a snapshot of no player, so the panel's last
line says `NO TRACKS - TEAMS UNKNOWN`. The stitched archive of Program's
line is taken before tracking and its frames carry no snapshot: there the
line says `WAITING FOR TRACKS`. So with the map on the two archives are not
the same picture, and the job's is held to the other's by a floor of 35 dB
at the worst picture, between 41.2 dB with both panels drawn and 24.2 dB
without the job's
([the plan](gpu-backend-one-application-plan.md#unit-31g-rink-map)).

What differs from the launcher, and is kept:

- The launcher has no word for `--encode-job`: an exported script that
  names it as its runner ends with `Unknown option --encode-job` and status
  1 before a game is opened, and the finalizer publishes nothing. Without
  the flag the launcher takes the panorama's line into the sink that
  discards or a window alone (`Stitched calibration playback supports the
  RENDER and FAKE sinks`).
- An interrupt sent to the finalizer while a job plays: both programs end
  the run behind the pair they have, and the finalizer counts the run failed
  whatever its program did (status 130): nothing is published, the receipt
  stays `admitted`, and the working directory stays.
- A termination sent to the finalizer (status 143): the launcher cancels,
  with nothing under its archive's name and the game unclaimed. The
  application has no handler for the signal in a playing stage, as on
  NVIDIA: the process dies by it, the working archive stays as far as it was
  written, and its claim stays in the game.
- The rink map's panel on a stitched-only job's archive ends in
  `NO TRACKS - TEAMS UNKNOWN`, the shared application's words for a stage
  that tracks nobody. The launcher plays no such job; the panel on the
  stitched archive of its Program line ends in `WAITING FOR TRACKS`.

`amd_job_one_test` plays the cases on a Radeon against `hstream-cli-one`
with the launcher beside it, and `amd_job_lifecycle_test` against the
launcher on its shared graph: its refusal of the flag, and the control, the
same script without the flag. Both are manual and need a saved game as the
lifecycle tests do, with the exporter, the finalizer and the clip probe,
which the rules name. `amd_job_case_test` holds the cases to a stand-in
program and finalizer with the real exporter and needs no device, and
`amd_job_launch_test` holds the reading of a job's line without a device.

#### The line's remaining forms in the one application

From [unit
31h](gpu-backend-one-application-plan.md#unit-31h-the-lines-remaining-forms)
on, `hstream-cli-one` refuses a form of a launch's line that it does not
take, and that no unit of the plan opens, by the form's own name and with
what to write in its place:

```text
The AMD application does not take the AMD launcher's own stitching benchmark
(--benchmark-stitching): write --benchmark-stitching-only, which measures this
program's graph (hm::application::StartUp)
```

It is one line, the status is 78, and it is said before diagnostics, before
GStreamer and before the game is claimed: the game is as it was. "Does not
yet support" stays the sentence for what a later unit plays.

Named where the start-up reads no playback of a line:

- the launcher's own stitching benchmark, `--benchmark-stitching`;
- fourteen options the NVIDIA application has and the launcher never had
  (`--show-stitching`, `--show-playtracker`, `--headless-render-video`,
  `--ui-preview-realtime`, the INT8 sampler's four, `--web-preview-run-id`,
  `--source-render-window-ids`, `--tiledtext`, `--dump-pipeline-dot`,
  `--gpu-id`, `--input-uri`), each with what a line of this program writes
  for it;
- a letter one of the two option tables does not have: the launcher's `-o`,
  the application's `-p`, `-e`, `-k`, `-x`, `-d` and `-i`;
- a question among other words (`--help`, `--version` and their forms are
  answered where one stands alone);
- what the two tables do not read alike: `--`, a word that is no option,
  letters in a group, a value that begins with a dash as a word of its own,
  a flag given a value, a number that is not plain decimal digits, and the
  game, the sinks or the sources named twice;
- a line that names its game and its sinks and not its sources;
- a benchmark without a time limit;
- a launch of no words.

A word neither option table has is not named: such a line stays "does not
yet support starting a launch: LINE".

Named in the reading of a playback's line, each before the claim:

- the sink that discards beside archives, with a preview or without;
- a structural file named by a name the application does not read as YAML;
- what the application would end the launch for itself, once it has started
  or holds the game: `pipeline.application.complete-configuration` taken
  back, a memory profile that is none, two tiles with a batch size that is
  not two, the video converter by an option, a clip that ends at or before
  the launch's start or outlasts its time limit, a pace given as `1` or `0`
  (`playback.realtime`: the application's reader takes `true` and `false`),
  and the sample application's tiled display on Program's line;
- output settings the launcher's resolver of Program's output refuses (a
  `video_out` size that is odd, a tone outside its range, a
  `runtime.amd.output.keyframe_interval` that is no positive number), on
  every line the launcher's main asks that resolver of: Program's and the
  panorama's. The application reads none of those on a stitched playback
  into the sink that discards and would play it; such a line is refused
  all the same, as the launcher's main refuses it. A scan's line and a
  detection benchmark's are not asked;
- the cropper's own property maps for its crop and its size, on Program's
  line; the output's rink map by settings that do not resolve, on a line
  that is not Program's; and the stitcher's own preview sink
  (`pipeline.hmstitcher.ui-preview`).

**The configuration's root.** `HM_CONFIG_ROOT` names the configuration's
directory to both programs, and the desktop names it to every runner it
starts, beside the `-c` file it writes. Where the variable names the
application's own directory, by the directory's identity (a link to it is
that directory), nothing more is asked and no directory is opened:
installed, the root and the `-c` file are in `/opt/hstream/configs`; in a
build tree the root is usually the execution root's `configs`, a link to
the source tree's directory. A root that is another directory is taken
where it is a view of the application's own:

1. every file under the root, its directories walked and its links
   followed, is the program's own file of that name, by the file's
   identity. One that is another file, or that the program's own directory
   does not hold, is refused by that file's name;
2. `baseline.yaml` and `ds_hockey_app_config.yaml` stand under the root;
3. on a line that names no structural file, every file of the program's own
   directory stands under the root too: one that is missing is refused by
   its name.

A desktop under the build tool's test runner has such a root: its runfiles'
`configs`, links to the part of the program's files that the test's data
name, with a `-c` that is the file of that directory. Its line is opened.
Rule 3 is for a line written by hand: without a structural file named the
application looks a setting's relative reference up in its own directory
first, where the start-up's reading looks in the root, so the root may then
lack none of the program's files. The walk is bounded: a directory is read
once, so a link that leads back to one is refused by its name, and a root
holds at most 2,048 entries. A launch pays nothing where no root is named
or the root is the program's own directory, and one walk of the root
otherwise. The refusal says what to do, for a desktop as for a launch by
hand: "a configuration root whose FILE is another file than this program's
own (HM_CONFIG_ROOT): start the desktop or the launch with
HM_CONFIG_ROOT=DIRECTORY, this program's own directory". Where nothing
names the root it is found from the program's own place, by the files, and
the structural file's identity is asked alone.

What the unit opens:

- `-f`, the forced calibration's letter, as a word of its own: the line is
  what `--force-reconfigure` makes it. What a forced line then meets is the
  game's. On Program's line a forced calibration retires the scoreboard's
  corners, and the launch asks for them at its first picture. A game whose
  settings hold a frame plan with a reference to retained frames that are
  not there, as a copy of a game's saved state can be, is refused before
  the claim (`a solve from a saved frame plan that the stitcher refuses
  where it starts: GAME: The selected frame inputs were previously retained
  but are now missing`).
- `--show-scaled=R` with R above nought, on the panorama's line with the
  render sink. The desktop writes it, beside `--show`, in Stitching
  Calibration mode with Render on where it embeds no window. The
  application's configurator writes the render sink's size for the ratio, R
  times the larger camera's picture and fitted to the panorama's shape, and
  the stitched monitor has that size in place of the one the desktop's
  preview bounds allow. The launcher sizes its window by the same rule.
  Under the desktop's windows both programs pass the ratio by. R of nought,
  a ratio that is no number above nought, and the option on any other line
  are named. On a launch that calibrates in a graph the application keeps
  the window is refused by name
  ([outputs on a graph that calibrates](#outputs-on-a-graph-that-calibrates)).
- A launch under `HSTREAM_AMD_PROGRAM_RUNNER`. The variable chooses between
  the launcher's two Program graphs, and the launcher refuses a word that
  names neither. The application has one graph: it plays under every value
  and says `AMD session: HSTREAM_AMD_PROGRAM_RUNNER=VALUE is ignored: this
  program has one Program graph.`
- The materialization of a frame plan that names no scan clock, and the
  player scan of a turned output: [the player scan in the one
  application](#the-player-scan-in-the-one-application) has both.

**The cameras.** A game's Left and Right are saved with the offsets its
cameras were synchronized to. Roles that were inferred expire: at every
start for a game whose cameras stand in directories of their own (`cam1`,
`cam2`), and for a game of two cameras in its root while its calibration is
stale from its input. A record of what the roles were inferred and
synchronized from keeps them (`game.stitching.source_identity`: the
recordings, each camera's start and flips, the synchronization method, the
rink model and the offsets). Where the record is not there or no longer
describes the launch, the application removes the saved roles and offsets
once it holds the game, infers the roles with the rink model, synchronizes
again and records what it found. The launcher reads no record and plays
what is saved. The start-up asks the stitching library's own question
(`generated_camera_roles_expired`) before the claim and writes nothing
(`amd_sides/CameraRoles.*`). Where the cameras would be found again, a
detection benchmark, a player scan and a materialization are refused by the
game's name, with what to do first (play the game once on the panorama's
line or into the sink that discards); every other line goes on, and the
places of a calibration's frames, which are counted behind the saved
offsets, are not asked.

**A job's line.** [The exported
job](#an-exported-job-in-the-one-application) holds one flag more,
`--encode-job`, and is asked each of these forms as the same line without
the flag is: the form's name answers, in the same words. The job's own
refusal answers where the start-up asks it first: the sink that discards
beside archives and a benchmark's flag, which the job's question reads from
the line's words ahead of the launcher's reading; `-f`, which makes a job
that calibrates; and the rink map's settings of the stitched-only job, which
draws the map on its archive. A job under the launcher's runner variable is
played, and a job of a game whose cameras the application would find again
goes on as its line without the flag does. [The
plan](gpu-backend-one-application-plan.md#unit-31h-a-jobs-line) has the
table.

Against the launcher, each a difference between the two AMD programs that
stays:

| | the AMD launcher | the one application |
| --- | --- | --- |
| an option or a letter of the NVIDIA application's alone | its parser turns the line down | named, with what to write |
| `--benchmark-stitching` | its own loop over raw pairs | named: `--benchmark-stitching-only` measures the application's graph |
| a question among other words | answers a help word (`--help`, `-h`, `-?`, `--help-all`) with its option table; its parser turns the other six question words down as options it does not know | named: ask it alone |
| the launcher's own letter for a launch's options, `-o` | plays | named: write `--options=KEY=VALUE` |
| the end of the options (`--`) behind them, a value that begins with a dash as a word of its own, a flag given a value, a number with a nought before it, the game named twice | plays, each read in its parser's own way | named |
| a structural file of the launch's own (`-c FILE`) | plays | refused, in words that stood before |
| a line without its sources | plays the saved cameras | named |
| the sink that discards beside archives | plays | named |
| the cropper's own maps, the stitcher's own preview sink, the rink map's settings on a line that is not Program's | plays | named |
| a configuration that is not completed, two tiles with another batch size, the converter by an option, the tiled display | plays | named |
| `playback.realtime` given as `1` or `0` | plays at that pace | named: write `true` or `false` |
| a benchmark whose duration is a clip's end | runs its own benchmark to that end | named: write `--time-limit=SECONDS` |
| a clip that ends at or before the launch's start, a time limit shorter than the clip | its main ends the launch, status 1, once it has read the game's settings and before it claims the game: a journal's time moves | named, status 78, the game as it was |
| a memory profile that is none | its main ends the launch, status 1, once it holds the game: a journal's time moves, and the time of the state's directory, by the claim it takes and gives back | named, status 78, the game as it was |
| a preview and the sink that discards beside a detector that passes frames by | its main ends the launch once it holds the game, the same way | refused before the claim, in words that stood before |
| `--show-scaled=0` | plays into no window | named: write `--enable-sinks=FAKE` |
| `--show-scaled` on the panorama's line without the render sink | plays | named: write `--enable-sinks=RENDER` beside it |
| `HSTREAM_AMD_PROGRAM_RUNNER` | chooses its graph; refuses another word | plays; says one line |
| `HM_CONFIG_ROOT` naming a copy of the configuration's directory, or links to a part of it on a line that names no structural file | plays | refused by the name of the first file that is another, or that is missing |
| `HM_CONFIG_ROOT` naming links to the program's files where the line names the root's structural file, or a whole tree of links | plays | plays |
| a game of camera directories whose record names another synchronization method than the launch's settings resolve | plays the saved roles and offsets | infers the roles and synchronizes again, once, and records the method: about 35 s more at that launch's start on the Radeon RX 9060 XT |
| the stitching benchmark of such a game | (its own benchmark) | infers and synchronizes in memory at every such launch, about 24 s of its start on the same card, and writes nothing of the cameras |
| a detection benchmark, a player scan or a materialization of such a game | plays | refused by the game's name |
| the same three lines of a game with inferred roles under a rink model named by hand (`HM_RINK_ONNX_MODEL`) | plays | refused: no record can hold such a model's name |

`AmdLineFormCases.py` launches each form once as a person could write it,
against either program by its role, and holds each program to its own
answer, the game as it was to every path's time, a directory's among them;
it also plays a launch under the runner's variable, the forced
calibration's letter, a configuration root that is a view of the program's
own directory, and the panorama's scaled window, whose size it reads
without a display at two ratios. The application's window is read where
its preview is captured, and the application saves a captured picture at
no more than 1600 by 900, so the two ratios are a fifth and a tenth. `amd_line_form_lifecycle_test` runs it
against the launcher and `amd_line_form_one_test` against `hstream-cli-one`,
both manual, on a Radeon; they need a saved, calibrated game
(`HM_GAME_DIR`, `HSTREAM_AMD_TEST_GAME_ID`, `HSTREAM_AMD_TEST_START_SECONDS`),
Hugin's tools for the forced calibration and one directory MIOpen can
write. `amd_line_form_case_test` holds the cases to a stand-in and needs no
device. `amd_launch_forms_test`, `amd_launch_forms_game_test` and
`amd_camera_roles_test` hold the questions without a device, and
`amd_playing_sides_test` asks the start-up for each as `main` asks it.
`amd_sides/LineForms.py` is the reading of a line's words in Python, which
`one_application_launch_test` holds to the built program.

## Hardware evidence

On the RX 9060 XT (`gfx1200`, ROCm 6.4.1), the shared portable suite passes.
Pose preprocessing reports zero error against OpenCV; the additional sixteen
Pillow jersey crops have zero pixel mismatches and zero normalized error.
Overlay checks cover RGBA8, RGB10A2, I420, P010, clipping, row padding, guard
bytes, bounded uploads, and asynchronous ownership. Highlights cover
transparent/opaque texels, premultiplied interpolation and invalid arguments.
HIP validation uses an intentionally nonexistent `CUDA_PATH`; overlay and
stitching binaries load no CUDA, TensorRT or DeepStream libraries.

ZLUDA v6 (`3fe12063`) initializes this GPU and creates a CUDA context. Calling
the installed NVIDIA decoder's `cuvidGetDecoderCaps` for HEVC then returns 101
(`CUDA_ERROR_INVALID_DEVICE`). Substituting `libcuda` does not make the current
video graph usable. ZLUDA is not a dependency of this native HIP implementation.
AMD VA-API independently reports H.264, HEVC/Main10 and AV1 decode/encode
capabilities on this machine; codec capabilities do not validate the missing
surface integration.

## Program pixels and output

`src/libs/program/` now owns the existing crop geometry, inverse rotation,
shadow lift and exposure. The NVIDIA adapter delegates to the same kernel
compiled by NVCC or HIP. Its x/output-width sampling and disabled-tone
rounding behavior are retained. An axis reducing by 1.75x or more is area
averaged (see below); every other axis still takes one bilinear tap. That
shrinks the transparent-black border rather than fading it: a pixel with at
least one tap inside the source keeps full brightness and alpha, so the
opaque region grows by up to 0.375 of an output pixel across an
axis-aligned source edge, and up to sqrt(2) times that at a corner or under
the fixed-edge rotation. Detector and Program
sampling share GPU image descriptors and RGB/NV12/P010 conversion; descriptors
validate dimensions, pitch, alignment and address overflow before submission.

Program can write RGBA, RGB or gray pixels, or directly produce NV12/P010.
The YUV path retains floating-point samples through tone evaluation, quantizes
once and averages chroma over each 2x2 output block. Output caps must specify
centered chroma. Matrix/range are explicit; the caller must preserve source
primaries and transfer or convert them separately. HDR is rejected by the VA
adapter. Eight YUV format/range/matrix cases and twenty-one packed-output
format/rotation/tone cases compare against scalar pixel references, and
thirty minifying-crop cases check hand-derived means, and registration and
tap counts against scalar references, with edge coverage either side. The
ratio has to be chosen for the latter: at an integer one several tap counts
land back on half-integer source positions and read the same value.

`VaOutputPool` creates bounded linear VA-owned DMA-BUF buffers on the selected
HIP device's PCI render node. Acquisition is nonblocking when downstream owns
all buffers. Import an exclusively owned output through `VaHipFrame`, submit
the crop, and complete its stream before handing the original buffer to encode
or GL. The pool and kernel never map video to CPU memory. Tests also retain an
output buffer beyond pool destruction and import it successfully.

The NV12/H.264 and P010/HEVC output tests each encode/decode 32 alternating crops
at 25 fps. They check pixels, exact content times through the encoder's shifted
segment, EOS and bounded pool reuse. This uses an integral nanosecond frame
period; a separate 30 fps probe showed the parser accumulating sub-nanosecond
frame-period truncation (1 ns by frame 3), not lost frames. Pixel readback is
limited to the synthetic 384x192 test output.

The two headless preview tests feed those buffers through
`glupload -> glcolorconvert -> GLMemory` on the HIP device's EGL/GBM display.
They inspect four synthetic framebuffer bytes and reach EOS. These tests qualify
the GL memory handoff, not desktop embedding, resize, pause or tab behavior.
`make test-amd-video` includes both encode and preview cases.

GStreamer 1.24.2's VA format table advertises RGBA as DRM `RA24`, while the
allocated surface exports the correct `AB24` layout. Direct YUV output avoids
that RGB VPP negotiation bug and its extra conversion pass without patching
the RGB format table. The private VA build above is still required for descriptor
cleanup and Main10 signaling. The canonical render-node path
is also required: VA factories compare their path with the context verbatim,
so passing a PCI symlink alias can trigger an error while starting elements.

These tests qualify components. The CLI integration described below composes
raw-camera pairing/stitching and saved Program startup. Later sections describe
model caching and desktop Program routing. Additional preview channels for
the default runner and installed runtime discovery remain pending; the opt-in
streaming runner's channels are described with it below.


## Raw-camera Program qualification

`//src/libs/program:hip_program_fixture` composes two hardware HEVC readers,
linear P010 imports, HIP conversion/stitching, MIGraphX detection, saved rink
pruning, native tracking/camera policy, Program crop and HEVC/MP4 output. Its
arguments are:

```
GAME MODEL INFER_YAML CAMERA_YAML LEFT RIGHT LEFT_SECONDS RIGHT_SECONDS FRAMES
MODEL_WIDTH MODEL_HEIGHT OUTPUT_WIDTH OUTPUT_HEIGHT OUTPUT_MP4
```

It consumes an existing reviewed, unrotated calibration and explicit raw chapter
paths/seek times. Input pairs must remain within half a frame after their explicit
seek offsets. It checks the current Hugin/output generation, loads maps through
the existing locked/pinned artifact snapshot, and requires the saved rink mask
in that exact geometry. It refuses an existing output file. This is a hardware
qualifier with explicit test tuning, not a replacement application runner: it
has no chapter transitions, audio, user configuration mapping, seek commands,
archive publication, or desktop integration.

The streaming stereo graph can feed the portable `hmstitcher` plugin with
reviewed saved calibration. Its hardware test checks mixed source geometry,
both VA decode depths, output pixels and the retained output pool through
seeks. The default runner still selects its own stitch stage; the launches the
CLI gives the shared graph run this plugin.

`ConfigureStitchingCore` exposes the shared CPU control plane without NVIDIA
surfaces. The shared `ConfigureStitching` surface adapter reads and writes
lazy, bounded calibration snapshots on CUDA and HIP after validation. Its
GPU test checks tight and padded RGBA8 and RGB10A2 rows, including BT.709
and BT.2020. Both backends share artifact locking, generation and publication.
`StatusMacros` and `utils_base` no longer pull GPU headers into CPU callers.
On AMD, optional scoreboard still suggestions use the installed ONNX CPU
provider; that path is separate from production video inference.

`gpu/ConvertImage` writes every decoded pixel, including image edges, into IEEE
binary16 RGBA in the panorama engine's 0–255 units. Detection and Program crop
sample this format directly. No intermediate 8-bit frame or GPU-to-CPU copy is
needed. Seven source formats, pitch/tail guards, odd and single-pixel dimensions,
overlap rejection and half-float detector/crop numerics pass on HIP and CUDA.

The installed GStreamer 1.24.2 VA encoder omits color and chroma-location fields
from HEVC VUI. Container color tags alone do not fix readers that prioritize the
bitstream. `program/EncodedColorimetry` applies libavcodec's H.264/HEVC metadata
bitstream filters before parsing/muxing. It preserves the actual encoder input's
range, matrix, transfer and primaries and marks centered output chroma. Only
bounded compressed access-unit bytes are copied on the CPU; there is no video
decoding, pixel readback or re-encoding. Hardware tests independently parse the
resulting SPS and compare every encoded slice payload and timestamp before and
after the filter. Invalid caps, unknown color, malformed packets and packet-bound
violations fail with a bus error.

On RX 9060 XT, the `vegas-calheat-1` raw 7680×4320 camera pair at 60 seconds produced
120 frames through a validated **15632×4100** panorama and a **3840×2160 Main10**
Program export. There were 2,382 confirmed track observations and 119 camera-led
crops after the initial frame, whose box is the output-aspect fallback. The warmed loop took **9.40 seconds**
for 2.002 seconds of source video, excluding model preparation. This configuration
is not real-time. That number predates area-averaged minification. Only the
initial frame, whose box is the output-aspect fallback at 7289x4100 rather
than a recorded follower or the literal canvas, is pinned at 1.90x per axis
and certainly averaged;
the other 119 crop to the recorded follower box, so whether they cross the
1.75x threshold depends on the camera's zoom and is not recorded here. The
upper bound, if every frame averaged, is 120 x 0.66 ms = 0.08 s, under 1% of
the 9.40 s. The figure has not been re-measured end to end. `ffprobe` verifies all 120 frames, 60000/1001 fps, centered chroma
and full-range BT.709 matching the raw inputs. Bounded offline thumbnails were
inspected after export; the processing loop never reads video back.

The CLI and desktop now compose these components with cached model preparation,
audio and managed archives. The CLI also prepares fresh alignment and ice masks on AMD.

The models that calibration and the desktop run through ONNX Runtime run on the
CPU in a ROCm build. The runtime both builds link has a CUDA provider and a CPU
one, and none for an AMD GPU. `onnx/Session` serves a session asked for on the
GPU from the CPU there, with the CPU's graph where its caller names one, and
prints `HSTREAM_ONNX_FALLBACK provider=cpu reason=no-amd-provider`. It does not
probe or load CUDA from an AMD process. The rink model behind camera
orientation and the ice mask, and the neural matchers, ask for the GPU by
default. With either `cuda` or `cpu` selected, ROCm calibration provisions
and loads only the CPU SuperPoint graph. A saved generation retains its
requested provider. `HM_FEATURE_MATCHER_CPU_ONNX_MODEL` selects an explicit
CPU graph and takes precedence over `HM_FEATURE_MATCHER_ONNX_MODEL`.
On the 8K reference camera pair, the 1K SuperPoint smoke test requested
`cuda` with only the stock CPU matcher graph installed. It accepted 247
matches and selected 32 control points.

### AMD stitching calibration graph

The AMD calibration graph runs the shared `hmstitcher` on pairs from the
VA stereo source. It can solve alignment alone, solve and generate an
automatic ice mask, seek for a timed ice mask after alignment, or capture the
selected frames of a frozen plan and solve nothing
(`--stitching-materialize-selected-frames`). Each pass
validates the stitcher's completion record against its run and the saved
invalidation and output generations before returning.

The manual `//src/libs/program:amd_calibration_graph_test` ran on the Radeon
780M and RX 9060 XT with the same multi-chapter recording. It started from
empty artifact directories with camera roles and offsets supplied, calibrated
at 270 seconds, and captured the timed mask one second before the synchronized
end (5,246,457,837,505 ns). The stored camera filenames and both source
timestamps matched the VA reader's first pair at that position. A second
fresh solve produced an automatic mask. The test also covers a superseded
owner, EOS with the completion message withheld, and cancellation. It reads
`HSTREAM_AMD_TEST_GAME_ID`, `HSTREAM_AMD_TEST_START_SECONDS` and
`HSTREAM_AMD_TEST_RENDER_NODE` from the test environment and uses the normal
`HM_GAME_DIR`, `HM_CONFIG_ROOT` and private GStreamer runtime.

Normal AMD Play can start with just the two cameras' chapters. It assigns Left and
Right, synchronizes the playlists, reserves the calibration, generates the maps and
ice mask, then starts Program in the same process. The first output frame confirms
the playback restart, or the opening of the scoreboard selector where the
Program that follows draws or reads a scoreboard without saved corners
([Scoreboard selection on AMD](#scoreboard-selection-on-amd)). A private 14-chapter game on the Radeon 780M produced 15
Program frames and 130 tracked-player observations with a 2,048-pixel canvas
limit. The same `amd_one_pass_calibration_test` passed on the RX 9060 XT. Its
first launches disable the scoreboard overlay because the fresh game has no
reviewed polygon. Two later ones turn it on and play on the shared graph: one
answers the selector at its first picture, and one plays with nobody to answer.
With telemetry selected and every video archive disabled, the test checks the
announced SQLite path and game ID, one row per output frame, the tracked-player
observation count and the absence of a video file. Desktop Play on the Radeon
780M also published a database with 16 frames and 180 observations in this mode.
Ordinary Play also regenerated a timed mask after its requested time moved from
one to two seconds before the end, while retaining the same alignment generation.
A separate mask pass loads the Hugin generation selected by its alignment. If the
maps change under the same owner, the pass stops before publishing the mask.
When calibration restarts playback, it carries the synchronized camera fingerprint
and Hugin generation into the new reader and map load. The streaming stitcher
checks the maps it loads during caps negotiation, before emitting a panorama to
either the Program or the stitched archive branch. An edit to the saved
chapters or offsets during restart stops playback before the first frame. Program also
checks the selected mask frame and PNG when it loads the mask for playback.
A pass that makes a new mask fingerprints the PNG bytes it writes and the frame
metadata it publishes. The graph checks that fingerprint when it receives completion.
Replacing either one under the same camera and map generation stops the restart.

`--stitching-calibration-only` instead opens continuous Stitched playback and
skips detection. Add `--stitching-calibration-with-ice-mask` to generate the ice
mask for that run. In the real Qt test a saved alignment with a pending rink mask
reopened in the embedded Stitched surface, retained its maps, and stopped normally
after 121 frames. The game recorded the optional mask as omitted. A separate
CLI run reopened the same kind of preview with its mask model unavailable. The AMD render
test covers source selection and display scaling. The saved-calibration Qt seek
test verifies the displayed frame after each jump with the
[diagnostic frame capture](#diagnostic-preview-frame-capture). It plays at
normal speed with sound, and what it does on AMD depends on the sound device.
On the two it was run on, which take the track's sample rate, it passes since
the three later changes named below. A device of another rate still makes
every paced picture wait for the next pair's audio
([Program audio on AMD](#program-audio-on-amd)), and the check was not run on
one.
Every AMD run of it that verified a picture after a jump had the runner's
previews offscreen (`HSTREAM_AMD_PREVIEW_OFFSCREEN=1`). It was started four
times in a window under Xvfb and got past its first stage, the pictures at
the start, in none; a window was not tried with a sound device that keeps
time. With sound to the system's default
device, which on both hosts is PipeWire's dummy output and keeps time, it
passes on both GPUs, in 21 s on the RX 9060 XT and 24 s on
the Radeon 780M: advancing pictures at the start, after a forward jump and
after a backward jump, two jumps queued during Pause, one seek at Resume
with advancing pictures behind it, and an ordinary Stop. It passed in both
of its runs on each GPU. On the 780M a run could then end at a capture
straight behind a seek, where the command reaches the runner before the new
place's second pair: [the capture's wait](#diagnostic-preview-frame-capture)
has why, and what removed it on a sound device that takes the track's sample
rate.
With sound to ALSA's null device, which keeps no time, the check finished on
neither GPU in the runs made for this capture. On the RX 9060 XT the pictures
at the start and after both jumps verified, and Resume ended the runner with
`Program audio device refused resume`. At `599f93a0c` each of the three
places gave a first picture and then the one a second in. With the preview's
sink as the capture's change left it, the start gave the pictures 16.7 ms and 617 ms in, and
each jump a first picture and the one 1.001 s in. On the Radeon 780M, at
`599f93a0c`, the start verified, and after the forward jump the preview
stood at the new place's first picture for the 10.5 s the check looked; the
null device was not tried there with that sink. Neither stop was
in the capture. The paced preview dropped a picture that came late, and with
a device that keeps no time every picture is late; it keeps late pictures
since (Related PR:
https://github.com/cjolivier01/HockeyMONStream/pull/690). The refused resume
was ended by a change of its own (Related PR:
https://github.com/cjolivier01/HockeyMONStream/pull/693). With those two and
the audio that covers each picture (Related PR:
https://github.com/cjolivier01/HockeyMONStream/pull/695) on master's code, the
check passed with the null device on both GPUs, 4 of 4 runs on each, the
previews offscreen. The same test
passes on the RTX 4090.
Calibration-only playback currently accepts RENDER and FAKE. Selecting the Stitched
archive in the desktop prevents that launch. Stitched archive output in this
mode remains open. A rotation during Play is the shared graph's
([Rotation during Play](#rotation-during-play)); the default runner has none.
The scoreboard's corners are chosen while Program plays:
[Scoreboard selection on AMD](#scoreboard-selection-on-amd).

Stitched playback stitches in high bit depth whatever the sources are, and its
stitcher applies the tone to the panorama. Where a scoreboard reading layout is
in use and the game's corners were saved for the output this playback
stitches, it gives the stitcher those corners as `scoreboard-ungraded-polygon`
and the board keeps the cameras' tones, as in the NVIDIA stitched-only stage.
The Stitched preview and the layout editor's frame then show the board a
Program run reads. That output is turned by the launch's rotation, as the
streaming runner's Program is, so corners saved for one belong to the other.
Corners saved for another output, at another rotation or from another
calibration, leave the board toned here. Scoreboard settings a Program run
refuses also leave it toned, and do not stop playback. The corners follow the
launch's rotation in the stitcher's settings and hold for that rotation. A
[rotation during the playback](#rotation-during-play) gives the stitcher an
epoch whose frames carry the turned output's own corners, none: the turned
picture is toned whole.

A Qt Save on a private, completed 14-chapter recording requested a −1.25°
pitch adjustment. The shipped CLI applied the saved edit on the Radeon 780M
and RX 9060 XT. Both runs kept all 159 control points, the input project and
both camera stills, generated new maps, completed the requested generation
and played 15 Stitched frames. The two hosts produced different canvases
from the same input and edit. With Hugin 2025.0.1 the 780M produced 1907×608,
and with Hugin 2023.0.0 the RX 9060 XT produced 1923×602. Replaying the same
PTO and arguments directly through each host's `pano_modify` reproduced the
difference three times without running either GPU graph. Before HStream applied
the 2048-pixel limit, the tool selected 17597×5227 on the first host and
17440×5129 on the second. Running the RX 9060 XT host's exact `pano_modify`
binary and libraries on the 780M reproduced the 1923×602 result. The RTX 4090
also applied the saved edit and restarted playback with Hugin 2023.0.0.
Both PTO files, all six mapping TIFFs and the seam PNG matched byte for byte
across all three GPUs with the matched tool.

On the same completed game, Qt saved a change from General Panini to
Cylindrical. Auto FOV changed the stored horizontal field of view from 195°
to 180° and retained the −1.25° pitch and full crop. The two Radeons and
RTX 4090 retained all 159 control points and produced the same 2,043×811
canvas with Hugin 2023.0.0. Both PTOs, all six map TIFFs, the seam PNG and
the rendered panorama TIFF matched byte for byte. With a one-second limit,
each Radeon played 60 Stitched frames. The NVIDIA video sink rendered 63
and dropped zero.

Qt then switched off Auto FOV and saved a fixed 150° horizontal field of
view on the cylindrical recording. All three hosts retained the 159 control
points and produced the same 2,047×1,114 panorama. The two project files, six
maps, seam, panorama and both input stills matched byte for byte and kept
their hashes through a second Stitched playback. Each Radeon played 60 frames
in one second. The NVIDIA sink rendered 62 and dropped zero. The two counts
differ because the NVIDIA runner then let the pairs in its graph follow the
one that reached the limit. The sink counts were not taken again. The
archives of a bounded run now hold the same frames on both backends
([which frames a bounded run holds](gpu-backend-parity-design.md#which-frames-a-bounded-run-holds)).
The other saved-view edits follow.

### Saved-view edits on AMD

A saved view is the panorama's projection and its parameters, the projection
framing (the field of view, the canvas, the crop and the three leveling
angles) and the width limit. On a completed NONA calibration Save Preset
stages a change of any of them as a pending reframe, and the next Play
regenerates the view from the saved alignment
([design](preserve-stitching-alignment-design.md)). Every edit of that kind
that the Projection and Rink tabs of the Stitched controls offer was made
through its control, saved and played on the RX 9060 XT, the Radeon 780M and
the RTX 4090. The desktop's opt-in case `HSTREAM_UI_E2E_VIEW_EDIT` drove
them, offscreen and with the fake sink
([what it does](hstream-ui-e2e-testing.md)).

The game is a private copy of a completed 14-chapter recording from two
7,680×4,320 cameras, whose solve pooled 798 control points from four frame
pairs. Unless its row says otherwise, an edit starts from one set of files,
the same on every host: the game's view under a 2,048-pixel width limit with
the full canvas. Each host also made that start itself, with the two edits
that head the width and crop rows. The rows that end in "again" start from
the row before them, and the last width row from the first one's result. All
three hosts ran Hugin 2023.0.0: ripper and monster their installed tools, and
rocky, whose own are 2025.0.1, a copy of them named through `HM_PANO_MODIFY`
and the other tool variables. That is true of every tool that wrote a
compared file. The Adjust crop editor's own preview takes `pano_modify` and
`nona` from the `PATH` and not from those variables, which by the code and
the hosts' `PATH` was Hugin 2025.0.1 on rocky and a 2024.0.1 build in
`/usr/local/bin` on monster and ripper. The crop it saves is the typed trims,
the same on the three hosts.

On each of the three hosts, for every row of the table, Save logged "Saved
view changes will reuse the existing stitching alignment" and left the
calibration `pending` from `canvas` with its reframe request. Play ran the
`canvas` and `projection` stages and no stage of the solver, with
`pano_modify` and neither `pto_gen` nor `autooptimiser`. It kept the 798
control points, the lens lines, the input project and both camera stills,
wrote a new optimized project, six maps, seam, panorama and canvas
provenance, completed the calibration and played a second of Stitched
playback. The last two columns count how many of thirteen files have the RTX
4090's SHA-256: the two projects, the six maps, the seam, the panorama, the
two stills and the canvas provenance. Where the count is nine or ten, the
others are `nona`'s two remapped pictures, the panorama and, in the nines,
the seam.

| Edit | Rendered by | Canvas | RX 9060 XT | Radeon 780M |
| --- | --- | --- | --- | --- |
| Panorama projection: Rectilinear | nona, enblend | 2,047×37 | 10 of 13 | 10 of 13 |
| Panorama projection: Cylindrical | in process | 1,997×1,388 | 13 of 13 | 13 of 13 |
| Panorama projection: Equirectangular | in process | 1,998×860 | 13 of 13 | 13 of 13 |
| Panorama projection: Full-frame fisheye | nona, enblend | 1,910×1,012 | 9 of 13 | 9 of 13 |
| Panorama projection: Stereographic | in process | 1,834×748 | 13 of 13 | 13 of 13 |
| Panorama projection: Mercator | in process | 1,997×1,060 | 13 of 13 | 13 of 13 |
| Panorama projection: Transverse Mercator | in process | 2,047×424 | 13 of 13 | 13 of 13 |
| Panorama projection: Sinusoidal | in process | 1,931×860 | 13 of 13 | 13 of 13 |
| Panorama projection: Lambert cylindrical equal-area | in process | 1,997×732 | 13 of 13 | 13 of 13 |
| Panorama projection: Lambert azimuthal equal-area | nona, enblend | 1,945×1,092 | 9 of 13 | 9 of 13 |
| Panorama projection: Albers equal-area conic | nona, enblend | 1,308×576 | 9 of 13 | 9 of 13 |
| Panorama projection: Miller cylindrical | in process | 1,997×969 | 13 of 13 | 13 of 13 |
| Panorama projection: Panini | in process | 1,942×970 | 13 of 13 | 13 of 13 |
| Panorama projection: Architectural | in process | 1,997×760 | 13 of 13 | 13 of 13 |
| Panorama projection: Orthographic | nona, enblend | 2,047×1,484 | 9 of 13 | 9 of 13 |
| Panorama projection: Equisolid | nona, enblend | 1,945×1,114 | 9 of 13 | 9 of 13 |
| Panorama projection: Equirectangular Panini | in process | 1,943×1,025 | 13 of 13 | 13 of 13 |
| Panorama projection: Biplane | nona, enblend | 215×40 | 10 of 13 | 10 of 13 |
| Panorama projection: Triplane | nona, enblend | 1,933×1,076 | 9 of 13 | 9 of 13 |
| Panorama projection: Thoby | nona, enblend | 1,990×1,263 | 9 of 13 | 9 of 13 |
| Panorama projection: Hammer-Aitoff | in process | 1,946×881 | 13 of 13 | 13 of 13 |
| General Panini, compression 100 to 70 | in process | 2,047×462 | 13 of 13 | 13 of 13 |
| General Panini, top squeeze 20 and bottom squeeze −20 | nona, enblend | 1,945×1,328 | 9 of 13 | 9 of 13 |
| Albers equal-area conic, parallels 10° and 50° | nona, enblend | 1,376×565 | 9 of 13 | 9 of 13 |
| Biplane, angle 60° with rounded corners | in process | 1,482×254 | 13 of 13 | 13 of 13 |
| Triplane, angle 45° | nona, enblend | 1,854×783 | 9 of 13 | 9 of 13 |
| Fit panorama to camera coverage off, Panorama horizontal FOV 150° | in process | 2,047×2,044 | 13 of 13 | 13 of 13 |
| Fit panorama to camera coverage on again | in process | 1,942×1,025 | 13 of 13 | 13 of 13 |
| Max stitched width, Auto to 2048 (the game's manual crop kept) | in process | 1,089×291 | 13 of 13 | 13 of 13 |
| Max stitched width, 2048 to 1536 | in process | 1,456×768 | 13 of 13 | 13 of 13 |
| Max stitched width, 2048 to 3072 | in process | 2,914×1,537 | 13 of 13 | 13 of 13 |
| Max stitched width, 2048 to Auto | in process | 11,932×3,186 | 13 of 13 | 13 of 13 |
| Adjust crop: Full canvas | in process | 1,942×1,025 | 13 of 13 | 13 of 13 |
| Adjust crop: Manual, 10%, 12%, 20% and 25% trimmed from the left, right, top and bottom | in process | 1,596×693 | 13 of 13 | 13 of 13 |
| Auto crop to ice and scoreboard on | nona, enblend | 2,047×1,328 | 9 of 13 | 9 of 13 |
| Auto crop to ice and scoreboard off again | in process | 1,942×1,025 | 13 of 13 | 13 of 13 |
| Rink pitch, −33.968° to −30° | in process | 1,946×961 | 13 of 13 | 13 of 13 |
| Rink roll, 4.298° to 2.5° | in process | 1,981×1,016 | 13 of 13 | 13 of 13 |
| Level rink: yaw 5° typed, Preview, Use angles | in process | 1,782×912 | 13 of 13 | 13 of 13 |
| Rink: TV Dublin, then Reset to rink defaults | in process | 1,980×910 | 13 of 13 | 13 of 13 |
| Reset to rink defaults with no rink selected | in process | 1,911×625 | 13 of 13 | 13 of 13 |

With Auto crop on, the crop's detectors found neither ice nor scoreboard on
this full view and kept the whole canvas, which `nona` writes as 2,047×1,328.
The optimized project is the same file with it on and off, so those two rows
made nine files again and not ten. For Rectilinear, and for Biplane with its
default angle, `pano_modify` fits this view to a sliver, 2,047×37 and 215×40.
Every host made and played the same sliver.

`nona` and `enblend` render thirteen of these rows. Twelve are views the
in-process renderer declines: nine of the projections and three of the other
edits. The thirteenth, Auto crop on, never reaches that renderer, because a
content crop always goes to the two tools. For the thirteen, both projects
and the four coordinate maps (`mapping_000N_x.tif`, `_y.tif`) are the RTX
4090's byte for byte, and the pictures are not, because the two tools do not
repeat their own output. `nona` rounds with a dither: between two hosts its
remapped camera pictures differ by one count of 65,535 in a tenth to two
fifths of their samples, and between two runs on one host in a quarter.
`enblend` searches its seam differently each time. Between two hosts the
seam differs in eleven of the thirteen rows, in at most 0.22% of its pixels
(the two slivers have the RTX 4090's seam byte for byte), and the panorama
in at most 29% of its pixels by more than one count. Two runs on one host
are as far apart:
six runs of the Orthographic row's project on the RTX 4090's host differ from
each other by 0.010% to 0.032% of the seam and 4% to 18% of the panorama, one
of four on the RX 9060 XT's host differs from the other three by 0.17% and
26%, and two runs of the Triplane row's project on one host by 0.32% and 30%.

Four edits of the two tabs do not become a reframe, and did the same on the
three hosts:

- **Auto projection canvas off** is refused at Save, "Reframing this saved
  alignment requires projection_framing.auto_canvas=true", and nothing is
  written.
- **Reset Controls** is not a view edit: it also returns the solver's inputs
  to their defaults. On this game Save refuses it, because the default
  reference time would leave the retained frame selection behind ("Cannot
  change the reference time while keeping the selected calibration frames").
- **A rink with the game's own angles kept** (TV Dublin selected, pitch and
  roll left as saved) is saved without a reframe, and Stitched plays from the
  same files. The rink's angles apply once **Reset to rink defaults** makes
  them inherited, which is a row of the table.
- **The ice mask frame** is saved without a reframe. The next Program Play
  makes the mask again at that time and leaves the projects and maps alone.

The two tabs also hold controls that are no part of a view and were left
alone: the camera's profile, field of view and lens, which are inputs of the
solve; the two switches that open the crop and leveling dialogs during a
calibration; the ice mask's review; and the rink map and mini-map.

Program makes the ice mask again where the view or the mask time changed. A
reframe retires the mask and the stitched snapshot when it publishes. Played
after the two base edits, Program ran the `rink-mask` stage, wrote the mask
at the default time, one second before the recording's end
(5,246,457,837,505 ns), and played. A Rink pitch edit played in Program ran
`canvas`, `projection` and `rink-mask` in one run. A Rink roll edit played in
Stitched and then in Program reframed in the first run, which leaves the mask
`omitted` on AMD and `pending` on NVIDIA, and made it in the second. Each of
the three ice-mask choices, saved on a game that had a mask, made the mask
again and changed no project or map: Custom time −00:00:02 at
5,245,457,837,505 ns, Automatic at the calibration's reference frame, and
Rink default at one second before the end. The two Radeons wrote the same
mask byte for byte in every one of these runs. The RTX 4090's differs from
theirs in 96 to 1,352 of its two million pixels: the backends decode, stitch
and run the rink model differently, and the pair the AMD pass takes for a
mask time is a frame later than NVIDIA's.

On AMD a Program run after any of these Saves needed a step the desktop
could not make when these rows ran. A Save that changes the output geometry or the mask time
nulls the saved scoreboard corners, on both backends. The NVIDIA Program
then opens the selector. The AMD Program made the view and the mask and
ended with "AMD scoreboard requires a saved polygon; select it before
playback"; since
[https://github.com/cjolivier01/HockeyMONStream/pull/681](https://github.com/cjolivier01/HockeyMONStream/pull/681)
it opens the selector too. Where an AMD run ended there, its row wrote the
selector's **No scoreboard** answer, four zero corners, into the saved game
by script and pressed Play again, and Program played. The NVIDIA rows gave
the selector that answer with `HM_NO_SCOREBOARD=1`. The two rows that play
Program with no Save of their own start from those scripted corners on all
three hosts.

A reframe that fails keeps what the design says it keeps, on the three
hosts. With `pano_modify` replaced by a tool that exits 1, Play ended at
"stitching calibration failed: INTERNAL: Command failed with exit code 1",
no file changed, the generation's token stayed the saved one and the record
stayed `pending` from `canvas` with its request. The next Play completed the
view, with the Rink pitch row's canvas. A reframe its operator stopped, with
**Stop calibration** while a wrapper held `pano_modify` for twenty seconds,
ended the tool in about a second (0.5 to 1.0 s) and left the same state, and
the next Play completed that one too.

The AMD launcher used to report such a stop as a failure. It printed
`HSTREAM_CALIBRATION stage=calibration status=failed message=CANCELLED:
Stitching calibration cancelled` for every error of its calibration step,
where the shared stitcher reports no failure for a cancellation and the
NVIDIA application prints nothing. The desktop takes that record for a failed
calibration: it logged "stitching calibration failed: CANCELLED" and showed
the failure until the runner had gone. The launcher now prints no record for
a calibration it was told to stop, by a signal or through the game's owner;
every other error is reported as it was. Its exit status is what it was: 130
for SIGINT, which is the desktop's Stop and Stop calibration, 143 for SIGTERM
and for the death of its parent, and 1 for a stop recorded with the game's
owner, which the calibration reads and no signal carries.

`amd_one_pass_calibration_test` stops a fresh calibration both ways once its
first record is out, with SIGINT and with a stop recorded with the game's
owner, and wants status 130 and 1, no failed record and the game released.
The stopped row above expects a stop that the window does not log as a
failure. On the RX 9060 XT the test and the row fail with the launcher's
condition put back, and the test's owner step fails when the launcher no
longer keeps the stop its calibration read, because the handler then knows
of no stop. The launcher keeps it because the owner's record is read through
a lock that does not wait, and a second look in the handler could miss a stop
the calibration had acted on. No run holds that lock busy: the test records
the stop itself, without the lock, so by the code a handler that looked a
second time would pass it too. Also by the code alone: SIGTERM, the parent's
death, and the two limits of the handler's condition, that an error whose
status is not a cancellation is reported whatever stop is pending, and that a
cancellation nobody asked this launch for is reported as a failure.

Not covered here: a post-stitch rotation, which came with its own pull requests
([https://github.com/cjolivier01/HockeyMONStream/pull/678](https://github.com/cjolivier01/HockeyMONStream/pull/678),
[https://github.com/cjolivier01/HockeyMONStream/pull/684](https://github.com/cjolivier01/HockeyMONStream/pull/684))
and has [a section of its own](#saved-post-stitch-rotation);
the browser's view operations (`calibration-view-save`,
`calibration-view-reset`), whose adapter `hstream-web-job` is built for
NVIDIA alone; and a reset of the view alone from the desktop, which has
none. A calibration made with an OpenCV mapping backend has no reframe on
either backend, by the design, and none was run here.

### Saved post-stitch rotation

A game saved with `stitching.post_stitch_rotate_degrees` plays on AMD, Program
and Stitched. The shared `hmstitcher` turns the panorama about its middle after
stitching and names the angle in every frame's output generation. Everything
behind it reads that name: the saved rink mask is loaded for the frame's
generation, the saved scoreboard corners must name it, and the play tracker's
rink framing and the mini-map undo the turn they read from it.

The default runner's own stitch stage does not rotate, so the standard ROCm CLI
and the desktop give a launch whose output is rotated to the shared graph, as
they do for a run that records telemetry. Such a launch runs by that runner's
rules, which [its own section](#opt-in-streaming-program-archive-cli) states:
high bit depth with the tone at the stitcher, its refusals, its previews and
its commands. One rule is written only here. With the Laplacian blend the
shared graph refuses a `stitching.max_blend_levels` other than the baseline's
eleven ("Streaming Program supports eleven Laplacian blend levels"), where the
default runner takes the configured number.

`--stitch-rotate-degrees` is the NVIDIA application's option: its number
becomes the same two settings, `stitching.post_stitch_rotate_degrees` and
`pipeline.hmstitcher.post-stitch-rotate-degrees`, after the launch's own
`--options` groups. The AMD runners read the rotation from those settings and
build the stitcher's settings themselves, so they do not read it under
`pipeline.hmstitcher.properties` or `private-properties`, where they read
other settings. From `private-properties` the element itself takes
`post-stitch-rotate-degrees` and `stitch-rotate-degrees`, written with `-` or
`_`. Under `properties` it has the one typed property, and the other name
there fails an NVIDIA launch. A launch that names another angle under any of
those keys than the one it applies is refused with the key's path. That holds
for Program and for a `--stitching-calibration-only` launch, with or without
`--stitching-calibration-with-ice-mask`.

The rotation a game's mask was saved for is the one inside
`rink.stitched_output_generation`. A launch at another one, from a launch
option or from a Rotation control the desktop has not saved, makes the mask
again, as the NVIDIA launcher does at such a launch. The launch takes the
calibration's way in, which makes the mask for the launch's output with the
alignment and its owner kept and restarts Program. On that way, under the
game's claim and its artifact and settings locks, the CLI makes the edit the
desktop's Save Preset makes
(`stitching::invalidate_rotation_dependent_artifacts`): the saved output's
name, its snapshot and the scoreboard polygon go, the mask is marked pending
and its files are removed. The same edit writes the record below for the mask
that is about to be made, as the NVIDIA launcher's does. The same launch a
second time finds its mask and calibrates nothing. The launch's angle
is not saved: `stitching.post_stitch_rotate_degrees` keeps the game's own, and
a later launch without the option makes the mask again for that one.
One key goes with that edit that the NVIDIA launcher's own list keeps until the
new mask is published: `rink.mask_frame`, the description of the frame the old
mask was made from. Nothing reads it in between, and an NVIDIA launch on a game
without it makes the mask ("Field mask was generated with a different rink mask
frame time").

The drop is made in one place: in the calibration, once the launch has
reserved it, prepared its models, opened the cameras, planned its positions
and read the byte limits a mask of a selected time keeps its frame under, and
after a last look for a stop, just ahead of the record's first write and the
passes. A Play of a
game whose calibration is complete gets there after checks that write nothing,
and a launch that is already on the calibration's way in (the desktop's
pending mark, a pending or omitted mask) gets there the same way.
The drop takes the calibration the launch has reserved, complete or pending:
where the desktop invalidated the rink mask alone the calibration is pending,
still names the old output, and is this launch's to finish. Two states need no
drop. A calibration that goes through a cleanup has the output removed by the
cleanup. A saved view edit that is still pending is carried out by the
calibration's first pass from the game as the edit found it, and its commit
drops the output, so the launch leaves that game alone until then, as the
NVIDIA launcher skips its own rule while a view edit is pending.

So everything of the launch's own that can turn it down comes before the drop,
and leaves the saved output as it was. At Play: an angle NVIDIA cannot name; a
game
that does not record a completed calibration and its owner, with both angles
(the mask pass keeps the alignment only of such a calibration, and would
otherwise solve the game again); and what the launch's own settings and sinks
rule out, a Laplacian blend of other than eleven levels on the shared graph
and the stitched archive on the default runner. One of these can come behind
the drop since the scoreboard is selected on AMD: a launch at no rotation of a
game saved at another, with the overlay on, saved corners and a Laplacian
blend of other than eleven levels, is the default runner's until its corners
are dropped, plays on the shared graph for the selector after that, and is
refused for the blend once the mask is made. The game is then left whole: the
new output, its mask and record, the alignment, and no corners. The check is
not made ahead of the calibration. Whether the Program that follows needs the
selector is asked of the settings the calibration leaves, and corners the
launch itself brings, in an option or the settings overlay, stay through the
drop and keep that Program on the default runner, where the eleven levels are
not asked for; a check ahead would have to resolve the scoreboard's settings
without the game's layer. On the
calibration's way in: a
launch that must replay a recording (`--require-telemetry-replay`, or a reuse
mode in the settings), which needs the calibration the recording was made
with; owners in the launch that conflict, and a control-point limit or a
frame count in the environment that is not the settings'; what the
reservation refuses, which is another calibration's expected owner and a
reference time, sampling controls or backend choices of the launch's own that
are not the completed calibration's; the rink model's store; the cameras; the
calibration's positions, which a `--start-time` past the end of the recording
has none of; and the byte limits of the retained mask input
(`stitching.rink_mask_input.max_raw_bytes` and `max_file_bytes`), which the
pass of a mask of a selected time reads and the calibration therefore reads
with its positions. The hardware test runs the angle, the game without an
owner, the blend, the sink, the replay, a reference of the launch's own, a
start past the end and a byte limit of zero; the rest are other refusals of
the same calls, read and not run. The reservation writes what it binds when it succeeds, in the
calibration's own state and `stitching.auto_input_lens_frozen`, so a launch
turned down behind it can leave that much changed; the saved output, its mask,
the polygon and the record are as they were. A live rotation begun since the
reservation is refused by the drop itself, which leaves the game as it was, or,
where there is nothing to drop, by the record's write, which writes nothing
either. What can still fail between the drop and the mask is a pass, on the
machine, or a stop. Such a launch leaves no mask and the record of the one it
was making, and the next launch makes it. What Program refuses once
it restarts comes after the mask is made, as on any launch that calibrates.

A rotation the desktop saves is the same edit made earlier. Save Preset drops
the old output's mask and scoreboard corners itself and marks the mask pending,
and the next Play makes the mask for the new output with the alignment it has.
`--force-reconfigure` calibrates the whole game again at the launch's angle.

A fresh game whose settings ask for a rotation calibrates through ordinary
Play: the calibration graph was already given the angle, so its mask is the
rotated output's, and Program then restarts on that output. Before a
calibration makes a mask, the CLI records the angle in
`stitching.generated_field_mask_post_stitch_rotate_degrees` by the NVIDIA
launcher's own rule. That launcher compares its rotation with this record at
every launch and makes the mask again where they differ, so without it a
rotated mask made on AMD would be discarded by the game's first NVIDIA launch,
with its scoreboard corners. The record is written where that launcher writes
its own, when the launch commits to the mask and before the pass: a launch
stopped later leaves the record with no mask yet, or the mask and its record.
What a published mask without its record costs was run on the RTX 4090, on
states made by hand. With a 3 degree
mask, no record and the game's own rotation null, two unrotated NVIDIA launches
in a row each made a mask pass, were refused the mask's publication ("Cannot
replace a completed stitched-output generation outside a pending calibration
epoch"), waited five minutes for a restart and failed, and `hstream-cli
--clean`, the command line's Clean Stitching, was the way out. With a record of
1.5 beside the 3 degree mask, a launch at 1.5 failed the same way. That was the
NVIDIA launcher before
[https://github.com/cjolivier01/HockeyMONStream/pull/688](https://github.com/cjolivier01/HockeyMONStream/pull/688),
when it trusted the record alone; it now reads the rotation from the saved
mask's own output name too, which ends both failures. A record
ahead of its mask would be harmful only beside a mask of another rotation, so
none is written there, nor beside a saved output whose name does not read,
whose mask may be one. One calibration reaches its first pass naming a mask of
another rotation, a saved view edit's. Every calibration writes the record
again before a mask pass of its own and after its passes, and those writes
change nothing in any other state. A view edit's alignment pass commits the
edit and leaves no output named, so where its mask is of a selected time, as
the baseline's is, the record is written ahead of that mask's pass like any
other. Where the mask is automatic the pass that commits the edit makes the
mask too, and the record is the write after the passes: a launch stopped
between that mask's publication and the write leaves the mask beside the old
record, or beside none. That window is the one in which a stopped AMD launch
can leave a mask its record does not describe, but for a saved name that does
not read: a calibration pending for its mask alone whose saved output's name
does not read, launched with an automatic mask, gets no drop and no record
ahead of its pass either (by the code; only a damaged file has such a name).
The write is not made on the
way out of a stopped launch, where it would close that window to all but a
kill: it would be the launch's only write on a failure path, and no run here
reaches the one state it serves. None of the view edit's states is run here: a
saved view edit is staged by the desktop.

Where the AMD launch decides otherwise than the NVIDIA launcher, for the same
game and rotation:

- By the saved output's name alone, exactly, where NVIDIA also decides by its
  record, within a millionth of a degree. A mask whose name is the launch's and
  whose record is another's, or missing at a rotated launch or in a game whose
  own setting rotates, NVIDIA makes again and records; AMD plays it and writes
  nothing, because a launch that makes no mask writes no record.
- A launch that makes no mask, Stitched playback and a calibration-only launch
  without an ice mask, at another rotation: NVIDIA's rule runs for every launch
  whose pipeline has the stitcher, and drops the mask, its files and the
  polygon; AMD drops nothing there (by the code of both; not run).
- A live rotation in progress in a running Play: AMD refuses a launch that
  would make the mask, where NVIDIA leaves the game to its record (by the code
  of both; no launch met a live rotation on either backend).
- A saved output's name with a damaged trailer: NVIDIA's reader refuses the
  name and the record decides, since
  [https://github.com/cjolivier01/HockeyMONStream/pull/688](https://github.com/cjolivier01/HockeyMONStream/pull/688);
  before it that launcher read no name. AMD's reader stops at the rotation's
  line and reads it (by the code of both; not run).
- An angle beyond six digits, `rink.mask_frame`, a game without a completed
  calibration and owner, a launch that must replay, and a pending view edit:
  above and below. A rotation among the stitcher's own `properties` or
  `private-properties` is with `--stitch-rotate-degrees` above: AMD refuses
  it, and NVIDIA gives the launch's rotation the last word since
  [https://github.com/cjolivier01/HockeyMONStream/pull/688](https://github.com/cjolivier01/HockeyMONStream/pull/688),
  where its stitcher used to take what those maps gave.

No rink mask is made for an angle NVIDIA's stitcher is not given unchanged.
That application hands its stitcher the angle as a `float` printed with six
significant digits, so at 12.345678 its frames name the output turned by
12.3457. With a mask of a selected time, which is the baseline's, NVIDIA
itself plays no such angle, with any game. Its launch at 12.345678 was run
three times on a game it had calibrated itself, on the RTX 4090: the mask is
published for the output named 12.3457, the launcher's own check names the
output with the configured number and finds the mask not reusable, and the
launch makes the mask three times and ends "Rink mask preparation did not
produce a reusable mask" without a frame (exit 10). With a first-frame mask
(`stitching.rink_mask_frame_time: auto`) it plays the output of the six-digit
angle:
[https://github.com/cjolivier01/HockeyMONStream/pull/688](https://github.com/cjolivier01/HockeyMONStream/pull/688)
measured that on the RTX 4090 before its change and with it, three launches
each of a game whose own rotation is 3.0000001, each ending 0 after playback.
There the two launchers
part: NVIDIA plays the output of the six-digit angle, and AMD refuses the
launch. The refusal's reason is the same with either mask: no NVIDIA frame
names the output of the configured angle, so a mask made for it is a mask no
NVIDIA launch plays. So wherever a mask
would be made for one the launch is refused by name, with the angle NVIDIA
would be given in its place, before anything is dropped or reserved: at Play
on a game that has no mask of that output, at a launch at another rotation than
the saved mask's, at `--force-reconfigure`, also over a saved mask that is of
such an angle already, and at a calibration-only launch that makes the ice
mask. Stitched playback without an ice mask makes none and
plays at any angle. AMD refuses nothing there that NVIDIA plays.

Limits. `--benchmark-stitching` and `--benchmark-detection` measure the default
runner's stitch stage, which does not rotate. They refuse
`--stitch-rotate-degrees`, and a rotation their settings resolve to, the same
way: neither is measured as if it were not there. The hardware test runs both
benchmarks with the game's own setting; a rotation in `--options` reaches the
same resolver and was not run. The standard CLI's structural file names no
scaling filter for the stitched archive, so `ENCODE_STITCHED_FILE` on a rotated
game needs `pipeline.sink5.interpolation-method` in its launch, as it does on a
run that records telemetry; `hstream-cli-streaming`'s own file names one.
NVIDIA's six digits cut both ways. A game NVIDIA saved at an angle they do not
hold names the output turned by the six-digit angle, so the AMD launch at the
configured number would make the mask again and is refused, with NVIDIA's
angle in its message. At that angle the launch's output is the one the saved
mask names (by the two names; not run).
The option prints six decimals on both backends, so below 0.1 degrees that
takes `--options=stitching.post_stitch_rotate_degrees=`.
By the code, and not run, since no game holds such a mask: a game whose mask an
AMD build from before this refusal made for such an angle still plays that mask
on AMD, and a launch that has to make that mask again without
`--force-reconfigure` is refused where the record is written, after the
calibration is reserved and before a pass. With `--force-reconfigure` it is
refused before it reserves, which the hardware test runs on a saved output
whose name it edits by hand. No NVIDIA launch at the angle plays such a game's
mask.
A rotation that changes drops the scoreboard polygon on either backend. The
launch says so where it drops it. With the overlay on, as the shipped settings
have it, a launch at another rotation of a game that has corners makes the
mask, and the Program that follows has no corners: it plays on the shared
graph, whose cropper asks for them at its first picture
([Scoreboard selection on AMD](#scoreboard-selection-on-amd)). Where nobody
answers (`HM_NO_SCOREBOARD=1`), the scoreboard is switched off, which is saved
as four zeros, and the run plays; the hardware test runs that. The game is
left whole: the new mask, its record, and none of the old output's corners.
The polygon goes under either of its keys, the canonical one and the
cropper's own, and a polygon of zeros, which is how a scoreboard is switched
off, goes with it, which the hardware test runs: such a game played and drew
no scoreboard, and after a launch at another rotation it is asked for corners
like any game that has none (the question by the code; the test's launch over
the zeros has the overlay off).
A `--stitching-calibration-only` launch that makes the ice mask, at another
rotation NVIDIA names, drops as Program does (by the code; the test runs that
kind of launch only at an angle that is refused).
The calibration looks for a stop once more just ahead of the drop, so a
SIGTERM or a desktop Stop that arrived by then leaves the saved output as it
was. One that arrives while the drop waits for a lock is honoured only once
the mask and the polygon are gone, and the next launch makes the mask. No run
stops a launch at either point.
A launch that makes the mask again waits for the mask pass, and a desktop Play
with a Rotation control it has not saved waits as long. For one second of the
full-size game such a launch took 37 to 38 s on the RX 9060 XT's host in the
run with the drop where it is now and 44 to 50 s in the run before it, 30 to
34 s on the RTX 4090's and 31 to 33 s on the Radeon 780M's. An earlier run on
that last host took four to five minutes, and its launch that makes no mask a
minute where this one took 17 s: there the rink model runs on eight cores and
the game is on the network home, so the wait follows what else the host does.
The desktop's Save Preset was not run on a rotation. The hardware test makes
the launches for the rotation and for the desktop's pending mark, with a
discarding sink, no telemetry and the overlay off but for three launches, and makes
Save Preset's edit by hand; the desktop's AMD end-to-end test expects the
default runner's records unless the run records telemetry or
`HSTREAM_AMD_PROGRAM_RUNNER=streaming` asks for the shared graph. The desktop itself played a game saved at 3 degrees
for its Rotation control alone ([Rotation during Play](#rotation-during-play)).

Checked on 2026-12-23 on `rocky` (Radeon 780M) and on `ripper` (RX 9060 XT),
the day the limits' step and the cropper's key were added to the test.
`amd_saved_rotation_test` takes the one-pass calibration test's environment
(`HM_GAME_DIR`, `HSTREAM_AMD_TEST_GAME_ID`, `HSTREAM_AMD_TEST_START_SECONDS`)
and makes a private game of the two cameras whose settings ask for 2.5 degrees.
On both GPUs, at the last code commit:

- Ordinary Play calibrated it, made its mask for the turned output and played
  Program through the shared graph. A second Play calibrated nothing, and
  `--stitch-rotate-degrees=2.5` played.
- With corners written into the calibrated game, `--stitch-rotate-degrees=4
  --require-telemetry-replay` was refused and left the game byte for byte. So
  were `--stitch-rotate-degrees=4` with `stitching.max_blend_levels=5`
  ("Streaming Program supports eleven Laplacian blend levels"), an unrotated
  launch with `ENCODE_STITCHED_FILE` ("AMD Program has no stitched archive
  sink"), and `--stitch-rotate-degrees=4 --stitch-frame-time=00:00:45`, which
  the calibration turns down when it reserves ("Calibration reference time
  changed for the current generation").
- `--stitch-rotate-degrees=4` with a `--start-time` past the end of the
  recording was turned down behind the reservation, with its cameras open
  ("First calibration frame is outside the synchronized recording"), and left
  the saved output, its mask, the corners and the record as they were. The one
  setting it may change is the reservation's `stitching.auto_input_lens_frozen`.
  So did `--stitch-rotate-degrees=4` with
  `stitching.rink_mask_input.max_raw_bytes=0` ("stitching.rink_mask_input
  requires positive byte limits"), which without the calibration's own read of
  the limits would have been turned down inside the mask's pass, after the
  drop.
- `--stitch-rotate-degrees=4` then nulled the corners, made another mask with
  `stitching_generation_id` and the calibration's owner unchanged, wrote the
  record for 4, left the saved rotation at 2.5 and played through the shared
  graph. The same launch again calibrated nothing and changed nothing.
- `--stitch-rotate-degrees=7`, ended by SIGTERM as its mask pass began, left
  the game without a mask, with the mask marked pending and the record for 7.
  The same launch again made the mask with the alignment and its owner
  unchanged.
- With corners written again, the scoreboard overlay on and nobody to answer
  (`HM_NO_SCOREBOARD=1`), `--stitch-rotate-degrees=5` said that the polygon is
  dropped and that the Program that follows asks for the corners again, made
  the mask for 5 with its record, and played on the shared graph, which is
  that launch's by its rotation. The game held the new mask, its record and
  the four zeros of a scoreboard switched off.
- A launch the desktop marks as calibrating (`HSTREAM_CALIBRATION_PENDING=1`)
  whose settings ask for no rotation did the same for 0 degrees, on the
  calibration's way in, and played on the default runner. With the saved
  output unrotated and the game's own setting still 2.5,
  `--benchmark-stitching` and `--benchmark-detection` were refused by name
  before a frame was read: nothing else stops a benchmark there, and without
  the refusal it would have measured the unrotated stitch.
- With the calibration's owner removed from the settings the launch at 4 was
  refused with both angles and changed nothing. A launch without an option then
  made the mask again for 2.5. A polygon written under the cropper's own key
  beforehand went with the old output, and the launch said so as it does for
  one under the canonical key.
- A rotation of 4 under the stitcher's own keys was refused with the key's path
  and left the saved game byte for byte: three spellings by Program, a fourth
  by a calibration-only launch and a fifth by one that makes the ice mask.
- The stitcher's property read 2.5, and Stitched playback ran no analytics.
- With corners written into the game saved at 2.5, the overlay on and nobody
  to answer, a launch at no rotation was the default runner's until its
  calibration had dropped the corners. The Program that followed played on
  the shared graph, for the selector alone, and the four zeros were saved.
- `--force-reconfigure --stitch-rotate-degrees=4` calibrated the game again for
  4 degrees.
- With corners written into that game, the same unrotated launch with
  `stitching.max_blend_levels=5` made the mask for 0 and was then refused
  ("Streaming Program supports eleven Laplacian blend levels") without a
  frame. The game held the new output, its mask and record, the alignment and
  its owner, and no corners.
- With Save Preset's edit for a saved 1.25 degrees, made by the test's
  `save_rotation`, and an automatic mask, a Play ended by SIGTERM as its first
  pass began to look for the ice had already written the record for 1.25 and
  left no mask. With the edit for 1.5 degrees and a mask of a selected time, a
  Play ended as its mask pass began had written the record for 1.5. The next
  Play made the mask with the alignment and its owner unchanged.
- `--stitch-rotate-degrees=12.345678` over that game was refused with the angle
  NVIDIA would be given, 12.3457, and left the game byte for byte.
- With the saved output's name edited by hand to be of 2.4999999 degrees,
  `--force-reconfigure` with that angle in `--options` was refused with 2.5
  before it reserved or cleaned anything, and left the game byte for byte.
- With the game put back and Save Preset's edit for 2.4999999 degrees, Play
  was refused the same way, with
  2.5, before the calibration reserved anything, and so was Stitched playback
  that makes the ice mask. Stitched playback without an ice mask played at that
  angle: every frame is checked against the output the launch names, and a
  stitcher given the angle through a stream's six digits would have turned by
  2.5. No mask was made.

`amd_one_pass_calibration_test` holds the pending calibration. It makes the
mask-only state by hand, as the desktop leaves it when it invalidates the rink
mask alone, with the unrotated output still named, and launches it at 3 degrees
with a mask of a selected time and at 5 with an automatic one. On both GPUs
each launch dropped the old output, made the mask, recorded its rotation and
played, with the alignment and its owner kept.

The NVIDIA CLI saved a copy of `caha-golden-bears` at 3 degrees on the RTX
4090 with the scoreboard off. Corners were then written into its saved
settings by hand, a 600x300 rectangle of ice in the turned panorama. Each GPU
then played one second of it from 60 s, and of an unrotated copy of the same
solve, writing the Program archive, the stitched archive and a recording:

| | RTX 4090 | RX 9060 XT | Radeon 780M |
| --- | --- | --- | --- |
| Recorded geometry, output revision and mask | 12050x3258, `10aa4b07...`, `1403c29e...` | the same | the same |
| Play tracker's arena | 189.72, 0, 12050, 3258 | the same | the same |
| Detections in the first sample | 58 | 58 | 58 |
| Stitched frame against the RTX 4090's | | 32.79 dB | 32.64 dB |
| The unrotated copy, same comparison | | 32.69 dB | 32.53 dB |
| Rotated frame against the unrotated one turned by 3 degrees | 34.57 dB | 34.84 dB | 34.24 dB |
| The rectangle of ice in Program's first frame against the RTX 4090's | | 34.70 dB | 34.45 dB |

Turned the other way the unrotated frame compares at 12.1 dB on all three, and
the unrotated copy records the RTX 4090's revision and arena on both Radeons.
The last row shows both backends reading the same corners in the turned
output, not a scoreboard.

The Program camera frames that second differently on the two backends: on the
rotated copy the RTX 4090 starts on the left group, 4359 pixels wide, and both
Radeons start at the widest window, 5792. On the unrotated copy the RTX 4090's
first rectangle is 960.7, 5.7, 4349.5x2446.6 and both Radeons' is 960.4, 0,
4353.1x2448.6. The trackers are why, not the rotation. Ten seconds of each
copy were recorded again on the RTX 4090 and the RX 9060 XT:

- The four recordings hold the same play tracker configuration, byte for
  byte, and each copy the same arena on both backends.
- At the first sample the camera steps with, every track AMD has is at the
  place of one of NVIDIA's: 20 of 27 on the rotated copy, 19 of 23 on the
  unrotated one. AMD detects each of the people only NVIDIA tracks, at the
  same place and within 0.03 of NVIDIA's score. Those scores are 0.29 to 0.68.
  `NativeTracker` begins a track at a detection of 0.7 and reports it once a
  second frame confirms it (`runtime.amd.tracker`), so a person AMD comes to
  track appears one sample after a score of at least 0.7. The far-left skater
  scores about 0.80 on the unrotated copy and 0.53 to 0.68 on the rotated one
  for nine samples, on both backends, so AMD tracks him from the eleventh
  sample there. Over the ten seconds AMD's recording holds 93%
  as many tracks as NVIDIA's on the rotated copy and 92% on the unrotated one.
- The pinned engine, given a recording's tracks offline, gives each run's
  first recorded rectangle exactly. Its cluster box is wider than 5000 pixels
  in 216 to 272 of each recording's 600 samples and changes from one sample to
  the next. NVIDIA's rotated recording begun one sample later starts at the
  widest window, as AMD's did, and AMD's begun four samples later starts 3254
  wide. AMD's unrotated recording without the far-left skater's track starts
  at the widest window too. No one track decides it on the rotated copy: with
  that skater's box added AMD's first cluster is still 6683 wide.
- AMD's camera does not stay wide. On the rotated copy it leaves the widest
  window at sample 98, is 5491 wide at sample 180, where NVIDIA's has widened
  to 5163, and is back at sample 296. From sample 300 all four runs are within
  115 pixels of the widest window.

So a run's first window follows the tracks of its first sample, and
[the trackers differ](gpu-backend-parity-design.md#risks-and-known-limits).
In the first fourteen samples two foreground people at the lower right are
tracked on the rotated copy only: NVIDIA tracks both, AMD the first of them
from its tenth sample. There the turn lifts that corner by about 125 pixels,
and both backends detect them in at least eleven of those samples, at 0.25 to
0.74. On the unrotated copy both backends detect one of them in two of those
samples, at 0.25 to 0.41, and the other in none.

The record was also followed across the two backends. On a game NVIDIA
calibrated at 3 degrees, with its mask dropped the way the desktop drops it and
the record line removed, the RX 9060 XT made the mask again with the alignment
kept and wrote the record. The mask matches the one NVIDIA made at IoU 0.9979,
against 0.9982 for an unrotated control. The NVIDIA launcher then played the
game without a mask pass and left its settings byte for byte; with the record
line removed from its own game it makes the mask again.

A launch at another rotation was given to both backends on copies of that game,
saved by NVIDIA at 3 degrees with its corners: `--stitch-rotate-degrees=1.5`,
the same again, `=0`, and no option, one second each from 60 s with the overlay
off. On the RTX 4090 and on both Radeons the first, third and fourth made the
mask again and the second calibrated nothing. After each launch either Radeon's
saved settings agree with the RTX 4090's in 175 of 180 leaves. Among those are
the output's generation, the record, the nulled corners, the calibration's
state and owner, and `stitching.post_stitch_rotate_degrees` and
`rink.stitched_output_persisted_rotation_degrees`, which keep 3. The maps kept
their bytes on all three. `stitching_generation_id` kept its token, and each
host's first launch rewrote the file bindings in it, as it does for any copy of
a game. The two Radeons made the same three masks byte for byte. Four of the
five leaves that differ describe the mask's pixels and the frame it was made
from (`rink.ice_contours_combined_bbox`, `rink.ice_contours_mask_centroid`,
`rink.mask_frame.input_id`, `rink.mask_frame.sources`). At the same recording
time the two backends' timed mask passes do not take the same pair of camera
frames: AMD's are 633.883 and 633.867 s into the two chapters, one frame apart,
and NVIDIA's 633.867 and 633.833 s, two frames apart, so AMD's frame is one
later for one camera and two for the other. That pairing is the mask pass's own
and older than this launch. The fifth is
`hstream_ui.stitching_calibration.backend_generation.stitch_frame_time`, which
AMD's calibration entry writes into every game it reserves.

A launch stopped in its mask pass was followed across the backends as well. The
AMD launch at 7 degrees on the RX 9060 XT, ended by SIGTERM as its mask pass
began, left no output name, no mask, the mask pending, the alignment and its
owner, and the record 7. On that state the launch at 7 and the launch at the
game's own 3 each made the mask and played, with the AMD CLI on the RX 9060 XT
and with the NVIDIA CLI on the RTX 4090, and after each the two backends' saved
settings agree in 176 of 180 leaves, the four being the mask's own description.

The lifecycle harness ran on the rotated copy on both GPUs with the change
that brought the saved rotation to the shared graph
([https://github.com/cjolivier01/HockeyMONStream/pull/678](https://github.com/cjolivier01/HockeyMONStream/pull/678)).
With a launch at another rotation making the mask,
`amd_program_lifecycle_test` ran there again. With that change's first form in
place, and the beginnings of the rotation during Play: on the RX 9060 XT its
two lists on the rotated copy and its list on the unrotated one, and on the
Radeon 780M the two on the rotated copy. And at that change's last code: the
two lists on the rotated copy on the RX 9060 XT. The same cases passed and
failed each time. `streaming_program_archive_test` ran again once, with the
first form, on the RX 9060 XT alone, and `decode_benchmark_test` was not run
in this work. With the
standard CLI the limit, quit, three-archive, saved-scoreboard, rink-framing, seek,
runtime-control, telemetry and rink-map cases pass, and with
`hstream-cli-streaming` the stitched archive's cases as well. The rink-framing
case passes there without an adjustment (`"apart": 0.0`), so it shows the
reviewed map prepared and bound to the turned output, not a rectangle moved;
the rink-map case is the one that shows the turn undone on a picture.
`player_drawing` fails on the rotated copy on a rule of the case. From the
tenth frame a figure the camera excludes is tracked at the picture's right
edge, 37 pixels from another skater's box. Its `IGNORED` label is kept inside
the picture, so it starts over that skater's box, and the case excuses what is
drawn inside a box only when another box comes within one 8-pixel square of
it. Every box is where the recording says. The figure is the first of the two
foreground people above, tracked from the sample after its score first
reaches 0.7. On the unrotated copy the case passes through the shared graph
on both GPUs.
The preview cases failed on the size they expected of the Stitched preview,
as they did on an unrotated game
([Seen along the way](gpu-backend-parity-design.md#seen-along-the-way)). The
cases were given the runner's sizes since
([the desktop's cases on the shared graph](gpu-backend-parity-design.md#the-desktops-cases-on-the-shared-graph)),
and with rotation during Play the streaming runner's lists ran on a game saved
at 3 degrees again, on the Radeon 780M: its five preview cases passed there.

`amd_one_pass_calibration_test` and `amd_managed_telemetry_test` run the CLI's
calibration entry and its launch, and passed on both GPUs with the launch at
another rotation in place. `amd_calibration_graph_test`, and
`amd_stitched_playback_test`, which plays Stitched at 7.5 degrees inside
`make test-amd-video`, passed on both GPUs with the change named above; the
launch at another rotation changes nothing they build.

### Rotation during Play

The desktop's Rotation control turns the stitched output of a running AMD Play
on the shared graph, through the transaction it uses on NVIDIA. The desktop
writes an authorization into the game (`stitching::LiveRotationConfigOwner`),
gives the stitcher its epoch (`hmstitcher0 stitched-output-epoch`), commits
when the runner acknowledges and rolls back when it refuses. No second
transaction, generation or mask path exists. What the window and the browser's
supervisor have of their own for a rotation is a rule for the records an
earlier stitcher printed for the turned output's mask
([below](#what-the-window-makes-of-a-rotations-mask)).

The Program stitcher runs in one pass, as NVIDIA's does
(`one-pass-mode=1;calibrate-field-mask=1`). With saved maps and a saved mask
that solves nothing and makes nothing. Given another output, the stitcher makes
that output's rink mask on its worker before a frame of it leaves: for a mask
of a selected time from the panorama the game kept (`RinkMaskInputStore`,
reloaded through HIP), for an `auto` mask from the frame being stitched. The
model runs on the CPU in a ROCm build. For the reference game on the network
home the pass took 12 to 19 s on the RX 9060 XT's host (in one run 3.6 s to
reload the kept frame, 5.2 s for the model, 4.5 s to publish), 10 to 13.5 s
on the RTX 4090's, and 8 to 11 s on the Radeon 780M's in every run but one,
which took 61 s, 45 s of it reading and publishing over the network. The
publication retires the authorization
and the scoreboard corners of the output the run leaves. Stitched playback
keeps `one-pass-mode=0`: it binds no mask to its picture, and the epoch only
turns it. A one-pass stitcher would also carry out a saved view edit that is
still pending, so the runner refuses such a game before its graph is built
("The saved view edit requires calibration before loading stitch maps"). The
application calibrates that game before Program, so no launch reaches the
refusal, and no test holds it.

`program/LiveRotationEpoch` checks the epoch against the game's settings before
anything is set. An epoch that carries an authorization names the game's
pending one, of a process that still runs, for the output it asks for, which is
the run's own calibration and canvas turned by its angle, and it retires the
corners where that output is not the completed one. The corners it brings for
the completed output, a turn back before the first mask is published, are taken
as the authorization fixed them. The desktop sends an epoch without an
authorization, and without corners, where nothing has to be made, and that is
admitted where the rotation is the completed output's and no authorization is
pending. The check reads the game's settings under their lock and, for a mask
of a selected time, the kept frame's description (its directory and
`manifest.yaml`) once that lock is released, under none.
`stitching::validate_live_output_epoch`, the check
`hstream-calibration-export --validate-epoch` makes for HockeyMON's Python
runner (its one caller outside tests),
also takes the artifacts' lock and hashes the calibration's files again: the
stitcher's worker holds that lock for as long as a mask takes, and the hashing
alone took 4 to 5 s on the Radeon 780M's host, where the desktop gives a
command three seconds. Program's one-pass stitcher makes those checks under
that lock when it comes to the epoch; Stitched playback's stitcher binds
nothing to its output and checks nothing more. The NVIDIA application sets the
property unchecked. This
runner counts every pair it gives the cameras and has to know the output it is
about to produce, so it refuses a stale epoch instead of stalling on it. A
refusal answers `runtime command failed: hmstitcher0 stitched-output-epoch:`
with the reason and changes nothing. An epoch that was given to the stitcher is
acknowledged in the desktop's form, after `HSTREAM_AMD_ROTATION status=admitted
degrees=D authorization=ID checked-ms=N waited-ms=M`, which says how long the
check took and how long the answer then waited for a frame
([below](#when-the-stitcher-is-given-an-epoch)).
Refused by name: an epoch that is not the last assignment of its command, an
epoch while the run is paused, an epoch the game does not back, a changed
rotation in a run that replays a recording, whose detections are of the output
it was recorded from, a rotation of Program that NVIDIA's stitcher is not given
unchanged, for which no mask is made at a launch either
([Saved post-stitch rotation](#saved-post-stitch-rotation); Stitched playback
makes no mask and is turned to it), a changed rotation where the mask is of
a selected time and the game kept no frame for it, or one of another
calibration, canvas or precision, an epoch whose wait for a frame ran out
("the frames before it did not reach the rink mask's reader in time"), and an
epoch asked of a graph that has failed or ended ("the Program graph has
stopped"). The check of the kept frame reads its
description and not the frame: the stitcher's own check hashes it, which takes
seconds on a network filesystem. Such a game gets its frame from a launch at
the new rotation. The NVIDIA launcher prepares it at every launch that finds
none.

`program/OutputEpochs` holds the outputs the stitcher has been given, in order,
and what became of the run's pairs. A frame is the run's when it carries the
output the run is on or one given since, and frames come in that order. A
rotation is pending from the moment the stitcher is given the output until it
puts out a frame of it. While one is pending:

- The run keeps answering. It gives the cameras a pair only while they have
  room for it, so a full graph behind the busy stitcher cannot hold the loop
  that reads commands. The desktop gives a property command three seconds and
  a resume five. It stops a run that leaves a resume unanswered, or a command
  that carries a rotation; another command that goes unanswered fails, and the
  run goes on.
- A pause is acknowledged once every frame the stitcher has put out has been
  taken. The worker goes on making the mask. A frame it puts out before the
  resume waits for the outputs: a paused output takes none, and so waits for
  none with a deadline while the process is stopped. Stitched playback makes no
  mask; where it drops its panorama, a pair that was on its way to the stitcher
  when the pause was asked for is reported as its frame comes.
- A seek is refused, `HSTREAM_SEEK status=failed ... reason=rotation-pending`.
  Asked again once the changed output plays, it moves, and the turned output
  and its mask stay current after it.
- `@capture-preview-frame` waits as a pause does, for the frames the stitcher
  has put out and not for the mask, and is answered while the worker works
  with the picture the window shows. In a paused run it waits for nothing: the
  first frame of an output whose mask was finished during the pause waits for
  the resume, and the capture is answered with the picture the window had
  when the run was paused.
- A request for a scoreboard selection is refused by name
  ([below](#the-scoreboards-corners-and-a-rotation)).
- A Stop, a time limit or the recording's end lets the pass finish: the mask is
  published, and the stream's end waits for it without a deadline. The changed
  output's first frame says that the mask is made (`HSTREAM_AMD_ROTATION
  status=ending`), and `runtime.amd.operation_timeout_ms` counts from there:
  for the pairs behind that frame, which are stitched and not played, and for
  each output's end. The cameras' end reaches the outputs ahead of the pairs
  that waited behind the mask, so their frames stop at the stitcher's source
  pad, before the tracker and a recording see them, the outputs end at the
  last frame of the output the run was on, and the pairs are counted as
  dropped. Where no frame of the changed output comes, no deadline counts: a
  mask that fails is the stitcher's error and ends the wait through the bus,
  and a publication that is superseded at the run's end, with no newer epoch
  at the stitcher, has the stitcher drop the pairs, so that the wait ends at
  the stream's end and the drain is never timed (both by the code; the second
  needs the Stop between a superseding authorization and its epoch). The
  desktop itself ends a run that has not stopped after thirty seconds. An
  abort leaves the game as a Stop does: in this change's review a SIGTERM
  while the mask was being made ended the run with status 143 once the worker
  had published the mask, 5.4 s after the signal on the Radeon 780M and 7.7 s
  on the RX 9060 XT, with the asked output's mask saved and nothing pending.
- A newer epoch is admitted like any other. Where the first one's publication
  is superseded the stitcher drops the pairs it is given until the newer epoch
  reaches it, on both backends. The runner counts them (`HSTREAM_AMD_ROTATION
  status=dropped pairs=N` at the end), and an archive has no picture for them.
  Each picture of an archive is at its own pair's time, so the dropped pairs'
  time is a gap between two pictures, the sound goes on through it, and
  picture and sound stay together after it. `VaProgramSink` gives every packet
  the time its picture was pushed with: the VA encoders of GStreamer 1.24,
  which the RX 9060 XT's host runs, stamp their packets by their count, closed
  the gap and showed everything after it one frame early for each dropped
  pair. Those of 1.28, on the Radeon 780M's host, keep the pictures' times.
  `NativeTracker` takes sequential frames only, so the runner ends and starts
  the tracker's stream ahead of the first frame after dropped pairs, in the
  stream's own order, as it does at a seek: the tracks begin again and object
  ids go on counting. NVIDIA's tracker carries its tracks over the gap, by its
  code; that was not run.

The run's thread has one wait for its outputs, which a pause, a seek, a
capture of the preview and the run's last pairs share (`settle` in
`program/StreamingProgram`). It ends when the graph has stopped or the run is
quiet: while a rotation is pending, once the outputs have taken every frame
the stitcher has put out, and otherwise once they have taken every pair given
to the cameras, less the dropped ones. A caller names what holds the graph
without a bound, and the wait ends for that too: the open scoreboard selector,
and for a capture a paused run as well. The loop asks the cameras for room
ahead of each pair
(`VaStereoSourcePump::AwaitRoom`, which answers within one
`runtime.amd.cancellation_poll_ms`), counts the pair directly ahead of its push
and takes the count back where the push gave nothing.

#### The scoreboard's corners and a rotation

Saved corners are coordinates in one stitched output. A rotation retires them
with the output the run leaves, through the shared authorization, on both
backends: the authorization takes them out of the game's settings, where a
rollback or the next launch after an abandoned one puts them back, the cropper
drops them at the changed output's first frame, and Program shows no board.
They are dropped and not kept and refused: corners of another output name a
wrong place, a launch refuses a game whose corners are of another output than
the one it stitches, and the NVIDIA run drops them. The desktop's footer
chooses them again, in the same run. **Select scoreboard** sends `playcropper0
scoreboard-reselect=1`, the cropper opens the selector at its next picture,
which is the turned output's, and the page shows the turned output's snapshot,
which the mask's pass saved. `ScoreboardSelector::Save` takes the corners for
the game's output, now the turned one. The cropper reads them back and draws
them, and the run prints `HSTREAM_SCOREBOARD_SELECTION status=committed
generation=G` when G is the output it was on when the selection was asked for
(`ScoreboardSelectionWatch::Expect` takes that output with each request). The
cropper applies the scoreboard value an epoch carries once, at the first frame
that carries it, so corners chosen after that frame stay.

A run that reads the board through a layout
([scoreboard readings](scoreboard-readings.md)) follows the same frames, and
so does the tone. The stitcher holds the corners it leaves untoned for the
rotation they were given under, and puts the corners a frame's own epoch
carries first. A turned output's epoch carries none (`0,0,0,0,0,0,0,0`), so
the stitcher tones the turned output whole, and no frame of it is left
untoned where the board was. The cropper resets its reader with the corners
it drops: the frames of the output the run leaves are read to the last, at
corners the stitcher left untoned, and from the turned output's first frame
no reading is published and the generated graphic is gone, until corners are
chosen there. The cropper opens no selector for that by itself, and a run
with the scoreboard dialog switched off does not stop for the missing
corners, as it does at the first frame of a game that has none.

The stitcher has corners later than the cropper, so each stitched frame says
whether the stitcher toned it and inside which corners it did not
(`stitching::StitchedScoreboardTone` on the frame's stitched-output payload).
The cropper gives its reader a frame that was not toned, or one whose untoned
corners are the reader's. Any other frame is passed over and resets the
reader: nothing is published until the first frame the reader is given
([scoreboard readings](scoreboard-readings.md) has the rule and the two lines
the cropper prints). A selection's reading therefore never comes from the
picture the cropper held, which was stitched before the corners were chosen.

The runner gives the corners chosen on the turned output to the stitcher at
its next turn, as it gives every selection (`give_selected_corners` in
`program/StreamingProgram`), and the stitcher holds them for the turned
rotation. The turned output's epoch still carries its own corners, none, and
those come first, so the runner then gives the stitcher that epoch again with
the chosen corners as its own (`EpochWithChosenCorners` in
`program/LiveRotationEpoch`, on
`stitching::live_output_epoch_with_chosen_scoreboard`). The rotation and the
authorization are the ones the stitcher has, so it makes no mask and the run
counts the same output. The stitcher leaves the corners untoned from its next
pair, and the cropper takes them once more at the first frame that names them,
where its reader reads again. The run says `hmstitcher: scoreboard corners to
leave untoned:` and then `hmstitcher: scoreboard corners given as its output
epoch's own:`, each with the corners. An epoch that carries no corners is left
as it is, the launch's and the turned output's own angle sent again without an
authorization: under it the stitcher uses the corners it is given. The NVIDIA
application does the same in `remember_scoreboard_selection`, where its
stitcher leaves the board untoned: it gives the running stitcher the epoch it
records for a rebuilt one ([scoreboard readings](scoreboard-readings.md) has
its run on an RTX 5090).

The stitcher takes corners it is given as belonging to the rotation of the
output it was last given. This runner gives it both, on one thread, in an
order that keeps them together. At launch the corners are the last of the
stitcher's private settings, behind the rotation, for Program and for
Stitched playback: the element hands its stitcher those settings in their
order (the one-pass switches and the kept mask frame's limits, then the
rotation, `emit-frame-pair-meta` for a launch that captures, then the
corners), and after them only its own high-bit switches and the tone. During
the run the admission of an epoch first hands over what a selection saved (no
selection is pending by then, so the save has been reported), and
`ScoreboardSelectionWatch::TakeSelected` returns only corners saved for the
output the stitcher was last given: corners of an output the run has been
turned away from are dropped there, as the turn drops them from the game and
at the cropper. `scoreboard_selection_watch_test` holds the watch's half. Of
the runner's half, the launch order is seen in the runs below and was also
replayed by hand on the element, with an algorithm that prints what it is
handed, and three cases of `amd_live_rotation_test` hold the launch order and
the hand-overs by what the reader then reads (below).

On the RX 9060 XT a Program run of `blackhawks-e1` that read the Vallco board
ten times a second was turned by one degree, with `live_rotation_desk` as the
desktop. The 40 readings before the turn were right in every field, and the
board the reader sampled had 2.36% of its values at 250 or more. The epoch was
admitted in 6 ms without a wait, the turned output's mask took 10.4 s, and the
cropper dropped its corners at that output's first frame: its first 20 pairs,
0.3 s of the game, were completed without a reading. A selection asked for
there was answered with the game's corners turned by the same angle. The
cropper passed over the selector's own picture and the pair behind it, the
stitcher was given the corners and its epoch with them meanwhile, and the
cropper took the corners from that epoch at the second pair behind the
selector's picture, where the reader read again. The 41 readings of the next
four seconds were right in every field, by what the board showed from 0.3 s
before each to 0.11 s after, and the board was untoned (2.26%; a toned board
has 4.22%). The turned output's own angle was then sent again, which needed
no authorization and was admitted in 6 ms: the board stayed untoned (2.33%),
and all 50 readings that followed were right in every field.

Around 53:32 of that game the clock stands at 4:28, which a toned board reads
as 4:23 for seconds at a time. Turned and selected there, the run passed over
two frames, then gave 71 readings right in every field from a board with
1.55% of its values at 250 or more, and 31 more after the same angle (1.66%).
A selection 225 pairs into the turned output, at 53:36.5, once read 4:23 from
the picture the selector held. It now gives no reading from that picture: the
reader passed over two frames and was right on the 33 readings after them. A
copy of the game without corners, started at 53:36, read 4:28 on its first
reading, one frame behind the selector's picture, and was right in every
field on all 50.

Launched at one degree on the game such a run leaves, Program read the 60
readings of a six-second window right from an untoned board (2.36%), and
Stitched playback at that rotation showed the board untoned (2.30%): at a
rotation that is not zero the launch's corners reach the stitcher behind the
rotation they belong to, in both modes. The game was left with the turned
output, its mask, the corners chosen on it and its own rotation unsaved.

`amd_live_rotation_test` has three cases for this, on its own game with a
one-cell layout, the overlay hidden, a reading due at every pair and the
largest exposure on the stitcher, a gain of 2^0.65. With a tone on, the
cropper gives its reader a frame only where the stitcher left the reader's
corners untoned, so a reading at a pair says what the stitcher did to that
pair's frame. The baseline's tone changes no pixel, and a run launched with
it reads every frame whatever the stitcher was given.

`read_through_turn`: the launch is at a rotation that is not zero, and every
pair up to the turned output's mask has a reading, so the launch's corners
reached the stitcher behind their rotation. From there until corners are
chosen on the turned output none is published. After the selection the
cropper says that its readings wait, passes over the picture the selector
held and the pairs stitched before the hand-over, three frames on the RX 9060
XT, and the reader then reads at every pair. The stitcher is given the chosen
corners once, and then its epoch with them, once. The turned output's own
angle is then sent again, an epoch without corners, under which the corners
the stitcher was given are all that leaves the board untoned: the readings go
on, 30 over the last 36 pairs, and the reader does not wait again.

`untoned_after_turn`: sixty pairs after the selection on the turned output a
pause keeps the board the reader samples (`scoreboard/PausedLayoutFrame`).
The turned output's own angle is sent again, and sixty pairs later a second
board is kept. The exposure is then taken off the running stitcher, and a
third is kept. The three have the same mean level, 153.12, 153.28 and 153.26
on the RX 9060 XT, where the gain would give 199.06. There the cropper took
the corners from the epoch at the second pair behind the selector's picture,
and at the third in another run.

`selected_then_turned`: a first selection is saved on the launch's output,
whose epoch carries no corners. The reader waits for the frames stitched
before the hand-over, two on the RX 9060 XT, and then reads at every pair, 28
readings before the next step. A second selection is asked for. With the
selector's page open the desk authorizes a rotation, the page is answered, and
the epoch is sent again for every refusal until the run takes it, which is at
its first turn after the selection has ended. The stitcher's line for the
saved corners stands ahead of the admission's record, and the launch's epoch,
which carries no corners, is not given again.

All three pass on the RX 9060 XT, and all three fail there on a runner that
never sets the stitcher's `scoreboard-ungraded-polygon`, one edit built
outside the checkout. `read_through_turn` then has one reading after the same
angle and a second wait ("The corners chosen on the turned output were not
read under that output's own angle"), `untoned_after_turn` measures 199.32
under the same angle ("The board the reader samples under the turned output's
own angle is toned"), and `selected_then_turned` has no reading at the
corners chosen on the launch's output. With the launch's corners put ahead of
the rotation in the stitcher's settings, `read_through_turn` has no reading
on the 12 pairs before the turn ("The launch's corners were not read at every
pair of the output the run left"). Earlier edits of the runner and the
cropper were run against these cases as they were before they measured the
reader: the hand-over removed at the run's turn or ahead of the epoch, the
corners taken for the launch's output, the epoch not given again, and a
cropper that keeps its corners for the turned output's first frame each
failed a check that is still there. None was run on the Radeon 780M.

A rotation and a selection do not overlap. Whichever comes second is refused by
name and changes nothing:

- An epoch while a selection is pending: from an accepted request until that
  selection has ended, and from the launch of a game without chosen corners
  until its first picture has left the cropper, with or without a selection.
  `hmstitcher0 stitched-output-epoch: the stitched output is not turned while
  the scoreboard's corners are being chosen`. An epoch in one command with
  the request is refused the same way. Such a command could apply nothing in
  any case, since a request for the selector cannot be put back and a batch
  of several assignments must be undoable; the refusal is the epoch's, by
  name, ahead of the admission's check of the game. The page shows one output, and
  `ScoreboardSelector::Save` refuses corners for another (`Stitched output
  changed while the scoreboard selector was open`), so that nothing could be
  saved at that page any more; behind an open page the frames an epoch's answer
  waits for do not pass either. The refusal stands among the admission's
  others, ahead of its check of the game and of its wait. The desktop rolls
  its authorization back and puts the control back, as after any refusal, and
  the page stays open with the corners it started from.
- A request for a selection while the output is being turned: from the epoch
  until the outputs have taken every frame of the output the run left.
  `playcropper0 scoreboard-reselect: the stitched output is being turned`. The
  cropper would open the selector at its next picture, which can still be one
  of the output the run is leaving, whose corners the turn retires. The footer
  shows the refusal, and the request is taken once the turned output plays.

Program's property commands now refuse `scoreboard-perspective-polygon` alone:
the corners are the selector's to save. Stitched playback, which has no
cropper, refuses the request for a selection too.

One window in the cropper is left as `master` has it, for whoever touches it
next. The cropper ends a selection by posting the end of its phase and then
clearing its own flag (`SelectionActivity`'s destructor in `playcropper.cpp`),
and it drops a request that finds the flag set. A request set between those
two statements is acknowledged and dropped after the watch has ended the page:
no page opens for it, the watch goes on expecting one, and with this change
every epoch is refused meanwhile, until the next request's page has been
answered. The two statements are adjacent, and no run has shown it.

#### When the stitcher is given an epoch

Given another epoch, the stitcher's worker makes that output's mask when it
begins its next pair, and holds the game's artifacts for as long as that
takes. `hmfieldmask` reads a frame's mask from the game for the first frame of
an output and for the run's first, and holds it for the frames behind. A frame
that has that read ahead of it when the worker goes on would wait out the
mask, find the mask of another output and end the run. So the runner gives the
stitcher an epoch once no such frame is on its way (`OutputEpochs::Unread`):

- At the start of a run, the run's first frame: once a pair has been given to
  the cameras, the epoch waits until a frame has passed the reader, a pair on
  its way to the stitcher or inside it included, because the stitcher reads
  its epoch when it begins a pair. An epoch that is here before the run's
  first pair is given at once, and the first frame is the changed output's.
  That frame carries the authorization it was turned under, and the reader
  takes the mask that epoch published for it. Where the run was turned away
  and back before its first pair, nothing was published and that mask is the
  launch's own. A run that follows its own
  calibration holds the first mask it loads to the one the calibration
  selected, and asks that of a frame without an authorization alone: a script
  that turns such a run before its first pair gets the turned output too. No
  window can, since the calibration dialog is modal until the restart is
  acknowledged, and no hardware case does: the reader's row holds it.
- After a change, the changed output's first frame, from the publication of
  its mask (the game then names an output the run has pending and has not
  played) until that frame has passed the reader. With a stitched archive a
  queue stands between the stitcher and the detector, and the frame is on its
  way while the worker goes on.

A playing run whose reader holds its output's mask answers at once: the frames
behind the first read nothing. A change whose mask is still being made is not
waited for either: the new epoch's authorization has superseded it, and the
epoch is answered while the worker works. The wait is on the thread that reads
commands, which reads no other command and no Stop meanwhile, and is for one
frame's way from the cameras through the detector: for a run's first frame it
was up to 0.13 s on the RX 9060 XT and up to 0.4 s on the Radeon 780M in the
runs of the code as it is, this change's and its review's, and 0.58 s once on
the 780M before the scoreboard selection was merged in. Its bound is
`runtime.amd.operation_timeout_ms`, after which the epoch is refused and
nothing was given to the stitcher; the desktop's three seconds come first, and
it then stops the run. Where the graph fails or ends during the wait the epoch
is refused too, and the run ends with the graph's own error.

What is read for one output is not used on another. `hmfieldmask` loads the
mask saved for the frame's generation. The cropper takes the scoreboard value
each frame's epoch carries, which retires the corners at the first frame of a
changed output. The play tracker rebuilds its rink guide and starts a new
geometry in a recording when a frame's output changes. The mini-map reads the
frame's generation. The preview's Rink layer tints a frame only with the mask
read for that frame's output, and the runner reads the changed output's mask
when it plays. A seek gives the play tracker a recording's camera only where
the recording is of the output the run is on then.

The saved-mask reader of `hmfieldmask` had two rules no run could reach while
the epoch was refused. They were in `DsFieldMaskProcessSavedFrame`, in a file
both backends compile: the element called that function then, and it loaded
the mask itself. The element's reader is `ProcessPlayedFrame` now, and that
function loads nothing (below). It asked that a frame's authorization be the
pending one, which the mask's publication has just retired, and it compared the
fingerprint of the mask a restart selected at every load. A frame that carries
an authorization now takes the mask saved for its generation, as NVIDIA's
reader does for every frame, and the fingerprint is asked of a context's first
load where the frame carries no authorization. A frame
of the output whose mask the context holds takes that mask, whatever
authorization it carries, and the game is not read for it. The stitcher makes
no second mask for the output whose mask is the saved one, the desktop asks
for the angle the completed output has without an authorization, and it can
have authorized the next change before such a frame reaches the reader. Until
this was so, the control set to the angle the output had and then to another
ended the run (`hmfieldmask0: ABORTED: A live stitched-output authorization
owns artifact publication`).

A frame without an authorization that has to read the game, which is the
run's first, is ordinary playback. It was refused while any live authorization
was pending. The desktop writes its authorization when the control is turned
and asks only that the run's process is there, so a control turned as the run
started ended the run with the same words. Such a frame is now held up only by
an authorization for its own output, whose mask then has another owner (the
reader's test of a reauthorization of the same output stands). An
authorization for another output does not own this output's mask: the load
refuses a saved mask that is not the frame's output's, and NVIDIA's reader
takes the frame. What is pending is read before the mask and after it, under
the settings' lock, and the mask is taken where both reads agree; where an
authorization was written in between, the mask is read again. Three changes
during one frame's reads are followed; a fourth ends the run by name. The window
writes its next authorization only once the command before it is answered
(`flushScheduledRuntimeControls`), and the first command's answer waits for
the run's first frame, so a control turned away and back as the run starts
cannot name that frame's own output before the frame has its mask.

None of that rule is in NVIDIA's plugin. The rule for which saved mask a frame
takes is `gst-fieldmask/PlayedMaskReader.cpp`, and the read of the settings is
`gst-fieldmask/PlayedMaskLoad.cpp`: a library of their own, `:played_mask`,
which the AMD mask element and the reader's test link. The reader fills the
shared context with the frame's mask under the frame's own names and then
calls the shared `DsFieldMaskProcessSavedFrame`, which loads nothing. It
refuses a context that does not hold a mask for the frame's output,
calibration and authorization (`FAILED_PRECONDITION: Saved rink pruning
requires a context that holds the frame's saved mask`), without reading the
game; then it checks the frame's size, prunes and attaches. The reader's test
holds the refusal, with the artifacts' lock held around it.

The reader is a library of its own because `libnvdsgst_dsfieldmask.so`
compiles `dsfieldmask_lib.cpp` and links its library whole, and both ways of
putting the reader's code there changed functions NVIDIA runs without a line
of theirs being touched. In the reader's file, the settings' parser changed
how the compiler laid out the file's other functions. In a source of its own
inside the same library, the parser's header functions were the first copies
the plugin's link met, and the linker gave them to every caller in the plugin:
sixteen functions, thirteen of them reached from NVIDIA's own reader. So the
change that brought the reader left that file as `master`'s but for the
context's layout, which went into a header (`dsfieldmask_ctx.h`) included in
its place. It kept the load playback had before an output could be turned
during a run, in `DsFieldMaskProcessSavedFrame`, where nothing reached it and
no test ran it, and fourteen empty lines behind the include that held the
file's three `assert`s to `master`'s line numbers: the plugin was `master`'s
file byte for byte.

The load and the empty lines went with the first change after it that alters
NVIDIA's plugins on purpose, the one that stopped the stitcher announcing a
rotation's mask as a calibration ([the desktop's end-to-end
checks](hstream-ui-e2e-testing.md)). Measured on the linked plugin, by symbol,
against the commit before: in the optimised build, which is the one packaged,
`DsFieldMaskProcessSavedFrame` is the one function with another body, on x86,
where the compiler splits a cold part off it, and in the Jetson configuration,
and on x86 the plugin's procedure linkage table has one entry fewer, the
load's. In a build with assertions compiled in, the two functions that hold the
file's three `assert`s, `prune_detection_boxes` and `DsFieldMaskProcessFrame`,
hand `__assert_fail` lines 61, 62 and 242 where they handed 76, 77 and 257, and
differ in nothing else. No NVIDIA product calls `DsFieldMaskProcessSavedFrame`.
The stitching library's function that load called,
`load_authorized_field_mask_for_loaded_generation` (`ConfigureStitching.cpp`),
is left where it is and has no product caller any more: only
`FieldMaskPersistenceTest.cpp` runs it.
The rule for what comes next is unchanged: AMD-only code stays out of that
library, and a change to it is measured on the linked plugin, not on its
objects alone.

A launch reconciles an authorization its desktop left behind, as the NVIDIA
launcher does (`reconcile_inactive_live_stitched_output_authorization`): the
corners it had retired come back and the authorization goes.

A rotation during Play is not saved, on either backend. The game keeps its own
rotation, and the launcher's record
(`stitching.generated_field_mask_post_stitch_rotate_degrees`) still names the
launch's, beside the mask of the turned output: the shared transaction writes
neither. The next launch at the game's saved rotation reads the rotation of
the mask's own output and makes the mask again, on AMD
([Saved post-stitch rotation](#saved-post-stitch-rotation)) and, since
[https://github.com/cjolivier01/HockeyMONStream/pull/688](https://github.com/cjolivier01/HockeyMONStream/pull/688),
on NVIDIA. Before that change the NVIDIA launcher compared its rotation with
the record alone and found nothing stale: after its own rotation from 3 to 5
degrees during Play on the RTX 4090, its launch at the game's 3 made a mask
pass, was refused the mask's publication ("Cannot replace a completed
stitched-output generation outside a pending calibration epoch") and ended as
a failed run after five minutes, and on the game the RX 9060 XT had turned it
did the same. Those two launches were this change's, at the `master` of
December 22. With that change the launch at the saved rotation makes the mask
and plays, by that pull request's description; the two launches were not made
again.

Checked on 2026-12-23 on `ripper` (RX 9060 XT) and `rocky` (Radeon 780M).
`amd_live_rotation_test` takes the one-pass calibration test's environment
(`HM_GAME_DIR`, `HSTREAM_AMD_TEST_GAME_ID`, `HSTREAM_AMD_TEST_START_SECONDS`)
and calibrates a private game of the two cameras at 2 degrees.
`live_rotation_desk`, a test tool, stands in for the desktop: it makes the
three calls `LiveRotationConfigOwner` makes, in a process that owns the
authorizations it writes and, as the desktop does, the game's claim. On both
GPUs:

- A rotation committed during Play. While the mask was made the run refused a
  seek, took another property and was paused, each answered at once. The mask
  was finished during the pause. No frame was reported from the pause's
  acknowledgement until an epoch sent a second and a half after the mask was
  refused, and after the resume the seek moved. The game held the turned
  output's mask, the corners were retired and the game's own rotation was
  left.
- An epoch the game does not back, and one that is not the last assignment of
  its command, were refused and changed nothing. An epoch the game backs, in a
  command whose other assignment could not be applied, was forgotten again:
  the seek asked next moved.
- A second rotation asked for while the first one's mask was on its way: the
  run ended on the second.
- A Stop while the mask was being made: the mask was published and the pairs
  behind it were not played. A time limit and the recording's end take the
  same path and were not run.
- The same Stop with `runtime.amd.operation_timeout_ms` at three seconds. Stood
  still for four seconds while the mask was being made (its processes stopped
  by a signal), the run ended normally. Stood still for as long after
  `HSTREAM_AMD_ROTATION status=ending`, it ended with "Timed out draining
  streaming Program graph".
- The control set to the angle the output had, and then to another, at once
  and 0.4 s after its authorization: the run played on to the second mask.
- A rotation asked for as the run started, with its authorization written at
  the run's `HSTREAM_AMD_PREPARATION state=ready`: the epoch right behind it,
  0.3 s later, and with a Program and a stitched archive. The run turned each
  time. With the saved mask's reads slowed by a second and a half
  (`HM_TEST_FIELD_MASK_PRE_DECODE_DELAY_MS`, the stitching library's own test
  delay), the epoch's answer waited for the run's first frame to have its
  mask. With those reads at four seconds and the run's deadline at two, the
  epoch was refused by name, nothing was made, and the run played on. With
  the run aborted by a signal while the epoch waited, the epoch was refused
  and neither set nor acknowledged ahead of the run's end.
- Two rotations with a stitched archive, the second asked for as the first
  one's mask was published: both archives hold every played frame.
- A rotation asked for while the scoreboard selector's page stood open: the
  epoch was refused by name, the page still served the corners it had started
  from, and once it was cancelled the run played on with the game as it was.
- A rotation asked for in one command with a request for the selector, and as
  the command behind such a request, before its page was open: refused by name
  both times, the first command applying nothing. One page opened, and once it
  was cancelled the same rotation was admitted and the output turned.
- A rotation asked for as a run started on a game without corners, with the
  overlay on: refused at `ready`, before any page was open, and again behind
  the first picture's page, which opened with no pair completed before it.
  Once the page was cancelled the output was turned.
- A scoreboard selection after a rotation, in a run with a Program archive. A
  request sent while the mask was being made was refused by name. Asked again
  ten frames into the turned output, the page showed the turned output's
  snapshot, the corners saved there were reported for the turned output, and
  the archive shows the board from the very picture the cropper had held: from
  that frame on its board is within one 8-bit level of the board in an archive
  of the same pairs launched at the turned rotation with those corners, and
  before it a hundred levels and more away.
- A capture of the preview asked for while the mask was being made: answered
  within a fifth of a second, ahead of the mask.
- A capture of the preview in a run paused as the mask's model started, asked
  for a second and a half after the mask was finished: answered within a fifth
  of a second with no frame taken in between, and the resume brought the
  turned output's frames.
- A rotation of a game whose mask is of the first frame, not of a selected
  time: the mask was made from the frame being stitched.
- Stitched playback turned its picture and made no mask.
- The rotation the game already had needed no authorization and made nothing.
- A desktop that ended in the middle of a rotation: the next launch put the
  corners back.
- The preview's Rink layer took the changed output's mask.
- A recording kept each output's geometry, and every frame under the one it
  was stitched as.
- A seek took a recording's camera only where the recording was of the output
  the run was on then.
- A newer authorization written while the first mask was being made: its epoch
  was answered at once, the first publication was superseded, the dropped pairs
  were counted and the archive held the rest, each picture at its own pair's
  time and the sound as long as the pictures with their gap.
- The same without an archive, and a seek after it: the pairs dropped before
  the seek were counted at the run's end.
- The default runner refused the epoch and the run went on.

The same rotation, from 3 to 5 degrees during a Play of the game NVIDIA saved
at 3 degrees, was given to the RTX 4090 and to both Radeons. After it either
Radeon's saved settings agree with the RTX 4090's in 178 of 180 leaves. The two
that differ are the mask's bounding box and centroid, and the two Radeons made
the same mask byte for byte.

The desktop turned its own Rotation control through the real window on the
RTX 4090 with the NVIDIA CLI and on both Radeons
(`HSTREAM_UI_E2E_LIVE_ROTATION=1`, below): the control was applied, the mask
was made and the run went on. Against a runner that refuses the epoch that
case fails where it requires the control to be applied.

Limits. The default runner (`AmdProgramGraph`) has no rotation during Play. It
answers the desktop's command as one it does not have, and the run goes on;
the desktop then rolls its authorization back and puts the control back, by
the window's code: no window was run on that runner, and the test's stand-in
takes the authorization back. That runner
plays an unrotated game that records no telemetry and whose scoreboard has
saved corners or is switched off. Four launches run the shared graph: one
that records telemetry, as the desktop's Play with DriveGPT capture does, one
whose stitched output is rotated, a Program launch that draws or reads a
scoreboard without saved corners, and one that asks for it
(`HSTREAM_AMD_PROGRAM_RUNNER=streaming`, or the streaming binary). After a
rotation the scoreboard corners are gone on either backend, until the footer's
Select chooses them again on the turned output. A board read through a layout
is then read untoned, from the first frame the stitcher left untoned at the
chosen corners, two or three pairs behind the selector's picture
([above](#the-scoreboards-corners-and-a-rotation)).

<a id="what-the-window-makes-of-a-rotations-mask"></a>
A rotation's mask is no calibration to the desktop's window, with either
backend's runner: a turn of the control leaves no calibration pending and
opens no progress window, and a Stop is offered its publication. The stitcher
announces no calibration for a mask it makes under a live rotation's
authorization while it plays, on both backends: none of the three records of
a launch's mask, and no completion message
([the desktop's end-to-end checks](hstream-ui-e2e-testing.md) have what it
prints instead and the hardware case). `amd_live_rotation_test` holds that
on the AMD runner: a run it turns must print no `HSTREAM_CALIBRATION` record
from the first epoch the run admitted, and the records of a launch's own
calibration come before that. A failure of such a mask prints the
calibration's `failed` record wherever the mask ends, and the window claims it
at the rink-mask stage; a cancelled mask and one whose publication a newer
rotation superseded print no record. Two returns of the mask's block are left
as they were, inside a preparation pass's capture, which only the pass guards:
on NVIDIA an epoch set between a preparation pass's completion and its
teardown would bring a rotation's mask to them, and a failure there prints
neither a start nor a failure record. The window writes no line of its own
while such a mask is made: its line came at the start record, so the operator
has the stitcher's own lines in the runtime log and nothing else while the
picture stands. The rule the window was given while
stitchers announced such a mask
([https://github.com/cjolivier01/HockeyMONStream/pull/692](https://github.com/cjolivier01/HockeyMONStream/pull/692))
stays. It guards against a runner built before that, and it leaves the
stitching library's notice that the rink model runs on the CPU, a start record
inside a rotation's mask on an NVIDIA GPU without room for the model, to the
rotation; it can go when neither can reach the window
([the three readers](web-preview.md)).
The change is in `StitcherPriv::GenerateOutput`, in the source both backends
compile: the condition, and a lambda that reports a rotation's failure, which
reads a result through two small overloads near the top of the file. Of the
functions both have, NVIDIA's plugin built with assertions differs from the
one before in that function alone; it gains 34 functions, the lambda's, the
overloads' and what they instantiate, and the lines that function's
`assert`s name move by nine. Its optimised build differs in more:
`stitcher.cpp` is one translation unit compiled at `-O3`, the compiler decides
what to inline over the whole unit, and an edit of one function lays other
functions of the file out again, none of which has a changed line. Five ways
of writing the condition's first form were compiled and each moved other
functions, as the form that stayed does.
What the runner does at that Stop is its own. The AMD runner has no deadline
for a mask that is being made and lets it finish before the stream's end. The
NVIDIA application gives the end of the stream five seconds: a mask that ends
within them is drained and the run is published, and one that outlasts them
ends the run as failed, so where the game is stored decides it. By that pull
request's description the mask took 3.3 to 4.0 s on the RTX 4090 with the game
on its local disk, where the Stop was published, and 7.0 to 12.6 s with the
game on the network home, where it was not; its review ran the local-disk
Stop, and the runs on the network home are its author's. The window kills a
run that has not ended thirty seconds after Stop
(`hstream_ui.runtime_controls.stop_timeout_ms`), which bounds both backends.

`hstream_ui_test`'s `HSTREAM_UI_E2E_LIVE_ROTATION` case plays a private copy of
a calibrated game through the real window with DriveGPT capture and no video,
and prints what the window had at each point ([the desktop's end-to-end
checks](hstream-ui-e2e-testing.md)). It has four modes: `=1` turns the Rotation
control by two degrees once frames flow, `=twice` turns it a second time once
the first mask is made, `=mask` clicks Stop while the turned output's mask is
being made, and `=0` is the same Play and Stop without a turn.

The four modes ran on December 24, 2026, with this stitcher: with the NVIDIA
runner on the RTX 4090, the game on local disk, and with the ROCm runner on the
Radeon 780M and on the RX 9060 XT, the game on the network home. In all twelve
runs no record of a rink-mask or calibration stage came from the turn on, no
calibration was pending and no progress window was up at any point the case
reports, and the Stop was offered its publication and published. By the
stitcher's own line a mask took 3.2 to 3.3 s on the RTX 4090, 7.5 to 7.9 s on
the Radeon 780M and 13.7 to 15.9 s on the RX 9060 XT. `=mask` clicked Stop 12
ms after the read-back record or sooner; the run ended 3.9 s after the Stop on
the RTX 4090, 7.7 s after it on the Radeon 780M and 15.5 s after it on the RX
9060 XT, and was published on all three. On the Jetson Orin, with its NVIDIA
runner and the game on local disk, `=0` and `=1` ran: the turned output's mask
took 15.1 s, no record came, and both runs were published. Against a stitcher
that prints the start record again, `=1` on the RTX 4090 fails at "A rotation's
rink mask must announce no calibration".

## Shared Program configuration

`common/ConfigPath` resolves and updates YAML paths without depending on GPU or
DeepStream headers. `tracking/ProgramCameraMapping` materializes the native camera
document from the effective canonical configuration and its provenance ranks.
The NVIDIA configurator delegates to this same mapping: baseline, user, game and
launch precedence, native same-layer ties and live-box role validation are
preserved. The mapping does not load or merge application configuration itself.

`runtime.amd` in the shared baseline owns AMD GPU selection, decoder/output pool
bounds, operation deadlines, cancellation polling, inference/packet byte limits,
stitch workspace selection and geometric tracking tuning. `AmdProgramSettings`
requires every value from the effective document and validates integer ranges,
timeout conversion and association settings before GPU preparation. It does not
select an application backend or change NVIDIA/Aspen behavior. The raw Program
qualifier now consumes these settings; its input/model paths and codec/output
choices remain explicit qualification arguments. The ROCm CLI resolves application
configuration and owns these components for both direct and desktop playback.

## Reusable Program processor

`program/AmdProgramProcessor` is the synchronous compatibility facade used by
the raw-camera qualifier. It composes independently owned `AmdStitcher`,
`AmdDetector`, `ProgramTracking` and `AmdProgramRenderer` stages. The normal CLI
uses the GStreamer elements described below. `Process` consumes a paired
VA sample from each original camera and returns compact observation metadata;
`Render` can draw the completed GPU panorama repeatedly into exclusively owned
NV12/P010 output buffers at caller-selected sizes. A full-panorama render uses
the existing no-crop transform. Input/output transfers and primaries must agree;
this stage converts YUV matrices/ranges but is not a tone mapper.

The owner pins and validates saved control maps and the exact-generation rink
mask before GPU preparation. It currently requires the current unrotated saved
geometry: a launch whose stitched output is rotated goes to the shared graph
instead ([Saved post-stitch rotation](#saved-post-stitch-rotation)). The AMD
CLI runs calibration before this playback path. A rotation during
Play is the shared graph's ([Rotation during Play](#rotation-during-play)): this
owner has none, and reconstruction on changed source caps remains open. The shared `RinkMaskInputStore` validates
and copies exact retained selected-time panoramas without a GPU dependency.
The selected-time capture and the mask made again after a rotation during Play
use it on both backends: the shared stitcher reloads the retained panorama
through HIP in a ROCm build. The caller owns source identity, stereo pairing, timestamps,
output pools and decoder/sink lifecycles.

`AmdStitcher::Create` locks the saved artifacts with
`lock_stitching_artifacts_for_stitcher` and fills hm-cupano's control masks
through `stitching::LoadControlMasks`: the lock and the loader of the shared
`hmstitcher` element (`docs/dynamic-one-pass-stitching.md`). It loads a
generation in either form `docs/game-storage.md` lists, the uncompressed files
with RGBA remaps and the compact files of an in-process render. For saved games
the stage opens the existing files. A fresh calibration uses the shared stitcher
and validates the resulting maps before playback.

Checked on `ripper` (RX 9060 XT, `gfx1200`, ROCm 6.4.1, Ubuntu 24.04) on
2026-12-13 with the default ROCm CLI and two private copies of
`caha-golden-bears` on the NFS home, calibrated by the NVIDIA CLI on another
host from the same solve, one in each form. Each run encoded 120 frames at
3840x2160 with `apply_camera.crop_output_image=0`, so the Program picture is
the whole 16526x5418 panorama:

```bash
HM_GAME_DIR=<copy's root> hstream-cli -g caha-golden-bears \
  --options=telemetry.enabled=0 --options=pipeline.hmplaycropper.show-scoreboard=0 \
  --options=apply_camera.crop_output_image=0 \
  --options=video_out.output_video_path=/var/tmp/<run>/program.mp4 \
  --enable-sinks=ENCODE_FILE -t 2
```

| Build | Generation | HEVC stream MD5 | Frames, track observations |
| --- | --- | --- | --- |
| before the change (`1e6a5f796`), twice | uncompressed | `2f636f641c06f45d2e434156be90153d` | 120, 2,469 |
| with it (`0922e80be`) | uncompressed | the same | 120, 2,469 |
| with it, twice | compact | the same | 120, 2,469 |

The encoder repeats itself bit for bit, so equal streams are equal panoramas:
the stage stitches an uncompressed generation as it did, and a compact one to
the same picture. The 120 `HSTREAM_AMD_FRAME` records are identical in all
five runs. `hip_program_fixture --configured ... --verify-reset`, which also
creates the stitcher by itself, passed on the compact copy on its fifth run.
The four before it stitched their 60 pairs, closed the MP4 and then stopped at
the fixture's seek with `Playlist chapter changed after discovery` for one of
the copy's chapters: the VA playlist's chapter identity check, in code this
change does not touch. `one_pass_stitcher_hip_test` passes before and after.
At `e443e2b70` the saved-graph test still expected a red arena edge. The
shared Play overlay draws it in RGBA (120, 126, 136, 255). Checking the
three color channels at the original pixel on the odd-width panorama passed
on the RX 9060 XT and the Radeon 780M.

The lock's records, in seconds, over four loads of each copy at load averages
of 3.3 to 5.8. Each copy's first load on that host, which read the files from
the server for the first time and rebound the sidecar, is left out: 15.7 s for
the uncompressed copy, 14.2 s of it the copy to local scratch, and 3.2 s for
the compact one.

| Record | Uncompressed, 1.3 GB | Compact, 25 MB |
| --- | ---: | ---: |
| `load-source-check` | 0.55 to 1.32 | 0.62 to 1.19 |
| `load-snapshot` | 1.63 to 2.12 | 0.18 to 0.40 |
| `load-snapshot-check` | 0.44 to 0.54 | 0.23 to 0.34 |
| `load-identity` | 0.69 to 0.76 | 0.02 to 0.05 |
| The four | 3.7 to 4.7 | 1.0 to 1.9 |

Both copies kept their generation token and fingerprint on the second host,
and their artifacts their bytes. Its first load rewrote the sidecar's
bindings, in which only the device number differs: the same NFS file is
device 98 on one host and 87 on the other.

`Reset` clears camera/object histories and the last renderable frame after a
seek, preserving model compilation and stitch allocations. Object IDs are not
reused. Processing failures retire the owner; a reset cannot revive failed GPU
state. Input imports fence their stream on every exit, and destruction drains
work before freeing workspaces and the detector's stream. No full video frame
returns to CPU memory.

Append `--verify-reset` to the raw qualifier command to exercise reader seeks,
processor reset, monotonic IDs, repeated Program/full-panorama renders, rejected
transfer changes and failure retirement. On the 120-pair hockey clip, all 120
per-frame detection/tracking/crop log rows match the earlier composition. This
facade and the ROCm CLI GStreamer graph share the same stage implementations.

## Chapter video clock

`media/Mp4VideoTrack` reads ordinary local MP4 video headers with libavformat. It
never calls `avformat_find_stream_info`, opens a decoder or launches a process.
Video duration, start time, frame count and rate come from the video track; an
audio tail cannot move the next chapter's origin. Unknown/overflowing timing,
ambiguous video tracks, incompatible FFmpeg ABI and unsupported codecs fail.
Preparation has an explicit deadline and cancellation callback.

`gpu/vaapi/VaVideoPlaylist` owns ordered chapters and one reusable VA reader.
It verifies stable source identity during discovery and before chapter opens,
requires matching codec/geometry/frame rate, and exposes a continuous video
clock separately from each retained sample's unchanged file segment/PTS. Seeks
at a boundary select the next chapter; seeking exactly to the end produces
clean EOS and still permits subsequent seeks. Errors retire the reader and
cancellation is permanent. The raw Program qualifier and ROCm CLI use this owner through `VaStereoVideo`;
application audio now follows this video clock through `media/AudioPlaylist`.

The VA reader consumes non-selected compressed streams through closed valves.
Leaving audio unlinked caused a demuxer error when its tail outlasted video;
using an ordinary sink on the demux thread can instead block preroll before a
reordered video decoder has enough input. Closed valves consume those packets
and events without decoding, buffering or waiting for preroll. They are removed
on each NULL chapter reset. Missing selected video fails immediately. GStreamer
1.24.2's qtdemux can suppress video shorter than 20% of the container as a
thumbnail; such inputs fail explicitly rather than timing out.

The metadata CPU test and VA playlist test create small synthetic files with
B-frames, a 0.2-second video and 0.5-second audio, including a 0.4-second starting
edit. Three chapters produce exactly fifteen frames at 25fps on a 0.6-second
video clock. Tests cover boundary/backward/end seeks, retained pixels, source
replacement, cancellation and twelve additional chapter switches without
file-descriptor growth. Only the test reads one synthetic luma byte. Fixture
preparation uses `/usr/bin/ffmpeg` with libx264/AAC; production playback remains
native and uses VA decoding.

`ProgramLaunchConfig` resolves the shared baseline, per-user overlay, saved game,
native application underlay and ordered launch option groups before GPU work. It
loads camera and inference selections using the declaring layer's reference
roots, applies the shared canonical camera mapping in memory, and preserves
ordered camera chapters and fractional synchronization. Missing/invalid saved
inputs fail startup. `ConfigLayers` now supplies NVIDIA's merge, provenance and
camera-reference primitives as well. This prepares application startup; the
ROCm CLI loads it, as described below.

Configuration validation: all four focused HIP-build checks and four CUDA-build
checks pass, including native configurator persistence. The full local x86 build
passes. Both startup configuration reviews found no necessary fixes. The Jetson
attempt then lacked `aarch64-linux-gnu-gcc-11`, `stubby` was unreachable, and native
SBSA requires an ARM64 host.


The Program qualifier also accepts saved application configuration:

```bash
/tmp/hstream-private-gstva/run /tmp/hstream-private-migraphx/run \
  bazel-bin/src/libs/program/hip_program_fixture \
  --configured vegas-calheat-1 configs/ds_hockey_app_config.yaml \
  60 120 3840 2160 /tmp/program.mp4 \
  --options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml \
  --verify-reset
```

The positional controls are game, application YAML, synchronized start seconds,
frame count, output width/height and a new output filename. Ordered `--options`
groups use native launch precedence. The selected YAML supplies model precision,
preprocessing, thresholds and declared checksummed assets. `ImageInput` reads the
ONNX input name and static RGB dimensions without loading tensor payloads or an
inference runtime. Unsupported preprocessing, class/ROI filters, dynamic spatial
shapes and prebuilt TensorRT precisions fail explicitly. Saved camera settings,
chapter lists, fractional synchronization and blend settings are consumed in
memory; no generated runtime YAML is published.

`StereoFramePlan` selects the left frame at/after the requested start and the
nearest right frame, with deterministic half-frame ties and bounded decimal
rounding correction. `VaVideoPlaylist::SeekFrame` resolves those indices within
each chapter. A global rational timestamp alone is insufficient: three five-frame
30 fps chapters accumulate a one-nanosecond duration rounding difference, and an
accurate seek can otherwise return the previous picture for one nanosecond.
Frame-index seeking combines the original MP4 origin and integer frame offset
on the track clock before converting to nanoseconds. This also prevents an
extra one-nanosecond frame when the starting edit is fractional. It requires
constant-rate metadata and integral frame ticks. Header rates are only a hint:
frame-mode reads also validate actual presentation timestamps, durations and
chapter frame counts. A variable-rate input with misleading constant-rate
headers fails before processing. GStreamer B-frame segment conversion can
produce a one-nanosecond tail of the preceding picture after a seek; the reader
discards at most one such prefix and validates the following full frame.
Tests cover fractional
starts/offsets, ties, nonintegral frame periods, chapter boundaries, fractional
origins and EOS.

The private VA plugin corrects another GStreamer 1.24.2 defect: its
`VAProfileHEVCMain10` branch sets `GST_H265_PROFILE_IDC_MAIN`, producing ten-bit
pixels with a contradictory Main profile label. The pinned patch changes the
constant to Main10. The output test now checks the SPS profile, compatibility
flags and both bit depths, in addition to colorimetry and unchanged compressed
slices. It fails with the original plugin and passes with the private plugin.
Earlier recordings described above had ten-bit pixels but that incorrect profile
label; rebuilt output reports both `Main 10` and `yuv420p10le`.

The configured qualifier and normal ROCm CLI share these components. Installed
AMD discovery remains integration work; desktop routing and the overlay
controls are described below.

Configured validation on the RX 9060 XT: 120 raw stereo pairs from
`vegas-calheat-1` at 60 seconds produced 2,719 confirmed track observations and
119 camera-led crops in 8.17139 seconds, excluding model preparation. The
3840×2160 HEVC file reports Main 10, yuv420p10le, 60000/1001, full-range BT.709
and centered chroma. Seek/reset, repeated renders, increasing IDs and failure
retirement pass. All 17 focused HIP tests and seven CUDA-build tests pass, as
does the full local x86 build. Jetson validation then lacked the cross-compiler,
`stubby` was unreachable, and the SBSA build requires a native ARM64 host.

Review closure for configured startup: rounds one through six corrected asset
path/snapshot consistency, unsupported detector options, alias precedence and
frame-clock rounding. Round seven reproduced misleading VFR headers and
B-frame demux rounding; per-read grid/count validation and bounded prefix
discard address both. Both round-eight reviews found no necessary fixes.

`gpu/vaapi/VaStereoVideo` now owns both camera playlists. It selects frame
indices from saved fractional offsets, advances both sources together, resets
sequence numbers after a seek and ends at the shorter synchronized recording.
A half-failed seek retires both readers. The output clock comes from the frame
index and saved origin, so chapter duration rounding and audio tails cannot
shift Program time. Retained VA samples survive seeks and owner destruction.
The configured qualifier and AMD CLI use this owner. Desktop seeks use its reset
contract, as described below. Hardware tests cover fractional offsets, both
left- and right-limited EOS, 25/30 fps chapter transitions, retained pixels,
backward/end seeks, partial seek failure and cancellation.

The same 120-pair 4K Program qualification with the stereo owner produced
2,719 confirmed track observations and 119 crops in 7.50771 seconds after
preparation. Full x86 build and the three focused source/clock tests pass.
The first stereo review found a tiny-negative-time edge when a saved offset
rounds to an integer frame; the synchronized clock now uses the planner
rounding tolerance at zero, with a passing regression.
Both second-round stereo reviews found no necessary fixes.

`program/VaProgramSink` extracts output ownership from the raw Program qualifier.
It allocates a bounded pool of linear VA surfaces, waits for reuse with explicit
deadlines/cancellation, and routes completed GPU frames to discard, GL preview,
or HEVC or H.264 MP4 output. The encode caller supplies an empty regular file descriptor
and owns naming, exclusive creation and publication; the sink duplicates that
descriptor and requires successful mux EOS before completion. Cancellation and
errors never report successful completion. Preview accepts a native window and
an optional GL display context. No video pixels are mapped or copied to host,
but for the one picture `CapturePresented` reads back on the diagnostic
`@capture-preview-frame` command.

Hardware tests cover five-frame NV12 and P010 HEVC files, duplicate descriptor
ownership, repeated EOS, post-EOS rejection, nonempty-file rejection, timestamp
overflow, exhausted-pool timeout, concurrent cancellation of a blocked acquire,
retained surfaces after destruction and headless EGL/GL preview. The configured
qualifier and AMD CLI use both the stereo and sink owners. Desktop routing,
pause/resume and local seek behavior are described below.

Output review found that the generic VA encoder factory can select another
GPU on a multi-device host. `gpu/vaapi/VaElement` now shares the reader factory
selection with output, matching the pool's canonical render node and refusing
unknown devices. A one-surface GL preview also stalls while retaining its last
picture; preview now requires capacity for the displayed frame and replacement.
Tests verify selected-node identity, no fallback for an unknown node, rejected
one-surface preview and cancellation during a clocked EOS wait. The first real
120-pair run with the output owner closed its 4K Main10 MP4 in 8.18391 seconds
after preparation, with the same 2,719 track observations and 119 crops.
All nine focused output/source hardware tests and the full local x86 build
pass after the fixes. Both second-round output reviews found no necessary
fixes. Jetson then lacked its cross-compiler and a reachable host; native SBSA
requires an ARM64 machine.

## AMD CLI integration

`--config=rocm` selects `src/apps/hstream-cli/AmdPipelineApp.cpp` for the existing
`hstream-cli` target. CUDA builds retain `PipelineApp.cpp`. The AMD entry point
loads baseline, user, game, application and launch configuration. It prepares missing
calibration before opening the Program output. On the default runner it owns one
`VaStereoVideo`, a componentized `AmdProgramGraph` and one bounded `VaProgramSink`
per requested output; a launch it gives the shared graph runs
`program/StreamingProgram`. No steady-state video readback is added. SIGTERM
cancels source/sink waits after preparation; SIGINT drains completed output.
During model compilation the process
retains ordinary signal termination. A desktop parent identity is checked with
`PR_SET_PDEATHSIG` before startup. GLib output and errors join the existing bounded
process diagnostics.

`ProgramOutputConfig` resolves dimensions, bitrate, playback start, preview
clocking, crop, edge rotation and tone. AMD-specific defaults live exclusively
under `runtime.amd` in the shared baseline. Canonical output settings and native
property aliases respect layer precedence; a single canonical dimension preserves
the baseline aspect unless the counterpart was explicitly configured. The
default runner applies tone to the Program output after detection, and does not
reproduce the pre-inference tone changes of the native high-bit stitching
path. A run on the shared graph sets the tone on `hmstitcher0` instead, so its
detector sees the toned panorama.

The command supports saved Program playback with detection, tracking, scoreboard
and source audio. `AmdProgramAdmission` rejects enabled analytics, diagnostic
overlays and other known unconnected stages before preparing the
GPU. It takes what the launch's runner connects, so a launch that is the
shared graph's own passes the drawing switches, the rink framing and a
detector interval it has, and one that plays there for the scoreboard
selector alone is admitted as the default runner admits it.
It also rejects disabling a mandatory Program stage. The example turns the
scoreboard off, so a game without saved corners plays without asking for them:

```bash
bazelisk build --config=opt --config=rocm //src/apps/hstream-cli:hstream-cli
HM_CONFIG_ROOT="$PWD/configs" /tmp/hstream-private-gstva/run \
  /tmp/hstream-private-migraphx/run bazel-bin/src/apps/hstream-cli/hstream-cli \
  -g GAME -c configs/ds_hockey_app_config.yaml \
  --enable-sources=URI-MULTIPLE --enable-sinks=FAKE --start-time=60 -t=2 \
  --options=pipeline.hmplaycropper.show-scoreboard=0 \
  --options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml
```

Use `RENDER` for a GL preview, optionally with `--render-window-id=XID` and
`--render-realtime`. Use `ENCODE_FILE` for the Program archive and
`ENCODE_PROGRAM_4K_FILE` for an independent copy fitted within 3840×2160.
Both use HEVC Main 10. `ENCODE_PROGRAM_MOBILE_FILE` writes H.264 High
within the configured mobile size. Each `HSTREAM_OUTPUT` archive record
reports the codec of its own stream. `ENCODE_STITCHED_FILE` is refused by the
default runner, and by a launch that plays on the shared graph for the
scoreboard's selector alone. A launch that records telemetry, whose stitched
output is rotated or that `HSTREAM_AMD_PROGRAM_RUNNER=streaming` asks for
writes the stitched archive once a launch, the user or the game names its
scaling filter, `pipeline.sink5.interpolation-method`: this CLI's structural
file names none, and until then the launch ends at the missing filter
([the two structural files](#asking-the-standard-cli-for-the-shared-graph)).

`ENCODE_FILE` and `ENCODE_PROGRAM_4K_FILE` produce the same file on this
backend, and selecting both spends two encode sessions on it. With the mobile
ceiling also at UHD the set is three wide: a run asking for all of them gets
three 3840x2160 files from one picture, differing only in that the third is
H.264 and asks a bitrate of its own. The 4K copy fits Program inside 3840x2160
and the shipped `runtime.amd.output` already renders Program at exactly that,
so the two agree on size, codec and profile. They agree on bitrate too
wherever the cameras report one, since both then take the same bits per pixel
over the same pixels; without that metadata they diverge, because sink6
carries a 45 Mbit/s fallback and `ENCODE_FILE` does not. Measured on an RX
9060 XT with both selected, each wrote HEVC Main 10 at 3840x2160 and
19,495,027 bit/s — the same stream twice. That figure is what the encoder
spent, not what it was asked for: those cameras give 3.52 bits per pixel, so
the request was nearer 29 Mbit/s. NVIDIA does not have this, because its
Program is the full crop. Both sinks ship disabled, so a run only pays for it
by asking for both; there is no preflight that notices. Raising
`runtime.amd.output` to the crop size would make the copy a real reduction,
at the cost of encoding Program at that size on one VCN.

The two backends disagree about a mobile size the encoder will not take, and
the shipped UHD ceiling is the first one that can reach the disagreement; at
1080p every VCN accepted it. NVIDIA intersects the configured ceiling with the
card's own H.264 limits and fits the picture inside the result, so it writes a
file smaller than the configuration asked for. Its `g_message` prints the
already-intersected bound as the "encoder maximum", so it cannot tell an
operator whether the card or their own ceiling shrank it; the card's own
limits are logged separately at `GST_INFO` level. AMD has no fit:
`VaProgramSink` reports what the encoder refused and the run fails. The
streaming runner would catch a quietly smaller file anyway, because its
archive readback requires the configured size exactly; the default runner
performs no such readback, so there the sink's refusal is the only guard.
Neither selects an H.264 level. On the RX 9060 XT `vah264enc` accepts
96-4096 by 32-4096 in NV12, so UHD is comfortably inside it there.

`--options=video_out.output_video_path=/path/to/new.mp4` selects an explicit
Program filename. Sink names may be comma-separated. Rendering needs an available
display, or `HSTREAM_AMD_PREVIEW_OFFSCREEN=1`, which draws into no window; a
headless host
can still run FAKE/ENCODE_FILE. The launchers in this example are needed
because its prefixes are under `/tmp`. With the runtimes where
`make perf-rocm` puts them, or named in `HSTREAM_AMD_VA_RUNTIME` and
`HSTREAM_AMD_MIGRAPHX_RUNTIME`, the CLI selects both itself and the same
command runs without them. Package discovery and installation are pending.

`ProgramFileOutput` prefers an unnamed `O_TMPFILE` on the destination
filesystem. Filesystems without that facility, including NFS, use a hidden
named temporary in the same pinned destination directory. That mode creates
through `/proc/self/fd`, and both modes publish through it, so it remains
required; `O_TMPFILE` creates with `openat(dir, ".", ...)`. Only after every
sink reports EOS does it flush the file and create the final name without
replacement. Encoded sinks release their duplicated descriptor after EOS and
AAC editing, once the sink's graph has settled in `NULL`; a sink retired by a
failed AAC edit keeps its descriptor. Failing to settle costs the hidden
temporary's removal, not the recording, because Commit flushes and publishes
the same inode through its own descriptor, so the runner reports
`HSTREAM_AMD_OUTPUT status=descriptor-retained` and goes on rather than
discard a drained archive. A failing `close()` is the exception and ends the
run: it is the duplicate of Commit's own descriptor, one open file
description and so one writeback-error cursor, and on NFS `close()` runs the
writeback, so `EIO` or `ENOSPC` there means the archive was never written.
That one returns `DataLoss` and nothing is published. Both of those are the
default runner's: a run on the shared graph never calls the release, because
its bridges are locals of the streaming runner's own `Render` and close the
duplicates before it returns, so there the last close is the sink
destructor's and its result is not examined. The named commit closes the writer before
removing the matching temporary inode through a private quarantine, then
reopens the published file for its supervisor. Closing first is what keeps
the unlink from silly-renaming into a tombstone that would hold the
quarantine open and survive beside the archive. Cleanup never removes a replaced temporary pathname, and it
renames into the quarantine's own descriptor, so a quarantine missing when
cleanup starts fails at the `openat` instead of being read as a temporary
that was already gone. One removed in the window between that `openat` and
the rename still reads as gone, and leaves the temporary behind; only
something with write access to the output directory can do that. Errors
and ordinary cancellation remove the temporary;
process death never exposes a partial MP4 at the final name. A fatal exit on the named
fallback can leave a hidden `.hstream-program-output-*` temporary and its
quarantine directory for manual cleanup. A retained descriptor usually only
delays the quarantine's removal: the unlink inside it silly-renames, so the
`rmdir` at commit fails, and the sinks are destroyed before the outputs are,
giving the destructor a second attempt after the tombstone's own descriptor
is gone. NFS submits that removal asynchronously, so the second attempt is
not guaranteed to win either, and the directory can survive a successful
run. Retiring the temporary never fails a published archive. The commit
publishes, reports `HSTREAM_AMD_OUTPUT status=temporary-retained` with the
output's kind and the name left behind, and leaves the residue to that
retry, because on NFS these are the calls most likely to meet `ESTALE` and
the file is already at its final name. Cleanup believes an `ENOENT` from its
rename only when the quarantine does not already hold the temporary's inode,
since NFS reports one for a retransmitted rename that had succeeded. No
residue reaches game inventory, which scans `_hockeymon/` only and is taken
by standalone runs, whose archives are not written there. Managed runs register the completed file with the existing archive
publisher, described below. An error flushing the directory after linking
reports that the completed working file is already named.

Play accepts one application YAML and rejects the older two-YAML launch. A
cleanup takes several and uses the first stage that completes configuration and
owns the stitcher. The CLI rejects unknown arguments, unsupported sinks and
malformed time or preview arguments.
Fresh stereo Play runs calibration and mask generation before playback. With
telemetry enabled, the shipped CLI selects the shared graph and can publish
the database with every video archive off; it also selects that graph for a
stitched output rotated after stitching and where
`HSTREAM_AMD_PROGRAM_RUNNER=streaming` asks. Additional preview channels are
available on that graph, and so is the scoreboard selector, for which the CLI
also selects it when a game has no saved corners. Analytics overlays
and distributed GPU jobs remain open. Time limits advance from completed
Program frames. [Calibration](#amd-stitching-calibration-graph) ·
[Desktop telemetry checks](#desktop-telemetry-only-qualification)

Tracker association uses the explicit AMD geometric settings; it does not run
NvDCF's appearance model. Compiled-model reuse follows `runtime.amd.model_cache`.

The initial normal CLI runs processed 120 frames and 2,719 track observations
from `vegas-calheat-1` at 60 seconds. Encoded output was 3840×2160 HEVC with 120
frames and a 2.002-second stream duration. These runs qualify the core video
composition, not desktop or audio behavior. CPU startup tests cover argument
rejection, feature admission, configuration precedence and publication on success,
cancellation, SIGKILL and a conflicting destination.

CLI review closure: round one fixed duplicate leveling rotation, missing feature
aliases/native stages, native disable precedence and cancellation during the
publication flush. Round two added mandatory stitching and calibration-only mode
checks. Round three rejected unsupported post-stitch rotation requests; round
four preserved explicit null clearing across layers. Both fifth-round reviews
found no necessary fixes. All six focused HIP and eight native startup/config
checks pass after the fixes, as does the full local x86 build. The corrected
120-frame CLI export retains 2,719 track observations, Main10/full-range BT.709
and centered chroma. An offline 960-pixel still was inspected; that bounded
validation readback is outside playback. The synchronized baseline companion is
https://github.com/cjolivier01/HockeyMON/pull/219 at `c978e984`; existing
default values remain unchanged.

## Saved scoreboard on AMD

`ProgramScoreboardConfig` resolves the enabled flag, saved polygon, dimensions,
scale and placement by configuration layer, including native property bags. The
shared baseline now explicitly supplies `rink.scoreboard.position: upper-left`.
Disabled/all-zero polygons allocate nothing. Enabled overlays require a saved
polygon and its `rink.stitched_output_generation`; preparation compares that
identity with the processor's loaded generation before producing frames. Stale
geometry fails startup. The default runner draws saved corners and has no way
to choose them, so the CLI plays a game without any on the shared graph, whose
cropper asks for them and takes the desktop's selection and placement
commands: [Scoreboard selection on AMD](#scoreboard-selection-on-amd). Current AMD sampling requires
bilinear filtering and zero sharpening; other requests fail explicitly.

`scoreboard/ScoreboardPlan` preserves the native least-relative-change aspect
adjustment and left/center/right placement. It validates a convex polygon inside
the current panorama and a finite projective mapping without a pole in the
output rectangle. `RenderProgramYuv` samples that rectangle directly from the
owned panorama while producing NV12/P010 Program output. Original video alpha
cannot erase the overlay. The scoreboard follows the native ordering after
Program crop/tone and therefore samples the original panorama's colors. There
is no extra video allocation, upload, download, map, file access or stream wait
per frame. Both AMD and NVIDIA now use one bilinear perspective reconstruction
from original source samples. NVIDIA keeps a GPU-only crop copy to establish
opaque video alpha without modifying the shared panorama. It no longer resizes
that crop before warping. Surface formats and floating-point implementations
still differ, so byte-identical subpixel values are not claimed.

GPU tests use a half-float synthetic panorama and independently verify every
luma/chroma output value, including mixed overlay/background 2x2 chroma blocks,
zero source alpha, unaffected crop pixels, row padding and guards. They also
reject stale dimensions and nonfinite matrices. CPU tests cover generation
binding, native aliases/layers, disabled sentinel, baseline reset, malformed
polygons, sizing and all placement modes. Scale regressions cover shrinking and
enlarging the destination rectangle on the shared CUDA/HIP renderer and native
NVIDIA warp. Qt and browser Scale controls edit the existing baseline-backed
`rink.scoreboard.scoreboard_scale` for the next playback; both disable editing
during playback. The shared graph takes the selection and the live placement;
the default runner refuses both by name.

The real AMD CLI export with scoreboard enabled completed 120 frames and 2,719
track observations. Its atomic MP4 is 3840×2160 HEVC Main10, 2.002 seconds; a
bounded offline still confirms the saved scoreboard in the upper-left. Five
focused HIP tests, six NVIDIA-build tests (including the local V100 kernel test
and existing scoreboard interpolation regression), and the full x86 build pass.
Both scoreboard reviews found no necessary fixes. ARM/Jetson validation was not
available for that change: no local sysroot or native ARM64 host, and `stubby`
was unreachable.

### The scoreboard timeline on AMD

`rink.scoreboard.readings.record` is read on AMD and nothing is kept. In the
streaming runner's graph the shared cropper posts each reading as it does on
NVIDIA, and no AMD application collects them; the default runner's own reader
posts nothing. A Program launch on either runner that reads a board prints
one line while the key is on, as the baseline has it, and the run goes on.
An archive run with the layout editor available warns at launch too, since
the editor can enable the first reader during playback. Collecting the readings and publishing the file
is the NVIDIA application's code, so its AMD half is the one application's:
unit 26 of `docs/gpu-backend-one-application-plan.md`, which also has its row
at the cutover's gate. With that unit the one application, `hstream-cli-one`,
keeps the timeline on AMD: a managed run of it on a game with saved corners
and a layout publishes `<game-id>_scoreboard-N.jsonl`, holding the readings
its `HSTREAM_SCOREBOARD_READING` records show. The launcher, which is what a
ROCm build ships, is as this paragraph describes it. What reads a timeline,
`scoreboard/GameTimeline` and `hstream-game-events`, builds for both
backends.

### The look-ahead camera on AMD

`rink.camera.look_ahead.enabled` is refused on AMD, by name, before the GPU is
prepared (`AmdProgramAdmission`), on both runners. Everything the planned
camera is made of builds for a ROCm build and is tested in it: the planner
(`tracking/LookAheadCamera`), the plan the telemetry reader keeps, the
planned-camera metadata, `gst-telemetry-replay`, which attaches a frame's
planned box in the shared graph too, and the shared play tracker, which shows
it. What is missing is the call that makes the plan when a run opens its
recording. That call is the NVIDIA application's, so its AMD half is the one
application's: from unit 31a of `docs/gpu-backend-one-application-plan.md`
`hstream-cli-one` plans on AMD, over a replay of tracks, also under the
finalizer; the launcher, which ships until the cutover, still refuses the
key. A refusal is better than the follower here: a run
asked for the planned camera must not publish another one. A ROCm desktop
shows the checkbox. A launch that plans, with historical tracks selected and
the box checked, ends with that refusal; with another source the box's state
goes as off and the launch is admitted.
See `docs/look-ahead-camera.md`.

### Scoreboard selection on AMD

The scoreboard's corners are chosen on AMD by the code that chooses them on
NVIDIA. The shared play cropper runs `stitching/ScoreboardSelector` on its
output worker, the selector serves its page on a loopback port, and the run
prints the page's address. The desktop opens that address in its selection
dialog, with `_hockeymon/s.png` as the picture; an operator at a terminal
opens it in a browser. `docs/scoreboard-proposals.md` describes the page and
the corners it proposes, which a ROCm build infers on the CPU.

Only the shared graph has that cropper, so only it selects. The standard ROCm
CLI plays a Program launch on it when the run records telemetry, when its
stitched output is rotated after stitching and when
`HSTREAM_AMD_PROGRAM_RUNNER` asks for it, as before, and now also when the
launch draws or reads a scoreboard nobody has chosen corners for: the board
itself drawn (the overlay on and `rink.scoreboard.display` at `real` or
`both`) or a reading layout in use, with the overlay shown or hidden; the
scoreboard camera off; and `rink.scoreboard.perspective_polygon` null in the
highest-ranked layer that sets it, native names included
(`program/ProgramScoreboardConfig`, `ProgramScoreboardUnselected`). A null in
a later layer over corners saved in an earlier one is routed too.
That launch stopped at startup before, on either runner. It is admitted as the
default runner admits it: a stitched archive, rink framing, diagnostic
drawing, a detector interval and the preview's Play and Rink layers are
refused as before, and the desktop's preview rink map is left out as before,
so what a launch may ask for does not depend on the state of its scoreboard's
corners. Its run answers `@set-preview-overlays` with the Play or the Rink
layer as the default runner does, `unsupported-layer`: the desktop keeps a
layer a run has taken as its choice for the next launch, which the default
runner would refuse. In everything else the run is the shared graph's: it
takes property commands, the Pipeline tab and `@set-player-drawing`, and it
shows the Stitched and source channels. The question is asked
before calibration and again of the launch that follows it, because
calibration retires corners saved for the output it replaced. A game whose
corners are saved, or switched off by the four zeros, still plays on the
default runner when it records nothing, its output is not rotated and the
variable does not ask. That runner draws what is saved and
answers `playcropper0 scoreboard-reselect` and `playcropper0
scoreboard-position` with `runtime command failed:` and the command's own
name, which the desktop's footer shows at once. Desktop Play records by
default, so its footer normally reaches the shared graph.

A launch that draws no board and reads none is not routed for the selector,
whatever its corners. With **Hide scoreboard**
(`rink.scoreboard.display: none`) and no layout it plays without a scoreboard
on the runner it has otherwise, as it does with the overlay off: the shared
cropper would be told to draw nothing and would ask nobody. Reading settings
that do not resolve, the generated graphic without a layout among them, are
not routed either: no runner plays them, and the one the launch has refuses
them by their own message. `scoreboard_config_test` holds the answer for
every display, with a layout and without, with the overlay on and off.

What a launch gives the cropper depends on the state of the corners
(`program/ScoreboardCropperProperties`):

- Saved corners go with the placement, and the runner refuses a game whose
  `rink.stitched_output_generation` is not the output it stitches, as before.
- Corners nobody has chosen are left out. The cropper reads the game's saved
  configuration, and where that has none either it asks at its first picture.
  With `HM_NO_SCOREBOARD=1`, which the desktop sets when its scoreboard dialog
  is switched off, it saves the four zeros instead and asks nobody; with
  `HSTREAM_PROGRAM_BATCH=1` it neither asks nor saves. A run that reads the
  board through a layout stops under either variable instead, with
  `Scoreboard readings require saved scoreboard corners`. The four cases
  were run on the cropper by itself in a CUDA build, a `PlayCropperPriv`
  given the first frame of a game without corners; no AMD Program run was
  made of the two that stop.
- The four zeros go as they are and the overlay stays on, so that corners
  chosen later in the run are drawn. Only `show-scoreboard` off turns the
  overlay off.

In all three the placement is resolved and checked at launch: the sizes, the
scale, the position and the flips. A launch whose scoreboard could not be
drawn is refused whatever the state of its corners, because the operator can
ask for corners at any time. That is new for the four zeros on the shared
graph: a game switched off that way, with a size that does not fit its output,
played with telemetry before and is now refused at launch.

The desktop's **Select scoreboard** sends `@set-property playcropper0
scoreboard-reselect=1`. The cropper starts the selector at its next picture
and the run answers `runtime property playcropper0 scoreboard-reselect=1`.
Saved corners are written to the game by `ScoreboardSelector::Save`, which
refuses them unless the game's Hugin generation, its
`rink.stitched_output_generation` and the snapshot the page showed are still
the ones the page was opened on. The cropper then reads them back and draws
them from that picture on, and the run prints the NVIDIA application's record,
`HSTREAM_SCOREBOARD_SELECTION status=committed generation=G`, when G is the
output it stitched when the selection was asked for. A game's first
selection, which the cropper opens by itself, is reported the same way for
the output the run was launched on. Cancel leaves the game and the picture as
they were.
**Position** sends `playcropper0 scoreboard-position`, which moves the board
at once. **Scale** and the flips are settings of the next Play on both
backends. `scoreboard-perspective-polygon` stays refused: corners are the
selector's to save, and nothing replays them, since a seek here keeps the
cropper. What a rotation during Play does to the corners and to a selection
is in [Rotation during Play](#the-scoreboards-corners-and-a-rotation).

No picture leaves the cropper while the selector is open, so the graph behind
it fills and stands still for as long as the operator takes; the page itself
lives 30 minutes, on either backend, and a selection that outlives it fails
the run.
`program/ScoreboardSelectionWatch` reads the cropper's
`hstream-operator-selection-phase` messages where they are posted, and the run
(`program/StreamingProgram`) accounts for the operator's time:

- The run goes on reading its commands. It asks the source for room before it
  gives it a pair (`VaStereoSourcePump::AwaitRoom`, a wait of one
  `runtime.amd.cancellation_poll_ms`), where it used to wait for room without a
  bound and would not have read the desktop's Stop.
- No wait for the graph runs out. A run that reaches its last pair waits for
  the operator, and takes commands meanwhile. A pause is prepared at once: the
  pairs behind the cropper wait for the operator, which no deadline bounds,
  and each output finishes the picture it has. A seek is refused with
  `reason=scoreboard-selection`. `@capture-preview-frame` waits as a pause
  does, and is answered at once: with the picture the window shows where it
  shows one, and at the page of a first picture, where it shows none yet,
  with `GPU preview has not presented a frame` (by the code; not run).
- The cropper holds its process lock while it waits. A property command that
  would take that lock is refused by name (`the scoreboard selector is
  open`), and a Pipeline tab edit in the tab's own words (`This run does not
  change this property`). The placement and the selection itself are taken;
  a second request while the page is open is the selection that is open.
- The players' drawing is answered at once, because the desktop holds its
  other controls back for that answer, and is given to the cropper at the
  run's next turn once the selector has closed: in its loop, while it is
  paused, and while it waits for its last pairs. The run then says `Player
  drawing layers=N applied; they were held for the scoreboard selector`. No
  picture is drawn while the selector is open.
- The cropper says that a selection has begun only after it has taken that
  lock, read the game's configuration and, for a game without a snapshot,
  read its first picture back and encoded it. So the run treats the cropper
  as held from what it knows beforehand: from the launch of a game without
  chosen corners until its first picture has left the cropper, with or without
  a selection, and from an accepted `scoreboard-reselect` until that selection
  has ended. One command that asks for a selection and also sets the cropper
  applies neither, since the selector can open before the second assignment.
  One sequence has two pages with no picture between them, and the desktop
  cannot send it, because its footer is enabled by the first completed pair.
  A selection asked for by a command before the first picture of a game
  without corners, and declined on the page, is followed at once by the first
  picture's own page: the cropper serves the request and then, in the same
  call and for the same picture, asks as it does at a first picture. When a
  selection ends the watch forgets the request where one was pending, and the
  first picture only where none was, so the cropper counts as held across
  both pages and a setting that reaches the run between them is refused by
  name like any other. The watch used to forget the first picture when any
  selection ended; a setting sent between the pages then waited inside the
  cropper for the second, and the run read no command until that page had
  closed.
- A Stop first sets the cropper's `cancel-pending-work`, as the NVIDIA
  application does before it retires its sources: the selection ends unsaved
  and the pairs behind the cropper drain. An abort, the owner's cancellation
  and a failure of the graph set it too, from the thread that watches the
  graph. The run's own thread takes the graph down for those, and the
  cropper's stop would end its selector, but only a thread that is free gets
  that far. With the cropper held across both pages no sequence is known in
  which the run's thread waits inside the cropper, so no state of the run
  needs the cancellation from the watching thread any more. It stays, for a
  wait nobody has found.
- A run that fails while the graph stands still ends with the failure's own
  status. A page that expires, a Save whose write fails and a Save refused
  because the game is no longer the run's are errors of the cropper, as on
  NVIDIA. The run's loop reads the graph's status before it takes the answer
  of anything the same failure interrupts: its wait for room, its push and the
  reader's next pair. A Save that fails ahead of its write, as one the
  selector refuses because the snapshot or the canvas changed under the page,
  is no failure: it ends the selection, on both backends, and the run plays on
  as behind a Cancel
  ([a Save under a changed game](scoreboard-proposals.md#a-save-under-a-changed-game)).
  Until that change it was the cropper's error too, and ended the run.
- A launch that follows a calibration says `HSTREAM_CALIBRATION
  stage=playback-restart status=complete` when the selector opens, and at its
  first completed pair when no selector opens before that; a launch that
  follows no calibration prints no such record. Behind an open selector that
  pair is the operator's to release, and the graph has shown that it plays by
  bringing a picture as far as the cropper. The desktop closes its
  calibration dialog on that record, so it is closed when the scoreboard
  dialog opens, and a selection that fails afterwards is not reported as a
  failed restart. The NVIDIA application says it when its pipeline has reached
  PLAYING, which a paced render sink reaches only with the first Program
  frame (read in `PipelineApp.cpp`, not run for this).

One device-to-host transfer belongs to this, in the cropper, on both
backends: when the game has no `_hockeymon/s.png`, the picture the selection
starts on is read back once (`hipMemcpy2D` of the cropper's RGBA input in a
ROCm build) and saved as that snapshot, under the stitched output's
generation. A game calibrated by this build already has the snapshot, from
its mask pass, and then nothing is read back. No picture is read in the
steady state, and none for the proposal, which works from the PNG. The
transfer is needed because the picture's readers are on the host: the
selector serves it to the desktop's dialog or a browser, and the proposal's
model runs on the CPU. It is one frame at the panorama's size, on the
cropper's worker, while the run stands still for the operator anyway.

`streaming_program_archive_test` holds this on hardware in three cases, and
`amd_program_lifecycle_test` runs the first and the third with the standard
CLI. Each plays a private copy of the test game and answers the page as the
desktop's dialog does. The first two read every frame of the archives against
archives of the same pairs launched with the corners saved. `scoreboard_select`: with
`HM_NO_SCOREBOARD=1` a game without corners saves the four zeros and draws
nothing. On the shared graph the switched-off game then takes a selection,
cancelled once and saved once; on the default runner it refuses the footer's
two commands by name. With the corners cleared, an operator who declines at
the first picture gets the run without a scoreboard and nothing saved. With
the snapshot removed as well, the first picture waits 32 s for the operator,
longer than the 30 s the run gives each of its own waits, and the corners are
on every frame.
`scoreboard_reselect`: a capture of the preview asked for a second after the
page has opened is answered with the picture of the last pair the run
completed, under the request that armed the channel; no pair is completed
from that answer until the page is answered two seconds later, and the run
then plays on. With the page open a seek and a cropper setting are
refused by name, the setting also when it comes in one write with the
request; the placement and the players' drawing are taken, a pause is
prepared and resumed, and a Stop ends the run with the corners as they were,
in the middle of a run and in a run of one pair that waits at its end. An
abort leaves no claim. A run of one pair waits 32 s at its end for the
operator. A selection then replaces saved corners in the same run, the
drawing asked for while its page was open is the cropper's afterwards, and
the placement command moves the board. Both cases compare the committed
record with the whole saved generation, which is several lines long.
`scoreboard_faults`: an aborted run says that it was aborted, and a run whose
Save the selector refuses, because the snapshot's time changed under the
page, says that the selection was not saved, with the selector's sentence,
and plays on without a scoreboard to its Stop; neither says
`Camera source generation interrupted`. A cropper setting sent over and over
from the launch of a game without corners or snapshot is refused by name
every time until the page is open, and an abort then ends the run. With a
selection asked for before that first picture and declined, the first
picture's own page follows, and the setting is refused by name across both
pages, twenty times and more while the second stands open. A run with
`HSTREAM_PROGRAM_BATCH=1` asks nobody, saves nothing, and takes the cropper's
settings after its first picture. With saved corners, one command that asks
and sets applies neither; with the page open the Pipeline tab's edit of the
cropper is refused and a second request opens no second page; the drawing
asked for then is given to the cropper in a paused run, and in a run of a few
pairs that waits at its end. With the standard CLI, a game without corners is
refused the Play and the Rink layer at launch in the default runner's words,
whether the desktop's selection names the layer or the launch's own
`preview_overlays` setting does, its run answers both `unsupported-layer`,
and with the desktop's Rink checkbox on it prepares no preview rink map.

`amd_one_pass_calibration_test` answers the selector at the first picture of
the Program that follows a calibration, and only once the restart has been
acknowledged. In Qt, `hstream_ui_test` with
`HSTREAM_UI_E2E_AMD_FIRST_SCOREBOARD=1` cleans a game without corners, plays
it, and answers the selector in the desktop's own dialog; it prints each
change of what is on screen with its time
([desktop tests](hstream-ui-e2e-testing.md)).

On the Radeon 780M and the RX 9060 XT the three cases pass, the first and the
third on both binaries, and so does the one-pass calibration test with its
selector. The standard CLI, without telemetry, played a private copy of a game
that had neither corners nor a stitched snapshot: it asked 33 to 38 s after
launch with no pair completed, proposed corners at confidence 0.996, saved the
snapshot it asked on, which is byte for byte the same on the two Radeons, and
saved the corners chosen under the game's unchanged stitched-output
generation. The same game then played on the default runner. Of that
60-frame 3840x2160 archive two frames were measured, 0 and 30; the lifecycle
case is what reads every frame. The board's place in those two frames, rows 0
to 89 of the 384x192 upper left corner, agrees between the two Radeons at 35.8
and 36.6 dB, with the default runner's at 36 to 38 dB and with the RTX 4090's
4K archive of the same corners at 32 to 34 dB. For the game's saved snapshot
the ROCm build and the NVIDIA build propose the same four corners at
confidence 0.9945, in 14 s on a CPU where CUDA takes 1.6 s.

On the RX 9060 XT the other 45 cases of the streaming target's list, 48
cases then, ran with this change before master was merged into it, each in a
test run of its own: 41 passed, and `preview_protocol`, `preview_realtime`,
`preview_rink_map` and `seek_camera` failed as they failed at master there,
on the same assertion with the same numbers. Master repaired the four since
([the desktop's cases on the shared graph](gpu-backend-parity-design.md#the-desktops-cases-on-the-shared-graph)).
The list had 51 cases on the merged tree, where the three scoreboard cases,
`runner_variable`, `seek_clip` and `limit_one` ran; it has 52 now, with
`scoreboard_readings`. The three tests of
`make test-amd-video` that then ran this runner or linked its source pump passed
(`amd_stitched_playback_test`, `saved_stitcher_graph_test`,
`va_stereo_mux_graph_test`).

In Qt (`HSTREAM_UI_E2E_AMD_FIRST_SCOREBOARD=1`) on both Radeons, a game
without corners whose calibration had been cleaned with Clean Stitching was
played in Program with DriveGPT off. The calibration dialog closed 0.3 s after
the runner acknowledged the restart. The scoreboard dialog opened 16 and 18 s
later, the time the proposal takes, on the first Program picture with the
suggested corners. No pair was completed while it stood open, and the first
pair was completed within a second of Save Selection. With the CLI of master
before this change the same steps ended in the dialog "Stitching calibration
failed", with the cause `AMD scoreboard requires a saved polygon; select it
before playback`. Clean removes
the crop, so that game calibrates to its uncropped canvas, 16599x5617 in the
780M's run and 16577x5517 in the RX 9060 XT's; the 780M plays it at 1.6 fps
on its virtual display.

Limits. A game with saved or switched-off corners that records nothing, on
an unrotated output and with no request for the shared graph, plays on the
default runner, where the footer's two commands are refused. The default
runner's cutover to the shared graph would have ended that and is not made:
[the one application](gpu-backend-one-application-plan.md#the-order) ends it
when it becomes the ROCm CLI. The selector is not offered in Stitched calibration playback,
which has no cropper. A rotation during Play changes the output a run
stitches, and retires the corners with the output it leaves
([Rotation during Play](#the-scoreboards-corners-and-a-rotation)). Of the ways
a selection ends with the page open, a Stop, an abort and an error of the
cropper were run; the owner's cancellation, which reaches the run as an
abort, and the page's expiry after 30 minutes were read. No case holds the
cancellation from the thread that watches the graph: every case passes
without it, because in each of them the run's own thread is free, and since
the cropper counts as held across the two pages of a request before the first
picture no sequence is known that needs it. Before that rule a Stop was run
in that sequence, on the RX 9060 XT: a setting sent over and over was refused
by name until the first page was declined and was not answered from then on,
and a SIGINT four seconds into the second page ended the run in under a
second. A drawing held for the selector no longer replaces a newer one:
layers that reach the cropper by a property command or the Pipeline tab
forget what is held, as `@set-player-drawing` does (by the code; no case sets
the layers by two routes in one turn, and the desktop sets them by one).


## Program audio on AMD

`media/Mp4AudioReader` opens only the native AAC-LC decoder; compressed video is
marked discarded. It returns bounded owned float PCM at the recording's native
sample rate, with one operation deadline and sticky cancellation. A seek includes
the preceding AAC access unit, including negative priming timestamps at file
origin, to rebuild overlap state before exposing audio. Mono and stereo AAC-LC
up to 96 kHz are supported; missing/ambiguous audio tracks and format changes
fail. Audio uses a separate MP4 demuxer so its backpressure cannot stall either
camera's GPU decoder. It rereads compressed file data but never decodes, maps or
copies a video surface.

`media/AudioPlaylist` binds chapters to their discovered file identities and uses
the same video-track origins/durations as `VaVideoPlaylist`. It trims audio tails,
fills gaps inside a valid audio track with silence, and rounds each video-clock
boundary once to the nearest audio sample (at most half a sample of error).
The CLI drains it pair by pair, no further than the completed pair needs; the
next paragraphs say to which sample. Seeks discard pending
PCM and rebind the selected chapter; errors retire the owner. Audio enabled
without an audio track is an error, rather than a silently muted output.

A pair is given the track up to the sample nearest its picture's end. A
timeline's audio therefore runs to within half a sample of each picture's
end, on either side. At 60000/1001 pairs a second and 48 kHz a picture is
800.8 samples long: a timeline's first pair is given 800 at one position in
five, which end 16.7 µs before its picture does. How many of a timeline's
pictures end after the audio given so far goes with where the timeline
begins: none to four in five, by the five places a first pair can have on
the sample clock, and two in five over those places. From 15,637,505 ns,
where a run from the reference recording's start begins, it is four in five;
from the pair at 60,008,904,171 ns it is none. An archive
holds the same samples either way, since the next pair begins with the sample
that was left. A paced preview did not show them alike: `common/PacedPlayback`
presents a picture once audio up to the picture's end has been admitted, so
such a picture waited for the next pair's audio. In playback that cost one
pair's time. An owner that waits for a picture's draw before it gives the
next pair waits for audio only it could give. The diagnostic frame capture
(`@capture-preview-frame`, `program/PreviewFrameCapture`) waits that way.
Where a timeline began on such a position, at a run's first pair or after a
seek, a capture that came before the second pair had no picture for the
thirty seconds of its bound. With the sink as it was before an output waited
in PAUSED for its timeline's first picture, the mapping's own bound
(`runtime.local_playback.mapping_timeout_ms`, thirty seconds as well) ran
too and could end the output in the same moment with `Could not preserve
paced audio/video presentation`.

A paced preview with audio is now given, with each pair, every sample that
begins before the pair's picture ends: the timeline's samples up to the first
sample boundary at or past that end. `media/AudioCoverage.h` has the count
(`CoveringAudioSamples`) and the `AudioPlaylist::ReadUntil` watermark that
reads to it (`CoveringAudioWatermark`). The count is taken from the
timeline's first sample, so it is the nearest sample's or one more, it never
drifts by a sample, and no sample is given twice. The shared graph's bridge
has a playlist of its own and reads to that watermark when its output is a
paced preview with audio. The default runner has one playlist for all its
outputs. It reads to the nearest sample for all of them, as before, and then
the one sample more where there is one: the preview and a discard output take
it at once, and an archive takes it with the next pair. Every archive
therefore still ends at the sample nearest its last picture's end, with a
paced preview beside it or without, and its last AAC packet and its edit are
what they were. An unpaced preview, an archive and a discard output of the
shared graph, and a run without audio read as before.

`audio_coverage_test` holds the count and the watermark for 60000/1001,
30000/1001, 25, 30, 50 and 60 pairs a second at 8, 44.1, 48 and 96 kHz, over
more than a minute of pairs from thirteen origins, as each runner times its
pairs: the audio ends at or past its picture's end and less than a sample
past it, the watermark reads to exactly that count and never goes back, and
the block the mapping is given last ends at or past the picture's end as the
mapping reads it. `audio_coverage_playlist_test` reads the same watermarks
from a real playlist. `va_program_bridge_test` gives a paced preview one
picture at such a position and no second one, at a timeline's start and
after a seek, and the picture is drawn. The lifecycle case `paced_audio`
plays a paced preview with a discard output beside it through five seeks to
five pair positions in a row, on either runner, and reads the mapping's own
log (`GST_DEBUG=paced-playback:6`): every picture but a timeline's last
three, whose audio a seek can flush on its way, has an admitted end of audio
at or past its own end and within a sample of it. It then writes an
archive of six pairs from the position that was short, alone and beside the
paced preview: both end before their pictures do, as the nearest sample
leaves them, and hold the same audio packets. The run beside the preview
starts on that position, and all six of its pictures are held to the same
rule.

Two cases are left in which a paced picture's own pair does not let it
through. The
mapping admits audio where it reaches the device's sink, after the conversion
to the device's format and rate. A device that does not take the track's
sample rate puts a resampler there, which keeps back the end of what it was
given until more arrives, and then every picture waits, at any position.
ALSA's null device, the `default` device through its `plug` layer and
PipeWire take the track's rate as it is; a raw `hw:` device of another rate
would not, and nothing in the runners makes up for it. The other is the last
picture of a recording: `AudioPlaylist::ReadUntil` stops at the playlist's
duration, so where the covering sample lies past the recording's end that
picture has none to take and goes through at the stream's end, as before.

On the shared graph a pair's last sample can still wait for the next
picture, where a picture no longer does. Where a picture's end, cut at the
nanosecond, lies less than a nanosecond past a sample's start, the covering
count takes that sample, and in the bridge's single block the mapping gives
it a time equal to the picture's end and keeps it for the next picture. The
picture is drawn, and a capture gets it. An owner that then gives no pair
for `runtime.local_playback.mapping_timeout_ms` while it plays ends the
output with `Could not preserve paced audio/video presentation`; a pause
extends that bound. This is not new: with the nearest sample the same stall
ended the output behind every short picture. The default runner gives that
sample as a block of its own, whose time is the sample's own start, and does
not wait there; the bridge could do the same. The review of this change
counted 707,052 such samples among 39,252,960 pictures in the bridge's
order, over eight frame rates and twelve sample rates.

`ProgramAudioConfig` resolves generic/numbered native audio fields and underscore
aliases by layer. It currently requires one source-linked block (`src=2`,
`dest=1`, `sink-id=-1`) feeding all requested sinks, from the camera whose
saved synchronization offset is the smaller or the one `source-id` names;
neither offset has to be zero. `runtime.amd.audio` owns decoder/queue bounds and
the AAC output bitrate. Source sample rate/channels come from the file; no
independent resampling default is introduced. `pipeline.hmaudio.enable=0`
disables audio. ALSA source capture and separate audio files remain unsupported.

`VaProgramSink` places audio and video in the same GStreamer pipeline. MP4 output
uses bounded PCM submission, `avenc_aac`, and the existing video mux. A bounded
compressed-video queue covers four AAC access units plus one video packet,
derived from the native sample/frame rates. It releases VA surfaces while AAC
accumulates preroll. Packet size is bounded by the existing encoded-packet guard.
A corresponding compressed-audio queue covers two video-frame intervals (current
picture plus mux lookahead) and two AAC access units. This prevents low-fps audio
from blocking the next video submission. The mux selects the earliest packet
without chunk batching, so it cannot hold audio waiting for a future video chunk
past the bounded producer. Preview uses
ALSA, the configured `alsa-dest-device`, and `HSTREAM_RENDER_AUDIO_MUTED` for the
initial mute. Normal-speed preview uses the same `common/PacedPlayback` owner
as native NVIDIA playback: video and PCM follow the sole monitor's physical
clock, including processing stalls and pause/resume. Required bounds come from
`runtime.local_playback` in the canonical baseline. Negotiated device lead must
fit the retained preview frames; an oversized device fails explicitly. The
presentation probe attaches to the concrete renderer inside `glimagesink`;
the wrapping bin retains window and visibility ownership. An unpaced
preview drops old monitor-only PCM when its bounded appsrc fills. Archive audio
always retains samples. Blocking audio pushes and mux EOS have cancellable
waits. All PCM work is CPU audio work; video stays GPU-resident.

A paced AMD preview keeps a late picture, as every paced NVIDIA sink does
(`max-lateness=-1`, QoS off: `deepstream_sink_bin.cpp`,
`DeepStreamApplicationPreview.cpp`, `PreviewRouteGraph.cpp`).
`VaProgramSink::Create` gives its `glimagesink` the
same two settings for a preview asked for `realtime`, with paced audio or
without, and the bin hands both to its renderer. Those are the default
runner's Program preview, its calibration-only Stitched playback and the
streaming runner's Program preview. An unpaced preview and the archive
outputs keep a video sink's own settings.

Until December 22, 2026 a paced preview kept those too: a lateness limit of
5 ms, with QoS on. The renderer then drops a picture that reaches it more than
5 ms after its interval has ended, and after every picture it tells the
elements before it how late that one was. The first GL element after the
sink's `appsrc` skips each picture whose time is under that mark, and it
compares times that do not have the paced mapping's offset in them, so one
late picture can stop all that follow. The pipeline's clock is the sound
monitor's. A monitor that keeps no time, ALSA's null device for one, takes
sound as fast as it is written, and the clock ran 5,300 to 9,700 times as fast
as the wall behind the linear PCM wrapper. Every picture is late there. In
sixteen runs the renderer drew one to four pictures while the run completed
every frame; with the two settings it drew every picture in each of fifteen.
Six of those pairs:

| Pictures drawn of 600, null device | 780M before | after | RX 9060 XT before | after |
| --- | --- | --- | --- | --- |
| Default runner, Program | 2 | 600 | 3 | 600 |
| Default runner, Stitched playback | 3 | 600 | 4 | 600 |
| Streaming runner, Program | 2 | 600 | 3 | 600 |

An RTX 4090's Stitched playback on the same device drew 602 of 602 in one
run, and showed 10 s of video in 8 s. In four more runs there the two
front-buffer pictures a run captured, asked for 0.8 s apart, were 1.03 to
1.08 s of the recording apart, 1.3 to 1.4 times its pace, where fifteen runs
with a sound output that keeps time gave 0.92 to 0.99 times;
[Match editing](#match-editing) has those runs. A device without a clock paces
nothing there, and nothing on AMD: both now show each picture as it comes.

On a device that keeps time, PipeWire's dummy output on both hosts, the old
settings lost a few pictures, and mostly not late ones. Each preview on the
RX 9060 XT lost two to six at its start and none after. The base sink's check
before `prepare` adds a negative jitter to an unsigned start time, and so
reads a picture that comes before the running time has passed the mapping's
lead as late. That was seen with GStreamer 1.24.2; the source of 1.28.2 has
the same lines, and the 780M's pictures come too far apart to meet them. The
780M lost two of 600 and three of 240 in
two Stitched runs, one picture 0.9 ms over the limit and the others skipped
behind a picture up to 21 ms late, and none in two Program runs of 240. Both
hosts draw every picture now; the latest was the second picture of a run on
the 780M, 107 ms after its time. A preview paced without audio follows the
system clock with no mapping, so a host slower than the recording is behind
from its second picture on. Of 240 pictures the 780M drew 2 in each of the
three previews, and the RX 9060 XT 9, 86 and 8; both draw 240 now.

What this costs is that a paced preview holds its run to what it can draw.
Every picture is uploaded and drawn, where a skipped one went no further than
the first GL element. The preview holds no more than
`runtime.amd.output_pool_frames` surfaces, as before, and the producer waits
for one. Across 28 pairs of runs into no window or onto a display the GPU
draws, the pace differed by 7% at most, in both directions. A display drawn by
software is where it shows: under Xvfb the 780M drew the runner's own window
of a 7,102 by 1,874 Stitched playback at little more than one picture a
second, and four seconds of video on the null device took 191 s where they
had taken 32 s with 225 of 240 pictures skipped. Its two Program previews ran
at a third of their earlier pace there. A late picture is drawn after its
sound by as much as it is late, and nothing bounds how far the presentation
trails the recording when processing is slower than it: that is
`common/PacedPlayback`'s rule for both backends
(`docs/shared-ui-backends.md`).

A device without a clock also broke pause when these runs were made. After a
pause on the null device a paced preview often ended at `Program audio device
refused resume`, with a late picture dropped and with it kept: on the 780M
three of the three previews before and two after, on the RX 9060 XT the
Stitched playback both times and neither Program preview. Each picture is
drawn the moment it comes, so the pause found the renderer holding none; its
change from PLAYING to PAUSED then stayed asynchronous until another picture
came, and the resume found the pipeline busy and the sound sink not started.
On a device that keeps time the picture of the pair just given was still
waiting for its time, and the pause completed: every paused run on the dummy
output resumed. `va_program_sink_test` paused and resumed behind one picture
and could lose the same race on either host: with GStreamer's log on it ended
at the refused resume in three of four runs, and without it passed in each of
five. The fourth run lost a pause another way, with no preview and no sound
device in it. The test's paced discard output, which follows the system
clock, was paused while its pipeline was still on its way to PLAYING; the
pipeline answered that it was busy, to the resume as well, and the output
ended at `DEADLINE_EXCEEDED: Program output did not finish EOS`. Both are
ended since: no sink of an output changes state asynchronously any more
([AMD playback runtime controls](#amd-playback-runtime-controls)).

`va_program_paced_preview_test`, in `make test-amd-video`, holds the rule on a
real AMD GPU, into no window. An unpaced preview, one paced without audio whose
pictures come half a second behind the system clock, and one that plays paced
audio to ALSA's null device must each draw every picture they are given.
`VaProgramSink::PreviewDrawn` counts the draws that showed another picture
than the draw before; no video is read back. Its late pictures are under five
seconds late, so it tells kept pictures from a lateness limit of a second and
not from one of twenty. It does not hold the pacing itself: with the clock
turned off in place of the two settings every one of its previews passes.

The shared CPU device regression checks every unique PCM sample across AAC/video
boundaries, processing stalls, queued pause/resume and READY reconstruction. It
also verifies exact archive samples/PTS, cancellation and history/device bounds.
PCM placement is compared to video targets in device sample positions, separately
from wall-time skew; late device-period publication is scheduled explicitly.
The shared seek fix keeps preroll segments and repeated audio flushes in one
reserved epoch until the first accepted video interval. Its CPU regression
reproduces the old retained-preview freeze and checks stale video/PCM rejection.
The playback, bounds and configuration suites pass on `ripper` with the ROCm
build configuration; no AMD-specific pacing implementation is substituted.
ROCm compilation and CPU checks on `ripper` do not qualify audible AMD hardware
playback. Sustained real-device pause/seek/Stop and source-correlated PCM remain
required before claiming normal-speed audio parity.

The same `common/PacedPlayback` implementation also supports a raw-audio
transport consumer and a shared selectable-video timestamp mapper. It keeps
physical monitor clock behavior while admitting each private PCM branch through
its own bounded queue. CPU transport checks preserve every source sample across
slow video, a stall and pause/resume, with explicit encoded silence in the
presentation gaps. Private PCM admission rejects serialized allocation queries
before the queue, allowing normal upstream CPU allocation without a query
waiting behind the PCM whose mapping needs the producer's next input. The
portable regression verifies query progress and exact retained samples without
cancelling the mapping. Preview-route cancellation wakes only that selection's
mapping waits before native gate retirement; shared PCM and playback epochs
remain intact. A real-isolation-gate CPU regression covers paused switching,
rearm, Render off/on and Stop, including a full ingress queue. Changes to this
common owner require the physical-device regression on AMD as well as NVIDIA. This does not implement or qualify the
remaining AMD selectable-browser preview path.

`media/Mp4AudioEdit` now owns the fixed-size MP4 edits previously local to
`HighlightMp4Audio`. Both callers preserve avenc_aac's 1024-sample decoder preroll
and remove it from the audible timeline after mux EOS. The shared implementation
accepts the source rate and exact PCM count, preserves descriptor offset, validates
all metadata before writing, and never touches video payload. The Highlights
wrapper retains its existing 48 kHz/millisecond contract. Publication still owns
the final flush and non-overwriting link.

Focused tests cover AAC priming and seek alignment, audio gaps/chapter tails,
file replacement, watermark boundaries, configuration precedence, blocked-push
cancellation, and 120-frame 60 fps VA HEVC/AAC exports at 48 kHz and 8 kHz with only two VA
surfaces. The export test decodes only
audio to compare its audible phase against the input tone. Headless EGL preview
with a PCM-only wrapper around ALSA's null device exercises clocked audio/video EOS; this does not qualify
physical speaker output. The existing Highlights MP4 regression test remains in
place for both metadata versions and rejection without partial edits.

The real audio-enabled Program export from `vegas-calheat-1` at 60 seconds
completed 120 frames and 2,719 track observations. `ffprobe` reports 3840×2160
Main10/full-range BT.709 video and 48 kHz stereo AAC-LC, both starting at zero and
lasting 2.002 seconds. The run took 109.49 seconds including uncached model
compilation, with 2.16 GiB maximum resident memory. This does not claim real-time
playback. The full x86 build and focused native/HIP tests pass. ARM/Jetson checks
were blocked then by the missing local sysroot/native host and an unreachable `stubby`.
The HockeyMON baseline copies match exactly and preserve every pre-existing
value; its Bazel test cannot reach analysis because local Torch requires the
missing `libcupti.so.13`.

Audio review round 1 found low-sample-rate AAC preroll could exhaust the VA pool;
the compressed-video queue fixes that with two-surface regressions. Round 2 found
the opposite low-fps PCM stall; the compressed-audio queue now covers the mux's
next-picture lookahead. A five-second 1 fps / 48 kHz native regression passes,
alongside the 60 fps / 48 kHz and 8 kHz cases. The 1 fps fixture uses intra-only
encoding at 100 kb/s because this Mesa driver emits a filler-only inter-frame
access unit at that rate; the invalid packet is rejected by colorimetry validation.
The scheduling fix does not hide that driver limitation.

## Compiled AMD model cache

`gpu/migraphx/MigraphxCache` retains native compiled programs across CLI runs.
`runtime.amd.model_cache` in the shared baseline enables it, sets the directory
to `{user_home}/.hstream/migraphx`, and bounds each serialized program at 2 GiB.
`{user_home}` resolves to `HOME`; an explicit absolute directory is also supported.
The older `{user_cache}` token remains available for explicit overlays and resolves
to `XDG_CACHE_HOME` or `HOME/.cache`. Set `enable=false` for uncached preparation.
These settings are resolved before GPU preparation and do not affect NVIDIA.

Every launch parses ONNX and hashes the uncompiled program, including external
tensor bytes and resolved shapes. The key also covers precision, our compilation
contract, GPU architecture/model, HIP versions, kernel release, actual loaded
MIGraphX/HIP/HIPRTC/math-library paths and SHA-256 contents, and relevant ROCm
environment values. Custom `MIGRAPHX_HIP_COMPILER` overrides require disabling
the cache. Library hashing is startup work; no cache I/O occurs on video frames.

A miss compiles and validates bindings before publishing. A hit copies the
bounded program into a private preparation directory, verifies its SHA-256,
loads it, and rechecks the same binding/output contracts. Corrupt or oversized
entries fail visibly; remove the named entry or explicitly disable caching to
recover. No silent recompilation masks a damaged cache. Cache roots/entries
must be private directories owned by the current user, without symlinks.

Program and checksum publish together through an atomic no-replacement
directory rename after file/directory sync. Concurrent misses may compile
independently, but only one complete entry wins. Normal completion/failure
removes preparation directories; SIGKILL can leave a private `.prepare-*`
directory, which can be removed when no preparation is running. There is no
automatic eviction: users may remove old entries while playback is stopped.
The byte limit is per program, not a total cache quota.

## AMD playback runtime controls

The CLI consumes newline-terminated stdin commands between complete audio/video
submissions through `program/ProgramRuntimeControl`. `@process-pause N` and
`@process-resume N` implement the desktop generation protocol: N must be a
positive integer, a new pause advances the generation, and resume must match it.
A successful output state change precedes the `HSTREAM_PROCESS_PAUSE` acknowledgment.
All output pipelines pause their clocks, and the producer waits without any
source/audio/output operation deadline in flight. The desktop may then SIGSTOP
the process until SIGCONT followed by the matching resume command. Each
output's pipeline has finished changing state when the pause is acknowledged,
and again when the resume is, whatever its sink holds.

No sink of an output changes state asynchronously, and `VaProgramSink` asks its
pipeline for a state only when none is pending. A GStreamer pipeline with a
state change pending only notes a request for the state that change is going
to, for a higher one or for its next one, and does nothing else. A request for
a state below the one the change is passing through is carried out at once,
which is why READY and NULL always got an output out. The first kind lost a
pause in two ways. A renderer answered a pause asynchronously, and with no
picture in it the pause stayed pending until one came. The resume then left
the sound sink paused, where its device may not start, and a paced preview with
sound ended at `Program audio device refused resume`. A sound device that keeps
no time made that the usual case, because every picture leaves the renderer as
it comes. A device that keeps time lost the run the same way once the last
picture given had been shown, as the sink before this change did in the sink
test. No paused
run of either runner on such a device was lost; that they pause within moments
of giving a pair would explain it, and was not measured. The other way was a
pause between the arrival of an output's first picture and the pipeline's own
step from its asynchronous start to PLAYING: it was never carried out, the sink
went on waiting in PAUSED, and the output ended at `Program output did not
finish EOS`.

So an output's own sink has `async` off, as its sound sink always had: for a
preview, the discard output and the archives alike. Its pipeline waits in
PAUSED until its timeline's first picture is in that sink, or the end of a
stream that has none, and plays from the owner's next call that looks at the
pipeline, which a call that only reads the preview's counters or hides it does
not; an owner that is waiting is woken for it. So the clock still starts with
the first picture, at the output's creation and after a seek. For a runner
that call is the next pair's, where the sink's own preroll used to start the
clock as the picture came. A first picture that came to a clock already
running would be late by its way to the sink, and a renderer that drops late
pictures would drop it and every late picture after it: its rule of one late
picture a second needs a picture it has rendered. A pause or a resume before
the timeline's first picture is in the sink changes nothing in the pipeline. A
state change that does not complete in its call ends the output with `Program
output left a state change pending`.

`va_program_sink_test` makes each of the two happen. It gives a preview its
pictures one at a time, each when the one before has left the graph, then
pauses and resumes it: unpaced, paced to the system clock, and paced to a sound
device without a clock. And it asks for a pause while the thread that posts a
pipeline's ASYNC_DONE is held. A pipeline whose sinks are not asynchronous
posts one only when a sink commits a state from its streaming thread while the
pipeline is changing it, and the test lets that poster go after two seconds.
With the sink as it was, the first ends at the refused resume and the second
with the pause left pending. The lifecycle harness's `preview_realtime` plays
a paced run with its audio to that device through two pauses on both runners.

`@set-render-audio-muted 0|1` changes only preview volume and emits the existing
`HSTREAM_RENDER_AUDIO` acknowledgment with its branch count. Archive PCM and
encoded audio remain unchanged. `@quit` or `q` drains completed output like
desktop Stop. SIGINT/SIGTERM also interrupt a paused control waiter.

`runtime.amd.maximum_runtime_command_bytes` bounds both retained line storage
and input work per unpaused service call. Overlong/malformed commands report
an error; a truncated line is never executed at EOF. Ordinary stdin EOF leaves
playback running; EOF while paused cancels because no resume can arrive.
Controls become active after preparation and before the first processed pair.
Queued quit and end-of-recording seeks consume no frames. Model preparation is
not acknowledged as a paused playback graph. Preview-channel routing uses the
generation protocol given later in this section; in the default runner
additional runtime mutations remain pending, among them the live referee and
goalie filters and camera-control resets. The shared graph takes the
property commands, the players' drawing and the Pipeline tab's requests
described below. The filters and the reset reach it through `dsplaytracker0
runtime-tuning-config-file` rather than a control of their own. AMD startup
already reads both role filters. No case has sent that property to either
runner, and the shared runtime catalog and serialization tests do not
establish live AMD mutation support.

`@seek POSITION_NS GENERATION` seeks local preview/discard runs relative to the
configured playback start. `@seek-relative DELTA_NS GENERATION` jumps from the
last completed playback position, clamping signed jumps to the run horizon; archive outputs,
a run that replays a recording's telemetry, paused requests, stale generations
and positions past the synchronized end are
rejected before graph mutation; on the shared graph so are a run that records
telemetry, a pending rotation and an open scoreboard selector. The stereo owner selects the exact first pair
at or after the target. Audio seeks to that pair and restarts its sample origin.
Output graphs go through READY to flush queued audio/video and restart at zero,
retaining the VA pool, native window and volume choice. Inference/stitch resources
survive; tracking history resets, and so does the camera's on the default
runner. The shared graph keeps the camera through the flush and seeds it from a
recording, described below. A failed partial seek retires playback. Seeking
exactly the synchronized recording end completes the local run.

Completed frames emit the desktop `HSTREAM_PROGRESS` fields with position and duration
relative to the configured start, remaining time, rate, FPS and generation.
The displayed horizon respects an explicit time limit; absolute source times
remain in `HSTREAM_AMD_FRAME` diagnostics. Position
queries never advance timed runs: the time limit counts completed video across
seek segments. `@reset-progress-rate GENERATION` implements the existing reset
acknowledgment and generation fencing; resume/seek also clear rate history.
The shared rate estimator reports an unknown ETA if an extremely slow rate
would overflow its nanosecond clock, on either backend.

### Diagnostic preview frame capture

`@capture-preview-frame CHANNEL /absolute/path/frame.png` writes one picture
of what a preview channel presents and says which picture it was. Both AMD
runners answer it in the NVIDIA application's records, each printed by itself:

```text
runtime preview frame channel=C path=P width=W height=H
runtime preview frame identity channel=C path=P generation=G pipeline-pts-ns=T
HSTREAM_PREVIEW_CAPTURE {"version":1,"interface":"qt",...}
```

The default runner has one preview and answers `program` and `main`. The
streaming runner, and calibration playback in either CLI, answer every channel
the launch gave a window: `program`, `stitched`, `sourceN`, and `main` for the
run's main channel, which is `stitched` in calibration playback. A channel the
run has no preview of is refused by its name:
`runtime preview frame unavailable channel=C path=P message=This run has no
preview of that channel`. A channel whose window shows nothing has the message
`GPU preview has not presented a frame`: a channel that is not the selected
one, a selection before its first picture, a run before its first pair. A path
that is not absolute or whose directory is missing is answered `failed`, and
so is an image that cannot be written. A run with no preview at all refuses
every channel by its name.

`G` is the request the channel was shown under: 1 for `--ui-preview-active`,
then the generation of the `@set-preview-active` that selected it, and 0 for a
window launched without the desktop's channels. `T` is the picture's time on
the preview's own timeline, which starts at zero with the run's first pair and
again at every seek. A window keeps the picture it held until a newer one
comes, so a capture straight after a selection can find a picture older than
the selection: it gets the first record alone.

The picture and its time are one draw's. The command arms one request and
asks the sink to draw the picture it holds once more. The sink's draw callback
(`VaProgramSink`, `client-draw`) reads the GL texture of the sample it is
about to present and takes that sample's time in the same call. A draw that
clears the window instead, for a hidden preview or for a picture older than
the selection draws, answers that there is no picture. Only when the sink
holds no picture at all, at the run's start and after a seek, and one has
been pushed, does the capture wait: for that picture's draw, up to
`runtime.amd.operation_timeout_ms`. The streaming runner first lets its
outputs take every pair the source was given, as it does before a pause, but
not in a paused run or behind an open scoreboard selector, whose outputs take
none.
That is a wait of its own, on the thread that feeds the graph and up to the
same bound, and where it runs out the run ends with `Timed out waiting for
the Program outputs before a capture`. By reading it needs no pair that the
source has not been given. A
capture behind `HSTREAM_SEEK status=ok` therefore shows a picture of the new
place, its first pair at `pipeline-pts-ns=0` when the command comes with the
seek, and never a picture from before the seek: the sink's `ResetTimeline`
leaves it holding none. The capture's own wait holds the thread that feeds
the run, for up to the operation timeout, which is 30 s in the baseline. No
test of this change reaches the bound. A paced run with sound could, until
a paced preview was given the audio that covers its picture
([Program audio on AMD](#program-audio-on-amd)). The paced
mapping
(`common/PacedPlayback`, which both backends share) lets a picture through
to the sink once sound up to the picture's end has been admitted, and a
runner gave each pair the recorded sound up to the sample nearest the pair's
end: 801 or 800 of them at 48 kHz and 59.94 pictures a second. A
timeline's first picture whose pair got 800 was 16.7 µs short of sound and
went through with the next pair's, and the next pair could not come while the
thread that feeds the run waited in the capture. A capture that reached the
runner between such a first pair and the second therefore waited out the
bound and got no picture, and with the sink as it was then the run ended
with it.
The paced mapping waited for the same sound, with a bound of its own,
`runtime.local_playback.mapping_timeout_ms`, which the baseline also sets to
30 s. The two waits began within milliseconds of each other, and when the
mapping's ran out the output failed: `Could not preserve paced audio/video
presentation ... Monitor audio mapping is invalid, unavailable or exceeded
its bounded history`, at the capture's own call or straight behind its
answer. By the runners' code the run then ended: the default runner on that
status or at its next surface, the shared graph when the preview's branch
fails. That was read, not run. The review's two probes measured the output
at the sink on the RX 9060 XT. One gave a first pair of 800 samples with
both bounds at 30 s: no picture after 30.000 s, and 40 ms later the output
had failed, 3 of 3; with 801 samples the picture came in 5 to 7 ms. The
other, with a first pair one sample short of another length, ended the same
way in its run at 30 s and in seven with both bounds at 3 s. The
mapping's bound stands still while the output's pipeline is asked to be
PAUSED, and the pause protocol keeps an output there until its timeline's
first picture has come (Related PR:
https://github.com/cjolivier01/HockeyMONStream/pull/693). With it only the
capture's bound ran: on the three changes merged the first probe had no
picture after 30.000 s, an output that went on and took the second pair, and
the picture in a second capture, 3 of 3. That change's runs of the desktop's
seek check on such a merge met it on the Radeon 780M in 2 of 10 runs, each a
capture behind a seek: no picture after 30 s, and the run ended normally at
the check's Stop. In this change's own seek runs 3 of 17
seeks began with such a pair, and so did every run's own start, 7 of 7; each
time the second pair reached the output before a capture did. The cause was
removed by giving a paced preview, with each pair, the sound up to its
picture's end. In a paced preview the redraw presents the picture the
sink has prepared for its next interval, up to one interval early
(`gst_glimage_sink_redisplay`): the capture is that picture's, pixels and
time. `va_program_sink_test` holds which picture that is, with a picture due
four seconds after the one on the window: a capture asked for a second after
it was pushed has to be that picture's, on both GPUs. It does not check when
the capture is answered: one answered by that picture's own draw at four
seconds would pass too. In the review's trace on the 780M it was answered
8 ms after it was asked, 2.99 s before the picture's time. The review's
probe looked at a paced preview
with two surfaces straight after each push and was given the picture before
the pushed one in every look: the one the sink had just shown, since with
two surfaces a picture gets a surface only once the one before it is on the
window. Those looks were not early.

A preview's sink is not given the pushed VA surface. It is given a picture
that the GL colour converter makes from it, and the GPU runs that conversion
only when something makes it: nothing on the way waits for it, and a draw at
the picture's time need not. In the tests' display, which has no surface, a
picture that had been drawn at its time was still made from its VA surface
when it was next read: the readback made the GPU run the conversion, the
draw had not. The review's probe saw that under a sink edited to give a
shown picture's surface back once its converter had the next picture: a
capture named picture 1, which had been drawn, and showed frame 3, rendered
into that surface since. So a picture reads its surface for as long as the
sink has it, drawn or not, and it is its buffer's picture only if nothing
else is rendered into the surface in all that time. `VaProgramSink`
sees to that for a preview: two pad probes on the preview's `glcolorconvert`
give the converter's output the converter's input as its parent buffer, and
the input holds the pushed surface. The surface is then out of the pool for as
long as the sink has the picture, waiting for its time or on the window, and
goes back when the sink lets the picture go: for a newer one, when it drops
the picture, or when the timeline is reset. An output that waits for a surface
(`Acquire`) waits for its sink where every surface is out, which is how a
paced preview holds its producer to the clock. One that does not wait
(`TryAcquire`) leaves a picture out. There is no GL call and no lock in this:
a picture costs two probe calls and one meta.

With GStreamer 1.24.2 a picture kept its surface before this. Its converter
copies its input's metas to its output, the upload's reference to the pushed
buffer among them (`gst_gl_color_convert`, `_do_convert`), so its output
names the pushed buffer, and with the probes the converter's input as well.
1.28.2's converter no longer copies
them, and the base transform never copies a meta tagged `memory-reference`.
On the RX 9060 XT with 1.24.2 the converter's output named the pushed buffer
as its parent, and with a picture in the sink the pool gave another surface.
On the Radeon 780M with 1.28.2 the output named none and the pool gave the
pushed surface again. The converter converts on both: the upload gives it one
external-OES texture on the RX 9060 XT and the surface's two planes on the
780M.

What that did on the 780M, at commits whose sink was the one `master` then
had, with the capture added: each of 12 captures of the shared-graph runner's playing
Program preview, launched without the desktop's channels, was the next frame
of the Program archive written in the same run, while each of those archive
frames was its own pair. The default runner's captures, those of a launch
with the desktop's channels and every capture on the RX 9060 XT were right at
such commits. `master` had no capture then, so none was taken at `master` itself.
A first form of the fix
kept a reference of the output's own to each pushed surface until a newer
picture was drawn, and gave the oldest back when the pool had none. That
covered a preview that is not paced. A paced preview whose producer is ahead
of its clock has every surface out all the time, and there the reference
given back was that of the picture waiting in the sink: in the review's probe
18 of 21 captures of such a preview showed the picture pushed eight later.

Nothing waits for the GPU to have finished a window's draw before the surface
is given again: the surface goes back when the sink shows the next picture,
as it does with GStreamer 1.24.2. A capture is not touched by that, since its
readback is done before the call returns. The camera tabs' player
(`SourceCameraPlayer`) has the same upload and conversion in front of its
`glimagesink` and was not run for this. Its decoder, upload, converter and
sink share one streaming thread, so the decoder is not asked for its next
frame before the sink has been handed the picture.

With `HSTREAM_PREVIEW_CAPTURE_METADATA=1` at launch the third record follows.
Each preview's owner then keeps, for its newest pictures and by their time
`T`, the two camera frames and the Program crop of each picture it handed
over (`program/PreviewFrameCapture`, `PresentedFrames`): chapter URI, frame
PTS and size for each camera, and the cropper's transform. These are scalars,
the pool's frames plus eight entries, and a seek clears them. The streaming
runner asks its stitcher for `emit-frame-pair-meta=1` in such a launch and
copies the pair and the cropper's transform from each frame's metadata; an
NVIDIA launch names that property in its evidence configuration. The default
runner has both at hand: the pair it submitted and the crop its renderer
computed, in the cropper's form (`ProgramCaptureCrop`). A source channel's
receipt names no pair and no crop, as on NVIDIA.

Nothing is read back, mapped or copied for a frame that is not captured. A
draw pays one atomic load. The one transfer to the host is what the command
asks for: its answer is an image file, which the desktop's check and the
comparison with decoded camera frames read on the CPU, and no path writes
such a file from a GPU surface without it. One capture costs one
`glReadPixels` of at most
32 MiB of RGBA on the GL thread, the bound of the NVIDIA preview's capture,
and one PNG or JPEG encode on the thread that feeds the run, which stands
still meanwhile. A texture over the bound is read at the first level of the
mip pyramid the preview already builds for its filter, which needs OpenGL 3
or OpenGL ES 3: a 3840x2160 Program picture (33.2 MB) is read whole, a
7680x4320 one at half its size. From the command to its last record a capture
of a paused run took 25 to 55 ms on the RX 9060 XT, whose previews are
1192x670 (Program) and 1778x468 (Stitched), and 0.09 to 0.20 s on the Radeon
780M, whose Program preview is 3840x2160 and whose 7102x1874 Stitched texture
is read at level 1, 3551x937.

`preview_frame_capture_test` and `runtime_control_test` hold the records, the
image, the bound, the table and the command's parse on both backends, without
a GPU. `va_program_sink_test` captures synthetic pictures whose pixels name
their frame, in NV12 and P010: the first picture, a run of them, the bound,
pause, hidden and fenced selections, a seek and the end of the stream. It
also holds the surface fix. With the smallest pool, a picture in the sink,
shown or taken while hidden, and the other surface out, the output has none
to give; what is rendered into the other surface leaves the sink's picture as
it was; and the picture's surface comes back when a newer picture has taken
the window. A paced preview with two surfaces, its first picture shown and
its second due four seconds later, has no surface to give while the second
waits, at every look in the first second of the four, and both after a
flush: an output that kept only the surface of the picture its converter was
given last gives the shown picture's back there. A host that stalls for
three seconds in that case, between the first picture's draw and the last
look, fails it with a message that is then not true: the second picture's
time has come. And a
paced preview is pushed ahead of its clock, with the
runners' pool of eight in both formats and with the smallest pool, and
captured at every fourth picture: each capture's pixels must be the picture
its time names. With GStreamer 1.24.2 these cases pass without the fix, so
they can fail only where the converter does not keep its input.
`va_program_bridge_test` captures from a preview whose pictures' time in the
graph starts two seconds in, and again behind a seek: each capture must name
the camera pair of the picture at its time.
`preview_capture_graph_test` runs calibration playback on two synthetic
cameras whose every frame is one grey, and compares each captured picture's
two sides with the frames its receipt names, across two seeks and a channel
change. Its last run plays at normal speed, which these small pictures leave
the graph far ahead of, and is captured as it plays. `amd_preview_capture_test`
and `streaming_preview_capture_test` run
either CLI on a real recording, offscreen: they decode the frames each receipt
names on the CPU, put them through the game's saved maps and the receipt's
crop, and require the captured image to be those frames and no neighbour's,
with their levels and their colours: the comparison is made a channel at a
time, each channel has to fit the frames' with a gain between 0.95 and 1.05
and an offset within eight levels of 255, and each two channels' difference
has to follow theirs. `amd_preview_capture_picture_test` holds that
comparison to pictures it makes, without a device.
Their case `paced`, which is not among the default cases, does the same for a
Program preview at normal speed without sound. The launches of one run of
either test share a state directory inside the test's temporary directory,
so that a launch's diagnostics session does not replace one of the account's.
`make test-amd-video` runs the first three hardware tests. The recording
tests take a saved, unrotated, calibrated game as the lifecycle suite does:

```bash
HSTREAM_AMD_TEST_GAME_ID=<game> HSTREAM_AMD_TEST_START_SECONDS=60 HM_GAME_DIR=<games root> \
  bazelisk test --config=opt --config=rocm --local_test_jobs=1 --test_output=all \
  //src/apps/hstream-cli:amd_preview_capture_test //src/apps/hstream-cli:streaming_preview_capture_test
```

On December 23, 2026 these tests passed at `f18eb5252` on the RX 9060 XT
with GStreamer 1.24.2 and on the Radeon 780M with GStreamer 1.28.2, the
previews drawn into no window. Every picture compared was its named frames'
and no neighbour's: 16 a GPU from previews that are not paced, with a
correlation of 0.99 or more (1.0 for a camera's picture) and the nearest
neighbour's error 2.5 to 47 times the named frames', and from a paced Program
preview 11 on the RX 9060 XT and 3 on the 780M. At that commit a paced
preview without sound drew about one picture for each second of this
recording on either GPU, since both play it slower than it was recorded and
the sink dropped late pictures (Related PR:
https://github.com/cjolivier01/HockeyMONStream/pull/690), so few looks found
a picture the run still named. With the first
fix's sink under these tests, the sink test's paced case and the graph
test's run at normal speed fail on the 780M: the capture shows the picture
pushed eight later. On the RX 9060 XT they pass with the fix taken out.

The sink test's case of a shown picture and one waiting came after those
runs. The review had found an edit that every other case passed on the 780M:
an output that keeps only the surface of the picture its converter was given
last. At `a9af13c18` the sink test passed three times on each GPU and the
graph test once. With that edit the sink test fails in the new case on the
780M, `a surface was given while the sink had a shown picture and one
waiting for its time`, and the graph test still passes. On the RX 9060 XT
the edit passes the new case, since GStreamer 1.24.2's converter keeps the
surface itself, and ends the test in its clocked preview with `Program
output pool stalled`.

### Desktop build boundary

`//src/apps/hstream-ui:hstream-ui` now builds with `--config=rocm` and
`--repo_env=CUDA_PATH=/tmp/hstream-no-cuda`. Its executable does not link CUDA,
TensorRT, DeepStream or NVIDIA surface libraries. The existing desktop window,
configuration editors and CPU stitching/rink-map helpers remain shared. GPU
memory detection uses HIP in this build and preserves the existing memory-profile
threshold. CUDA builds retain their existing query and optional dialogs.

Camera Experiments and Highlights still own NVIDIA-only video pipelines. Their
buttons are disabled with an explanation in the ROCm build; no placeholder video
backend is substituted. The AMD desktop launcher requires the matching CLI and
preserves the caller's VA/MIGraphX search paths. The desktop selects the private
VA runtime itself at startup, and the CLI it starts inherits that and selects
its MIGraphX core. It does not stage
DeepStream plugins/libraries and uses a separate GStreamer registry. Installed
runtime packaging remains pending.

### Stitching Experiments candidates

The ROCm desktop's **Stitching experiments…** dialog is the NVIDIA desktop's.
None of it is compiled out, and its runner is the AMD CLI. It starts the same
two launches in both builds:

- A candidate's solve is `hstream-cli --stitching-calibration-only
  --enable-sinks=FAKE -t=1` on the candidate's private game, with the
  candidate's owner (`--clean-expected-invalidation-id` and
  `HSTREAM_CALIBRATION_INVALIDATION_ID`) and its reference
  (`--stitch-frame-time`). The AMD CLI resumes the pending generation the
  dialog staged, cleans from the control points and runs the calibration graph
  of [AMD stitching calibration graph](#amd-stitching-calibration-graph), then
  plays one second into the fake sink.
- A candidate's moving comparison is the same mode with `RENDER`,
  `--render-realtime` and the dialog's window as the Stitched channel
  (`--ui-preview-windows=stitched:XID --ui-preview-active=stitched`). The
  completed alignment is reused: the launch runs no matching and no map
  render.

Promotion, the experiment store, frame inspection and the saved still are CPU
code in the desktop. `stitching_experiment_dialog_test` parses the solve and
the preview it captured from the dialog with the AMD option parser
(`AmdPipelineOptions`), in every build that has the test, and fails on an
option that parser does not know or reads differently.

A game the AMD CLI calibrated by itself holds a completed calibration whose
generation claim records the feature size, and no
`stitching.control_point_resolution` of its own. The dialog's row for the
main calibration failed on such a game in either build of the desktop
(`Unable to inspect the main calibration: invalid node`), which left the
editor disabled. It now reports the size the claim records. The NVIDIA CLI by
itself records no completed calibration, so a game it calibrated has no Main
row and never met the failure.

The dialog test's real modes read either runner's records. A run that
completed says `App run successful` on NVIDIA and `HSTREAM_AMD_COMPLETE
frames=N` here, and the Stitched channel's first picture is `HSTREAM_PREVIEW
channel=stitched status=ready ... message=First GPU frame presented`, where
NVIDIA writes the message in lower case. `docs/stitching-experiments.md` has
the commands.

On the Radeon 780M and the RX 9060 XT the test's `--gpu-smoke` mode solved two
one-frame candidates of a two-chapter recording in their private games (60
frames each into the fake sink), replayed five seconds of each with pacing on
(300 frames), promoted one, after which each of the game's 13 stitching
artifacts, the generation identity apart, was the selected candidate's file,
and then played five seconds of
Program on the promoted maps without capturing or matching again: 300 frames,
with 7,054 and 7,065 track observations. The game had been calibrated
by the AMD CLI alone, with a 2,048-pixel canvas limit. On the 780M the two
previews were drawn in the dialog's own window on a virtual X11 display, the
second at 1904×624; the saved log begins after the first one's size. The RX
9060 XT host's virtual display takes none of the AMD
preview's pictures (the preview's source ends as `not-negotiated`, as the
desktop check there does), so its previews ran with
`HSTREAM_AMD_PREVIEW_OFFSCREEN=1`, at 1586×512 and 1588×512: a preview is
fitted to its candidate's canvas.
An unattended run also needs a null ALSA device that suits the host's
GStreamer, as [Desktop Program preview](#desktop-program-preview) describes:
with the bare `null` device the preview on the RX 9060 XT host never showed a
picture. The 780M's previews here ran with that bare device. These modes read
the runner's records and count the frames they name; they compare no
pictures. [Match editing](#match-editing) later found that a paced preview on
that device, on that host, drew two pictures of its passage and then stood
still. A paced preview keeps late pictures now
([Program audio on AMD](#program-audio-on-amd)).

`--gpu-preview-recovery`, `--gpu-browse` and `--gpu-cancel` passed on both
GPUs. A second candidate selected during a preview did not replace the
running one, Stop cleared the candidate's process owner, and a looped passage
restarted under a new owner. Stop and Close end a preview with the runner's
`q` command, which the dialog writes with its newline: the AMD runner
executes a command when its line ends. A passage stopped while it played
ended with the runner's own `HSTREAM_AMD_COMPLETE`, 0.34 and 0.35 s after
Stop on the 780M and 0.86 and 0.59 s after it on the RX 9060 XT. Without the
newline the picture went on for the dialog's three seconds and the runner was
then killed. A finished candidate's saved panorama, its
captured pair and its runner log opened while the next candidate solved, and
Edit matches became available once the batch was idle. Cancel batch during
the first solve ended the AMD runner with `CANCELLED: Stitching calibration
cancelled` and exit status 130; nothing stayed claimed, and both candidates
solved when the batch was started again. The NVIDIA runner on an RTX 4090
was still alive after the dialog's three seconds in four of six runs, was
killed, and its candidate was kept as `Process group still active; workspace
retained`; in the other two it ended in time. Those are counts and no rate:
the last runs were repeated until the runner was killed, and all were made
while the process guard acted on the kill within its poll of about a second,
mostly after the dialog's one look for the stop; a request now wakes the
guard, and the runs have not been repeated since. `--gpu-cancel` fails
on the retained row, and `--gpu-cancel-accept-retained` accepts it once no
game stays claimed. `--gpu-cancel` also reads the dialog's line for the
cancelled candidate, because a row reads Cancelled for a killed runner too
when the dialog confirms its stop. At first the mode took either runner's
interrupt status, 130 or 0. So it passed on both Radeons with `Candidate 1:
Cancelled; Runner exited 130`, and on the RTX 4090 in four runs, two of each
cancel mode, with `Runner exited 0`. It now requires the status of the runner
its build has, 130 in a ROCm build and 0 in an NVIDIA one. With that it passed
on the 780M (130) and on the RTX 4090 once in each cancel mode (0); the RX
9060 XT was not run again. Since the mode reads the line it has run six times
on the RTX 4090, three times in each cancel mode, and the runner ended in time
in each. With a dialog that kills its solving runner instead of interrupting
it, the row on the 780M still read Cancelled, with `Runner exited 137`: the
mode failed there and `--gpu-cancel-accept-retained` passed.

With the same Hugin 2023.0.0 binaries and libraries, the two Radeons produced
the same bytes for both candidates: both stills, both projects with their
control points, the six maps, the seam and the panorama. The RTX 4090's
candidates differ from them: from the start of a recording the NVIDIA
source's first synchronized pair is one frame earlier than the AMD source's
in both cameras, so the solve matches other stills. The 100-point candidate
has 100 control points on all three GPUs, the 150-point candidate 147 on the
RTX 4090 and 150 on the Radeons. The panorama line is the same (2047×619,
207°). The cameras' pitch differs by at most 0.08° and their yaw by at most
0.73°; their roll is zero in all six projects.

What is still refused or unchecked on AMD:

- **The moving comparison is slower than the recording.** Pacing keeps a
  passage from running ahead of the recording, and neither GPU keeps up with
  it: five seconds of the 59.94-frame recording played at about 28 frames a
  second on the 780M, in its window (11 s), and at about 49 on the RX 9060
  XT, offscreen (6.3 s).
- **Closing the dialog during a preview** is held by the dialog test's CPU
  case alone; no real mode closes during a passage.
- **Stop while a preview's runner is still starting** has no hardware run
  here. By the code, the command waits in the runner's input until its command
  loop begins; the runner then ends with `HSTREAM_AMD_COMPLETE frames=0`, as
  `amd_stitched_playback_test` requires of a command queued before a run, and
  also prints `HSTREAM_CALIBRATION stage=playback-restart status=failed
  message=Playback did not start`, which the dialog does not read for a
  preview. A runner more than three seconds from that loop is killed by the
  dialog first, as before. The dialog test holds the dialog's side of both
  with a fixture runner that sleeps before it reads its command.
- **The distributed workflow.** `hstream-experiment-task` still refuses
  every GPU stage on a ROCm profile, as the paragraph on distributed
  Stitching Experiments above says. The dialog's own local batch does not go
  through that task.

### The player frame scan of Stitching Experiments

With **Prefer player-rich frames** checked, which is the dialog's default for
more than one frame, a batch calibrates an ordinary baseline with its ice
mask, scans that baseline for frames with players in the cameras' overlap,
and solves its Players candidates from the pairs the scan selected. The scan
and the selected-frame materialization are launches of the CLI, and the ROCm
CLI has both (the one application's are under [The player scan in the one
application](#the-player-scan-in-the-one-application)):

- `hstream-cli --stitching-player-scan-output=REPORT -t=SECONDS`, with
  `--stitching-player-scan-interval-ms`, `--stitching-player-scan-frame-count`
  and either `--start-time` or the desktop's pair
  `--stitching-player-scan-reference` and
  `--stitching-player-scan-playback-start`. It reads a completed baseline and
  writes the report. It calibrates nothing: a launch that ordinary Play would
  calibrate first is refused with `Player frame scanning requires a completed
  baseline calibration`, in the NVIDIA application's words.
- `hstream-cli --stitching-materialize-selected-frames` under a candidate's
  owner captures a frozen plan's frames into the game's retained inputs,
  prints `HSTREAM_MATERIALIZATION status=complete selection=FINGERPRINT` and
  ends with the calibration still pending for its solve. Only the distributed
  workflow and an exported job start it; the desktop's own batch does not.

The option checks are the NVIDIA application's, with its messages. Both
command lines hold a scan to the same bounds through one function
(`PlayerFrameScanArgumentsInRange`: 1 to 300 whole seconds, 100 to 10,000 ms,
2 to 16 pairs). A scan uses none of the sinks its launch names, as on NVIDIA,
where a fake sink replaces them, but the AMD launch still has to name some:
`--enable-sinks` is required of every launch that is not a cleanup. The AMD
CLI refuses two options that the NVIDIA application lets a scan have,
`--clip-end-time` and `--require-telemetry-replay`, and an interval or a
frame count without the report option, which that application ignores. A
materialization launch takes `--enable-sinks=FAKE` alone, where the NVIDIA
application replaces whatever sinks it is given, and it prepares the
calibration's assets, which the NVIDIA launch skips. A number the launch
does not give comes from the launch's configuration,
`hstream_ui.stitching_experiments.scan_interval_ms` and the effective
calibration frame count; the NVIDIA application has 500 ms and 4 compiled in,
which are the baseline's values. A game whose saved count is 1 is therefore
refused when the launch names none, where the NVIDIA application would scan
for 4; the desktop always names both.

The scan itself is one implementation. `PlayerFrameScan` (the sampling gate
on the detector's input, the observer after the rink filter, the mask
authority check, the scoring, the report and the identity checks at the end)
no longer reads the NVIDIA application's context. It asks a
`PlayerFrameScanGraph` for five things: the stitcher's rotation, the
detector's two identities, the detector's component, and a description of
the built graph (pipeline, detector, rink filter, canvas limit, the filter's
two box offsets and whether it requires the saved mask).
`DeepStreamPlayerFrameScan` answers for the NVIDIA application from its
elements' properties, and `AmdPlayerFrameScan` for this one. The wrapped
search window (`PlanPlayerFrameScanSession`) is shared as well.

The AMD graph is `program/AmdPlayerScanGraph`: the paired VA source, the
shared `hmstitcher` on the saved maps with Program's tone and the saved
rotation, `hminfer` at interval zero, `hmfieldmask` and a fake sink. The
stitcher leaves each pair's identity on its frame (`emit-frame-pair-meta`)
and is given the Hugin generation the launch looked at, so maps that changed
in between are refused. The launch resolves as ordinary Play would, with
telemetry reuse off: a scan is the detector's own reading whatever the game
says of historical telemetry. It also drops `HSTREAM_CALIBRATION_PENDING`,
`HSTREAM_CALIBRATION_START_STAGE` and `HSTREAM_CALIBRATION_INVALIDATION_ID`
from its environment, as the NVIDIA application does for a scan: the
stitcher and the rink filter read a calibration run's owner there, and one
left over from another launch would have the filter refuse the baseline's
own mask as superseded. A wrapped scan that reaches the recording's end
prints `HSTREAM_PLAYER_SCAN status=wrapping playback_start_ns=N` and builds
the graph again at Playback start, in the same process. An interrupt ends it
with `CANCELLED: Player frame scan cancelled before completion` and no
report, whole or partial; the exit status is 130, as for a cancelled
calibration. The game owner's stop takes the same way out in the code, with
status 143, a termination's; every cancellation that ran was an interrupt.

A report names its detector by two identities, and they are of another kind
here than on NVIDIA. The model identity hashes the inference file, the
detector's component, the ONNX with its external tensors, the label file and
the launch's tiling; the inference file must still hold the text the launch
read. The runtime identity is the compiled MIGraphX program's key in the
model cache, which names the parsed weights and shapes, the precision, the
GPU and the loaded runtime libraries. The key is a cautious one: it also
takes the kernel release and the launch's `LD_LIBRARY_PATH`, `LD_PRELOAD` and
every `MIGRAPHX_`, `HIP_`, `ROCM_`, `ROCR_`, `HSA_`, `MIOPEN_`, `ROCBLAS_`,
`HIPBLASLT_` and `AMD_` variable, so a second launch writes the same report
only from the same environment. A launch with
`runtime.amd.model_cache.enable: false` has no such key and is refused by
name. Both materials begin with their runtime's name, so the identities a
report records on one backend are never the other's, whatever files the two
share. Nothing compares a detector identity between launches, so by the
code a plan selected on one backend is still solved by the other; no run did
that. The model identity is the same on the two Radeons, and the runtime
identity is not: each GPU compiles its own program.

On the RX 9060 XT and the Radeon 780M the launch scanned ten seconds of a
two-chapter recording from one minute in, by `--start-time` and in the
desktop's wrapped form: 20 observations at 500 ms and two pairs selected.
With its reference three seconds before the recording's end it read to the
end, printed the wrapping record, built its graph again at Playback start
and reported 16 observations. A ten-second scan took between 24 and 47 s on
the RX 9060 XT and between 32 and 53 s on the 780M, on hosts that other jobs
were loading, and 16 s on the RTX 4090. `amd_player_frame_scan_test` holds
the launch on hardware: it calibrates a private game by ordinary Play, scans
it in both forms, and requires a second launch, a launch under
`telemetry.reuse.mode=detections` and a launch under another calibration
run's environment to write the first one's report byte for byte. Each
report's runtime identity must be the one of the program key that the
launch's model cache printed. It also checks an interval taken from the
configuration, the model-cache refusal, an interrupt with its exit status,
and a launch for another canvas limit, which is refused and calibrates
nothing.

The dialog test's `--gpu-player-smoke` passed on both GPUs: a baseline with
its mask, one scan, two Players candidates solved from the two selected
pairs, frame inspection, promotion, five seconds of Program on the promoted
maps without capturing again, and a third variant that the reopened dialog
solved from the retained stills with no scan. It passed with its three
passages shown as well: in the dialog's window under a virtual display on
the 780M host, and with the runner's offscreen preview on the RX 9060 XT
host. Such a batch writes more lines than the dialog's log keeps, so the
test reads the log through a reader that counts what the log drops.

`--gpu-player-cancel` pressed Cancel batch two seconds after the scan's
graph had loaded its maps. On both GPUs the AMD runner ended with
`CANCELLED: Player frame scan cancelled before completion` and exit status
130, inside the dialog's three seconds; there was no report, the baseline
stayed ready and nothing stayed claimed, and the batch scanned once and
solved both candidates when started again. The NVIDIA runner on an RTX
4090, cancelled the same way, printed the same message and ended with
status 1, and its batch went the same way. With a runner that first gives a
Players candidate a `--stitching-materialize-selected-frames` launch, as the
distributed task does, that launch retained the two selected pairs and the
solve after it said `reusing 2 retained calibration frame pairs ... without
recapture`, on the RX 9060 XT as on the RTX 4090.

On one game that the NVIDIA application had calibrated and masked, the AMD
launch read the same baseline, output and mask identities on both Radeons
and made the RTX 4090's number of observations in all three scans (20, 20,
16). The two Radeons' reports agree in every pair, cell and size band. The
AMD anchor pair is one frame later in both cameras (60.009950 s and
60.026633 s against 59.993267 s and 60.009950 s), which is the two sources'
first pair at a seek, so every sample is one frame later. The people the
AMD scan counted by size band over a ten-second scan's samples were
[4, 144, 6] against [6, 143, 5]. The second pair was the same sample in the
scan across the recording's end and the next one, half a second later, in
the two ten-second scans. The selection takes the sample that adds most to
the anchor: one for each coverage cell the anchor lacks and four for each
size band it lacks. On the RTX 4090 sample 11 gains 15 and sample 12 gains
11, because its frame of sample 12 has no person of the nearest band. On
the Radeons sample 11 gains 9 and sample 12 gains 16: their frame of sample
11, one frame later than the RTX 4090's, has nobody of the farthest band,
and their frame of sample 12 has people of all three. Each backend's
observations and the gains the shared rule gives them are measured. Why the
observations differ is not: the frame is another and so is the detector's
runtime, and no run separates the two.

### Match editing

`stitching_match_editor_e2e`, the match editor's real-media check, builds for
ROCm, and `GPU_TYPE=amd scripts/test_stitching_match_editor_e2e.sh GAME` runs
it with the AMD CLI as its runner. `docs/stitching-experiments.md` has the
command, the backend selection and what the check reads. Nothing in the
workflow is AMD's own code: the editor, the match sets and the edited
candidate are the desktop's CPU code, and an edited set's recalibration is one
more candidate solve. The AMD CLI resumes the generation the dialog staged,
and the shared `hmstitcher` loads the candidate's retained pairs with the
saved matches (`reusing 2 retained frame pairs with manual matches; automatic
matching is bypassed`) and captures no frame.

On the Radeon 780M and the RX 9060 XT the check passed, at a calibration
reference of one minute into a two-chapter recording. The AMD CLI solved an
automatic candidate of two pairs. The check opened its matches, moved one
endpoint by 1.25 pixels, deleted a match of each pair through the editor's
controls and saved the Manual candidate, and the AMD CLI recalibrated that in
its private game from the same four stills: 198 control points for 99 and 99
matches. The candidate's preview then showed three different pictures in the
dialog's window by the default screen capture, each more than half a second
after the one before (582 and 555 ms on the 780M, 721 and 570 ms on the RX
9060 XT). Stop ended the runner with its own `HSTREAM_AMD_COMPLETE` (46 and
87 frames into the passage), the candidate was promoted, the promoted Main
reopened in the editor with the saved set, and the leveling preview rendered.
The 780M's run was the script's, given no `GPU_TYPE` (`Passed; logs and
screenshots: ...`). The RX 9060 XT's was the check by itself, on a game on
the NFS home; the script had passed there, with `GPU_TYPE=amd`, when the
check still asked for two pictures. The check's `main` mode, which edits the
matches a promoted Main already has, passed on the 780M (196 control points
for 98 and 98 matches), and on the RX 9060 XT before that same change.

With the same Hugin 2023.0.0 binaries and libraries the two Radeons made the
same edit of the same stills and solved it to the same bytes: both stills,
both projects, the six maps, the seam and the panorama. The two sets'
fingerprints differ all the same, also where the two games were at the same
path and their source contexts therefore the same: a set names its input
bundle, the bundle's manifest records each still's source file by its path in
the candidate's private game, and that game lies under a session directory
with a random name.

One edit of one saved game gave the same on all three GPUs. An RTX 4090
promoted an edited candidate; that game's saved state was restored at the same
local path on each host, and the `main` mode edited the promoted Main there.
The RTX 4090, the 780M and the RX 9060 XT saved the same set, by fingerprint,
and solved it to the same twelve files. In the default scenario the RTX 4090's
automatic candidate is of other stills, as for any fresh solve: at a reference
of one minute its two pairs are the frames at 60.010 and 59.993 s (left and
right) and at 60.027 and 60.010 s, and the Radeons' are those at 60.027 and
60.010 s and at 60.043 and 60.027 s, one frame later in both cameras. A
candidate that is edited captures nothing, so that difference reaches a
Manual candidate only through the automatic set it was edited from.

What an unattended run needs of its host:

- **A display whose root window holds what its clients draw.** The default
  capture asks the X server for the root window's pixels at the dialog's
  window. Xvfb is such a display on the 780M's host (GStreamer 1.28.2, Mesa
  26.0). On the RX 9060 XT's host (GStreamer 1.24.2, Mesa 25.2) Xvfb takes
  none of the preview's pictures, and the check ends at `Preview retired
  before changing pixels were captured`. An accelerated X11 display on that
  host is sway on its headless backend, with the GLES2 renderer on the AMD
  render node and its own Xwayland forced. That Xwayland is rootless: it keeps
  nothing in its root window, a read of it with `xwd` fails, and the check was
  not run on it. The check passed there on a second Xwayland started without
  `-rootless` inside the same sway, which is one Wayland window with a root of
  its own, accelerated by the Radeon. That server has to load the system's
  Mesa: with the loader's first choice on that host, the vendor package's, it
  aborts at its start.
- **A sound device, which no longer has to keep time.** A candidate's passage
  is paced and its clock is the sound device's (`common/PacedPlayback`). The
  AMD preview dropped a late picture when the runs below were made. It keeps
  them now ([Program audio on AMD](#program-audio-on-amd)), and with that the
  check passed on ALSA's null device on the 780M, bare and behind the linear
  PCM wrapper, where it had failed for want of a third picture.
  PipeWire's default device, a dummy output on both hosts, keeps time. The
  dialog starts every runner muted (`HSTREAM_RENDER_AUDIO_MUTED=1`), so by the
  code the stream on ALSA's default device is silent; with PipeWire the
  session manager records the stream all the same, as an entry for
  `PipeWire ALSA [hstream-cli]` at default values in WirePlumber's saved state
  (`~/.local/state/wireplumber/`). ALSA's bare `null` device keeps no time. It
  takes sound as fast as it is written: a sample with GStreamer's test sources
  on the 780M's host, with GStreamer 1.28.2, had it take 6.4 s of sound in
  11 ms. GStreamer's own logs of four previews on that device there agree on
  the clock. The pipeline's is the sound sink's, and it ran far ahead even of
  the sound: 23 hours four seconds into one process, 640 to 700 hours by the
  end of a passage. The window's renderer drew the first picture and dropped
  what came next as late, one picture in three runs and 39 in the fourth.
  Seconds later one more picture reached it, between one and 29 hours late by
  that clock, and was drawn all the same. GStreamer's base sink draws a late
  picture when the last one it drew is more than a second older, and three of
  the four logs have its warning for that, `A lot of buffers are being
  dropped.` That picture's quality-of-service message put the mark hours past
  the passage's end, and `glupload`, upstream of the renderer, skipped every
  picture after it. Three of the four runs played their passage to the end: of
  its 1,199 pictures the renderer drew two, 4 to 15 s apart, and stood on the
  second for 28 to 43 s, while the runner's Program output took all 1,199. The
  fourth was stopped 175 pictures in by the check, which then still passed on
  two pictures. A fifth logged run, on the null device behind a linear PCM
  wrapper, which is the text the desktop's telemetry-only check writes for
  itself, went the way of the three: the clock read 93 hours at the end, and
  the renderer drew two pictures, 2 s apart. In two earlier runs on the bare
  device, whose GStreamer logs were not kept, the check's first and last
  captures of the window were the same file. The check asks a screen capture
  for three different pictures, so it failed such a preview once the passage
  was over, at whichever of its ownership checks first saw the runner gone:
  `Preview retired before changing pixels were captured`, `Preview PID no
  longer has its exact native process token` or `Preview runner retired or
  changed under its process guard`. When it asked for two, it passed one such
  run.
  The 780M previews of
  [Stitching Experiments candidates](#stitching-experiments-candidates) ran
  with the bare device; that record counts the frames the runner's outputs
  took and compares no pictures.

What the check does not hold on AMD:

- **The `native-gl-front` capture** is the NVIDIA runner's. It reads the
  renderer's front buffer through `@capture-preview-frame`. The AMD runners
  answer that command now
  ([Diagnostic preview frame capture](#diagnostic-preview-frame-capture)), but
  the check's reader wants an image of the Qt preview window's own size, which
  the AMD capture does not write, so an AMD run has the default screen capture
  alone and needs the display above. A ROCm build of the check refuses the
  capture at its start, with that reason.
- **The reviewed-matches and failed-candidate routes** of the check
  (`HSTREAM_MATCH_EDITOR_REVIEWED_MATCHES`, `automatic-failed`) were not run
  with the AMD runner.

### Desktop Program preview

This section describes the default runner, which the standard ROCm CLI plays a
launch on unless it records telemetry, its stitched output is rotated after
stitching, it draws or reads a scoreboard without saved corners or it is asked
for the shared graph. The shared graph's
previews, which add the Stitched and source channels, are described with that
runner below.

The ROCm CLI accepts the desktop's `--ui-preview-windows=CHANNEL:XID,...` and
`--ui-preview-active=CHANNEL|none` protocol. Program is the available video
channel. Selecting a mapped Source/Stitched tab deactivates Program and reports
that channel unavailable; returning to Program requests a fresh frame. The
third source target reserved by the desktop is accepted even for stereo games.
Unknown/unmapped runtime selections fail without disturbing the current branch.
Generations reject stale commands, and startup begins at generation 1 to match
the UI. The optional desktop calibration revision/reference arguments must
match the saved game snapshot; CLI overrides cannot rewrite that snapshot.
Reference times compare through an exact decimal nanosecond parser, so `62.099`
and `00:01:02.099` agree without rounding distinct references together.
`ProgramCalibration` repeats the owner/reference check against
current saved configuration while the processor holds the Hugin artifact-load
lock, and carries the owner into rink-mask loading. A replacement calibration
during source/model preparation therefore fails startup. The revision check passes when the saved
owner is the requested one and its status is `complete`. It does not read the
record's `artifacts_invalidated` flag: the solver sets that when it commits a
solve as complete, and the desktop keeps it when it records that solve's
finished rink mask, so the flag does not say that a complete calibration cannot
be played.

The desktop invalidates a calibration through the shared cleanup functions and
passes its owner to the CLI. A subsequent AMD Play can rebuild it. The standalone AMD CLI also
accepts `--clean` and `--clean-from-control-points` without a sink or GPU runtime.
`--benchmark-backend` and `--benchmark-decode` are answered as before, without
this parser. For any other command line the launcher parses once before it
selects a runtime, printing nothing, and skips the selection for a valid cleanup,
however the flag is spelled (`--clean=1` is `--clean`). Everything else selects
the runtime first. A command line that the first parse turned down, `--help` and
an invalid cleanup included, is then parsed again under diagnostics, which prints
its usage or its error.
Both accept `--clean-expected-invalidation-id` and resolve the bundled application
from the executable. An explicit `--stitch-frame-time=[-]HH:MM:SS[.mmm]` can
restart an unguarded solve. A matching guard allows an edit to a completed
capture and creates a new generation, including on older recordings without
a backend capture record. Under a guard, a pending capture keeps its reserved reference. In YAML and `--options`, `5.25` and `00:00:05.250` match the same
reserved capture or promoted frame selection. A cleanup holds its
`--stitch-frame-time` to the reference that a promoted selection's plan recorded.
An ordinary NVIDIA launch does not go through the cleaners' edit. Its own stays in
the configurator, with the rules it had: while a selection is promoted it may not
move the reference off the saved one, or else a reserved capture's, or else the
inherited one, and it compares the plan's reference where it binds its capture. Full cleanup preserves a
promoted frame selection and its synchronized inputs. To replace the selection
while changing the reference, explicitly set a different calibration frame count
in the same command. Both launchers validate the replacement count, reference and
control-point limit before releasing the saved selection and manual matches. The
shared transaction preserves the stored representation of equivalent references. A reference edit that starts a solve records the launch's
effective frame count and control-point limit before deleting artifacts. When the
game has no saved sampling values, worker environment settings can supply them.
A pending solve binds the values that its stamp, or the game's canonical key for
the value, records. If a launch option, a settings overlay or a worker setting
contradicts one, cleanup leaves the game configuration and stitching artifacts in
place. A cleanup that owns the pending solve compares both values with the launch's
whole configuration, the user's Defaults included. It owns it under
a guard, and when the application stage enables the stitcher (`hmstitcher: enable`),
which resumes the pending solve it finds; no shipped application file does that. A
control-point limit that neither the stamp nor the game's
`stitching.control_point_limit` holds is then refused, and a frame count that neither
the stamp nor the game's `stitching.calibration_frame_count` holds is read as the
baseline's.
That is so beside a promoted frame selection too: the count is not taken to be the
size of the selection's plan.
A cleanup without an owner does not compare a value that neither holds,
and the user's Defaults do not contest one that is recorded. Both cleaners make
these comparisons before they publish anything.
The cleaner takes the artifact and
configuration locks once and holds them to its last write. It looks for a signal
once it holds its claim, and for a stop just before its first write. A signal or a
desktop **Request stop** that has arrived by then leaves the seam and the
configuration as they were; past that point the cleanup finishes. If the cleaner's
claim is released, or force-released from Review ownership, while it waits for the
artifact lock, it exits 1 and leaves both as they were. If the desktop owns
the game, it retains its claim. A `config.yaml` whose document is not a YAML map
is refused before anything is removed, by both cleaners and by the shared cleanup
the desktop and the web adapter call. A file with no document, or with a null one
(`~`, `null`, `---`), is a game without settings and cleans.
`CleanSelectedFramesTest.h` holds the cases both cleaners decide alike: both
scopes, interrupted and live output authorizations, retained frames, reference
edits, stale guards, launch sampling, the documents that are not maps, the
stamps without a value and what a cleanup prints. `amd_clean_only_test` runs
them against this cleaner and `pipeline_clean_only_test` against the NVIDIA
one. `amd_clean_only_test` adds what only this cleaner has: a command line that
is no valid cleanup, a stop while it waits for the artifact lock, the stage
files it passes by, and its claim on the game.
`pipeline_clean_only_test` runs as four shards. Its `main` takes the checks of
that header by `TEST_SHARD_INDEX` and keeps its own cases, with the ordinary
launches, in the first shard. Each process checks that the rule gives every check
to exactly one shard, and prints the checks it ran.
Bazel refuses `bazelisk run` for a test with shards: run this one with
`bazelisk test`, or with `bazelisk run --test_sharding_strategy=disabled`, which
runs all of it in one process.
Camera discovery and synchronization emit the shared startup timing records on
both backends.

`VaProgramSink` observes glimagesink's draw callback and fences the GL thread
from the processing owner before announcing `ready`. Submitted buffers and
base-sink render counters alone do not establish that a window frame was drawn.
An activation watermark excludes queued old frames from readiness; seeking
resets that watermark with the output timeline. Disabling fences earlier draws
and draws black on subsequent exposes. Audio mute remains independently
controlled. The CLI selects EGL before creating GStreamer threads because GLX
cannot negotiate the P010 DMA-BUF path. For a launch that names a window, the
desktop's or `--render-window-id`, it selects GStreamer's X11 window system as
well (`GST_GL_WINDOW=x11`): the window is an X11 window named by its ID. In a
Wayland session, with the variable unset, GStreamer's GL opened the Wayland
display on rocky and took that ID for a Wayland surface, which crashed the run.
Such a launch takes the variable unset, empty or `x11`, and refuses another
value. A preview with a window of its own keeps GStreamer's choice. The
desktop asks Qt which platform it chose, once its application object exists.
Where that is `xcb`, which the desktop asks for itself when `QT_QPA_PLATFORM`
is empty and `DISPLAY` is set, it sets the variable to `x11` for itself and
for the CLI it starts, since its camera tabs' player draws into its windows
the same way. It replaces another value there and says so on stderr. On any
other Qt platform it leaves the variable alone. No video is mapped or read
back.

`NativePreviewSurface` clears native sink children as well as its own surface
on resize/remap. This includes glimagesink's child window while its process is
SIGSTOP-paused. Ordinary Qt updates preserve the frame; no geometry handler
pumps posted events. The X11 test includes an idle renderer child and verifies
both black clearing and preservation during ordinary updates.

Opt-in desktop qualification uses the actual UI and CLI on an AMD-accelerated
X11 display. Use a private copy of a calibrated game because normal desktop
controls save next-run choices. With `HM_GAME_DIR` selecting that private root,
run the matching `hstream_ui_test` binary with `HSTREAM_UI_E2E_GAME_ID=GAME` and
`HSTREAM_UI_E2E_AMD_PROGRAM=1`, through the private runtime launchers above.
The check exercises Play, Player boxes on/off, Render off/on, an unavailable tab and return to
Program, and requires native readiness plus nonempty track observations.
This does not qualify other tabs, optional live controls, archive jobs or
physical monitor/speaker output. The first model compilation can take longer
than cached startup; a private virtual X11 display and null ALSA device are
sufficient for protocol qualification on a host whose software GL takes the
preview's DMA-BUF pictures. rocky's does, with GStreamer 1.28.2 and Mesa 26.0.
On ripper, with GStreamer 1.24.2 and Mesa 25.2, the preview's own pipeline ends
as `not-negotiated` on such a display, and the check gets no picture. A
headless compositor that renders on the card gives it one there: sway on its
headless backend, with the GLES2 renderer on the AMD render node and Xwayland
forced, whose X11 display the check is then given. The
check plays to ALSA's `default` device. Where PipeWire is installed, its
`alsa.conf.d` file makes itself `default` after anything an `ALSA_CONFIG_PATH`
file that includes the system configuration says, and the check then needs a
logged-in session with an output: without one it ends at `Unable to set hw
params for playback`. A file that holds only `pcm.!default { type null }` and
`ctl.!default { type null }` worked on rocky for this check, which reads the
runner's records and compares no pictures;
[Program audio on AMD](#program-audio-on-amd) says what a paced preview draws
on a device without a clock. On ripper the unrestricted
null device stalls in GStreamer 1.24's DSD rate probe, including with a single
`audiotestsrc` buffer. The telemetry-only check uses a PCM-only ALSA null
device when `ALSA_CONFIG_PATH` is unset. An explicit audio configuration
takes precedence.

The same check runs against the shared graph.
`HSTREAM_AMD_PROGRAM_RUNNER=streaming` in the desktop's environment reaches
the CLI the desktop starts, which then runs the shared graph for that Play
([how](#asking-the-standard-cli-for-the-shared-graph)). The check reads the
same variable and expects what that runner answers. The Play and Rink layers
are applied live, and the Rink layer loads the saved mask. The Stitched tab
and the first camera's tab each present a native frame, where the default
runner answers `unavailable`. The track observations are taken from the run's
completion record, because the shared graph's frame record carries no count.
Without the variable the check is the default runner's, as above. That holds
for a game saved without a rotation whose scoreboard corners are saved or
switched off: the check reads the variable alone, and the standard CLI gives
the launches of a rotated game, and of one whose corners nobody has chosen, to
the shared graph, whose answers the check would then take for the default
runner's (by the code; not run).

On December 22 the check passed with the variable and without it on the
RX 9060 XT, on the headless compositor above, and on the Radeon 780M, on a
virtual display, each with five selections of outputs: the preview and its
controls alone, both archives, the database alone, the database with both
archives, and the database with Render off. The three selections with the
database run the shared graph either way, so without the variable the default
runner played the first two and the shared graph the other three. A
selection is answered `ready` by a picture newer than it, drawn after the
pictures the runner already held. On the virtual display, where software GL
draws about two pictures a second for either runner, Render on was answered
after 6.3 s and eleven frame records by the default runner, and after 10.5 s
and nineteen by the shared graph, which holds more pairs; on the RX 9060 XT's
accelerated display the shared graph answered in 0.24 to 0.37 s and the
default runner in 0.07 to 0.12 s. The check waits 30 s for the shared graph's
answer, which is the desktop's own wait before it asks again, and 10 s for the
default runner's.

The native NVIDIA CLI's typed `set-tone-controls` transaction and
`query-tone-controls` capability/readback are not implemented
by `ProgramRuntimeControl` on AMD. Shared tone IDs/ranges/scaling are available
in `ToneControls`, but AMD must add the same stage/topology fencing, correlated
completion and rollback/replay tests before an outer client enables that
capability. The existing desktop wire and AMD startup tone settings are unchanged.

On the RX 9060 XT, the real desktop check processed frames with detected tracks,
acknowledged Render off/on, and restored Program at generation 5 after visiting
the unavailable Stitched tab. A separate 120-frame native-window run covered
stale/unmapped selections, seeking and SIGSTOP-paused resize. Its stopped GL
child retained 10,000 nonblack sampled pixels after a parent-only clear; the
new clear reduced that bounded diagnostic sample to zero. Pixel sampling was
only in the external test driver. The ordinary desktop/CLI path has no readback.

### Program preview player boxes

The desktop Player boxes switch now applies live on AMD. Initial selection uses
the existing `HSTREAM_UI_PREVIEW_OVERLAYS=players` launch contract. Runtime
`@set-preview-overlays GENERATION PLAYERS PLAY RINK` uses the shared strict
parser and generation state; successful requests receive `status=applied`.
Unsupported Play/Rink layers and stale requests receive `status=failed` and
leave the previous selection intact. These two diagnostic layers remain pending
in the default runner, as does its preview's rink mini-map; the shared graph
draws all three, except in a launch that plays there for the scoreboard's
selector alone. Team affiliation remains unavailable in either AMD
preview, so the mini-map's navy Home and orange Away markers are drawn by the
NVIDIA preview alone.

`ProgramPreviewBoxes` retains bounded CPU metadata and shared track-color leases,
then maps player boxes through the same source/crop/rotation geometry as the
video. Only currently observed players draw; seek clears old tracks and leases.
The processor uses its sparse GPU overlay compositor on the preview's owned P010
output after crop/tone. The panorama and each archive render remain independent.
Output matrix and range are explicit, including full-range video; existing
NVIDIA compositor callers retain BT.709 limited-range encoding. No frame mapping,
readback, extra full-frame image or additional stream wait is introduced. GPU
uploads contain only bounded drawing commands. All-off rendering allocates no
overlay GPU resources; capacity failures suppress and report the diagnostic layer.

### Graceful Program Stop

The desktop's SIGINT and explicit stdin `q`/`@quit` stop at a complete audio/video
frame boundary, resume paused output clocks, and drain every sink through EOS.
A file is named only after that drain and its AAC edit succeed, so a deliberate
Stop retains the completed clip. A queued quit before the first frame produces
no file. SIGTERM, parent death, paused stdin EOF and processing/output failures
still abort and discard the uncommitted output. A later SIGINT cannot downgrade a
SIGTERM cancellation. Decoder/output waits retain their configured bounds.

The opt-in `//src/apps/hstream-cli:amd_program_lifecycle_test` runs thirty real-camera
cases by default, including a queued seek to EOS before the first frame, one-frame encode,
normal/paused Stop, conflicting signals and stdin loss. Set
`HSTREAM_AMD_TEST_GAME_ID` and `HSTREAM_AMD_TEST_START_SECONDS` to a saved calibrated
game with audio and at least two seconds remaining, supply `HM_CONFIG_ROOT` and
`HM_GAME_DIR`, and launch Bazel through the private runtimes above. The test
requires ffprobe/ffmpeg to inspect and fully decode the temporary output clips;
those offline checks are the only video readback in the test.

### Managed Program archives

This section describes the default runner's archives: those of a launch that
records no telemetry, is not rotated, needs no scoreboard selector and is not
asked for the shared graph. A launch on the shared graph, which a desktop Play
with **DriveGPT database** checked is, takes every Program archive from the
cropper's one picture instead and fits the 4K and mobile copies with each
copy's own filter
([Opt-in streaming Program archive CLI](#opt-in-streaming-program-archive-cli)).

The desktop can save Program, 4K Program and the mobile Program copy together
with native preview. Each
branch has a bounded VA pool and renders the same processed panorama directly
into its output size; detection/tracking runs once per pair. Scoreboard plans
are prepared separately for each output, and preview diagnostic boxes never
enter an archive. Native sink IDs, output names and bitrate overrides follow
configuration layer precedence. The 4K branch preserves Program aspect without
upscaling; native per-sink Program scaling must preserve the same aspect.

Automatic bitrate uses the highest video-track bitrate among the saved camera
chapters and scales its per-pixel density to each archive size, using the shared
integer bitrate helper. Metadata comes from the native MP4 header reader without
opening a decoder or subprocess. Explicit native/canonical/AMD bitrates retain
precedence; missing source bitrate retains the configured fallback and reports
that choice. The default runner's archive path supports hardware Main10 HEVC in
MP4, and H.264 for the mobile copy, and
fits 4K by choosing the output size and rendering the crop straight into it;
there is no separate resample. Incompatible explicit codec, profile,
container and scaling settings fail before GPU preparation. Duplicate output
paths and sink IDs also fail preflight.

The default runner validates `video_out.program_4k_interpolation` and the
mobile interpolation setting at startup, then reports the unused methods
because it draws the crop directly at the output size. The NVIDIA sink renders Program at its
full size and resizes to UHD with a separate `nvvideoconvert`, which is what
that filter selects. `runtime.amd.output` defaults to 3840x2160, so
`ProgramGpu.cu` takes the whole reduction in the crop itself - in the main
`ENCODE_FILE` archive, not only the 4K branch, which at those defaults scales
by `min(1.0, 3840/3840, 2160/2160)` and is a 1:1 passthrough.

A steep enough crop is area averaged. A single bilinear tap is a tent two
source pixels wide whatever the scale, so a cropped rect of up to 7466x4200
panorama pixels rendered into UHD - or the whole canvas under `no-crop` -
left most of the output pixel's footprint to a tap too narrow to reach it,
and aliased. Source pixels are dropped outright only past 2x. `RenderProgram`
and `RenderProgramYuv` derive per-axis tap counts from the crop-to-output
ratio and average that many samples spread across the output pixel, which
covers the footprint the pixel actually spans. Rotation changes each
sub-step's direction but not its length, so an evenly spaced grid in output
space stays evenly spaced across the rotated source parallelogram. Only taps
landing inside the source are counted: folding the out-of-bounds ones in as
transparent black would darken any pixel whose footprint reaches the edge.
Row 0 does whenever the crop box's top is 0 against a `source_rect` starting
at the image top, which `FrameGeometry.cpp` produces for every `no-crop`
frame and for every frame before the first detection; the left column joins
it when the camera pans to the canvas edge. A pixel with no tap inside still returns
transparent black. Shadow lift and exposure run once on the averaged pixel,
because the lift curve is concave and grading taps before averaging them is
not the same as grading the average.

Averaging starts at a 1.75x reduction, not just above 1:1. A bilinear tap is
a tent two source pixels wide, equivalent to a box of sqrt(2); N taps spread
over (N-1)/N of the output pixel give sqrt(2 + R^2 (N^2-1)/N^2) against an
ideal R. Matching equivalent widths is a sharpness criterion, and on it the
two filters' error crosses at 16*sqrt(2)/13 = 1.741, rounded up to the 1.75
floor. Below there the single tap is the closer approximation, so averaging
would make a mild reduction softer rather than sharper. Judged on RMS error
against the ideal footprint instead, averaging would win everywhere; this
picks sharpness. The count is per axis, so a crop may magnify in x
and average in y.

This is not an AMD-only change - the kernel is shared, and NVIDIA's crop
minifies too, though less of it reaches the threshold. The playcropper output
is capped at 7680x4320 (`kMaxPlayCropperOutputWidth` in `configurator.cpp`,
applied there for a known canvas and through `runtime-output-max-width` on
the one-pass path) while the crop rect is not. A cropped Program on the
14259x4893 and 14406x4694 canvases in `docs/native-canvas-memory.md` reduces
only 1.13x and 1.09x, under the threshold, and is byte-identical to before. `no-crop`
on those two takes the whole canvas against the capped output, 1.86x and
1.88x, and is averaged. Camera Experiments previews 1280x720 from the
replayed camera's own follower box, so its reduction tracks the recorded zoom
and crosses the threshold at a box about 1260 px tall.

Three things still alias. Reductions beyond 4x are capped; the sub-samples
are uniform point taps rather than coverage-weighted, so this approximates a
box filter rather than implementing one; and the scoreboard's own homography
warp is untouched and still a single bilinear tap, so it aliases whenever the
operator's source quad is larger than the overlay rect.

The default AMD runner still logs that the requested filter went unused
rather than failing every AMD archive on the shared baseline's `algo2`.

Averaging costs 1.9x to 2.3x the single tap where it applies and nothing
where it does not. Measured per frame with the same geometry either way, 40
frames after warmup. RX 9060 XT, 7466x4200 crop to UHD NV12 through
`RenderProgramYuv`: 0.519 -> 1.18 ms. RTX 5090, same geometry 0.104 -> 0.205
ms; `no-crop` 14259x4893 to its capped 7680x2634 RGBA output through
`RenderProgram` 0.230 -> 0.434 ms; and the cropped 8699x4893 to 7680x4320
case, which sits under the threshold, 0.326 -> 0.326 ms. The pipeline caps
that last output at 7678 rather than 7680; the measurement used the round
number and the ratio is the same to four digits.

The tap count is a step function of a continuously varying crop, with no
hysteresis, so a camera zooming across the threshold changes the filter width
within one frame. Camera Experiments sweeps it routinely; AMD Program reaches
it only across the widest part of the zoom range, and the NVIDIA archives sit
on one side of it for a whole run.

A desktop run already supplies `HSTREAM_JOB_MANIFEST`; default output names
resolve inside that private workspace. After every output reaches EOS and AAC
editing completes, the CLI names each file without replacement, registers its
exact open descriptor identity, and marks the manifest encoded. The existing
desktop publisher or `hstream-finalize` remuxes to faststart MP4, publishes the
versioned game-local files and origin sidecars, then removes owned working files.
Failure marks the manifest failed and prevents final publication. A managed
telemetry-only Play requires the database and permits a preview without a
video archive. A run that requested both video and telemetry must supply both
before the finalizer can publish it.

Without a manifest, ordinary archive names use the configured output-root/game
directory. Explicit Program paths retain their requested location. No output
name is overwritten. Program/4K simultaneous output and the desktop Stop path
can be qualified with `HSTREAM_UI_E2E_AMD_ARCHIVES=1` alongside the existing
`HSTREAM_UI_E2E_AMD_PROGRAM=1` desktop test. Exported `--encode-job` launch remains
unimplemented in this launcher; the native finalizer can already supervise this CLI
directly, and [the one application runs the exported
job](#an-exported-job-in-the-one-application).

Qualification processed 120 pairs into simultaneous 4096×2304 and 3840×2160
Main10 HEVC/AAC archives. Both fully decode, start at zero, last 2.002 seconds
and retain the 60-second recording offset in their sidecars. A desktop Stop
published both 13-frame clips and cleaned its run directory. The existing
faststart remux uses a millisecond movie/edit clock: those short outputs report
0.216883-second video and 0.217000-second audio. SIGTERM during dual encoding
records a failed manifest with no registered outputs or named MP4s.

## Componentized Program graph

The ROCm CLI now uses the statically registered `hstreamamdprogram` plugin:

```text
paired VA samples → appsrc
  → hmamdstitch → hmamdinfer → hmrinkfilter → hmobjecttrack → hmcameratrack
  → appsink (completed panorama and observations)

completed panorama + exclusive output → appsrc → hmamdcrop → appsink
  → existing VA encoder or GL preview graph
```

These are separate GStreamer elements with pads, bus errors, state transitions
and read-only `processed-frames` properties. Each owns its processing object;
they do not dispatch into a shared monolithic processor. `AmdVideoStages` splits
stitching, detection and rendering; `ProgramRinkFilter`, `NativeTracker` and
`ProgramCamera` own the three metadata stages. The qualifier's older
`AmdProgramProcessor` interface remains as a facade over these libraries.

The application supplies resolved configuration through `CreateElement`; a
factory without configuration refuses READY → PAUSED. The plugin is embedded
in the CLI, not installed as a separately discoverable gst-launch module.
`GST_DEBUG_DUMP_DOT_DIR` captures both actual graphs with element names and caps.
The desktop Pipeline tab is not connected to these two graphs, which are the
default runner's. The shared graph answers its requests through
`program/PipelineInspector`. No desktop starts `hstream-cli-streaming` for
playback: `--backend-runner` can name it, but it refuses the application YAML
the desktop always passes. A desktop Play reaches the shared graph through the
standard CLI instead
([Asking the standard CLI for the shared graph](#asking-the-standard-cli-for-the-shared-graph)).

Internal `application/x-hstream-amd-frame` envelopes carry typed `GstMeta` with
retained input samples, an owned immutable GPU panorama and compact observations.
Header copies clone metadata and retain the panorama; render envelopes with an
exclusive destination cannot be copied. Each stage validates its input phase.
Panorama allocations are reused only after every downstream owner releases
them, with the existing `runtime.amd.output_pool_frames` as their allocation
ceiling. The Program graph requires at least two pool frames, including with a
FAKE sink: completion appsinks retain the previous frame until its replacement
arrives. A value below two fails configuration admission before GPU startup;
the configured bound is never silently increased. The baseline remains eight.
Allocation is lazy. GPU reads/writes complete at the stage boundary;
no frame is mapped to system memory. Cropped output advertises linear DMA-BUF
caps. If appsink still holds its completed buffer, the encoder handoff creates
only a writable header, refs the exact existing memories, and pins the original
pool buffer with parent-buffer metadata until the encoder releases it.

The integration still admits one complete stereo pair at a time and renders
outputs sequentially. Source pairing, audio, runtime commands and publication
remain application-owned. The new boundaries permit further scheduling work;
this change does not yet enable multiple frames in flight or promise a speedup.
Seeks pass the default runner's two graphs through READY, clearing queued
envelopes and resetting tracker/camera histories while retaining compiled
inference and stitching state.
Failures retire the graph; cancellation tears it down before borrowed work can
outlive its owners. Driver calls retain their existing interruption limitations.

The tracker remains the tested motion/overlap implementation using HockeyMON's
ByteTrack Kalman filter, high/low-score association and bounded retained tracks.
It is not NvDCF appearance tracking or HockeyMON's complete Torch-based ByteTrack
wrapper. `hmobjecttrack` now provides an independent replacement boundary.

Qualification on `ripper` (RX 9060 XT) completed the same 120 raw stereo pairs
with all per-frame detection/tracking counts matching the previous runner:
2,719 track observations, zero-based HEVC/AAC, 120 frames and 2.002 seconds.
The single 4K archive run reported 16.3 processing FPS and 18.67 seconds total
including preparation; simultaneous 4096×2304 Program and 3840×2160 archives
reported 13.1 processing FPS. Both outputs fully decode. These are short-run
measurements, not sustained full-game benchmarks or a claimed speedup.

All ten real-camera Stop/abort lifecycle cases the harness then had passed. Native X11 qualification
passes preview visibility/generation changes, pause/SIGSTOP/resume, paused
resize and local seek. The extended `hip_program_fixture --verify-reset` also
checks invalid-output admission, repeated renders, reset/ID behavior, distinct
allocations for retained panoramas, exhaustion at the explicit bound, and frame
lifetime after producer destruction. It reads back eight bytes per lifetime
check solely in the hardware verifier. CPU component tests cover ordered stage
execution, shared-header isolation, parent-pool lifetime without memory copying,
state reset, EOS, unconfigured startup and exception/error propagation. The
full local NVIDIA x86 build and V100 crop/overlay tests pass. Meshy's full
NVIDIA x86 build and component/tracking tests also pass with GStreamer 1.28
and FFmpeg 8. Pool-boundary qualification rejects one frame before GPU setup
and processes 12 frames with the minimum two-frame pool in both FAKE and HEVC
archive modes; the archive fully decodes. Settings regressions cover zero,
one and two frames on native and HIP builds. ARM64/Jetson validation was not
run for that change, for the missing host/sysroot and an unreachable `stubby`.

### Editable desktop defaults

The shared desktop Defaults selector saves `~/.config/hstream-ui/defaults.yaml`.
AMD `LoadProgramLaunchConfig` consumes it through the same per-user loader as
NVIDIA, below game overrides. Reset to Baseline stages the bundled controls and
Save Preset clears the overlay. This changes configuration only; GPU frame
ownership and preview transfers are unchanged. `launch_config_test` covers
inheritance, game precedence, empty defaults, and invalid-file rejection.

### Rink minimap in encoded output

`hmrinkmap` now shares the NVIDIA minimap's backend-neutral projection/smoothing
and the portable GPU compositor. `output.rink-map` has identical YAML settings
on both backends, including baseline/Defaults/game precedence and the desktop
output controls. AMD attaches the frame's tracked stitched coordinates before
`hmamdcrop` hands its exclusive P010 VA surface to this element; the overlay
runs before the completion sink can retain that frame. The existing output pool
bounds memory. HIP import/completion fences the VA encoder without pixel readback.
Preview and discard outputs remain clean.

The shared graph draws the same map without that element, because
its outputs are converted in bridges and nothing can stand between a bridge's
conversion and its sink. `VaArchiveRinkMap` draws on the VA surface the
conversion just wrote, after the stitched archive's watermark and before the
one wait on the stream. Each archive has its own drawer, so each is drawn at
the size it is encoded at: P010 for the HEVC archives and NV12 for the mobile
copy. The players come from the frame: the runner sets the play tracker's
players bit, the play tracker freezes them in the panorama's coordinates, and
`draw_display:rink_mini_map`, the reader the NVIDIA element uses, builds for
both backends. A map that does not fit a frame's calibration is not drawn, and
the bridge prints `HSTREAM_OUTPUT_RINK_MAP status=unavailable` with the reason.
It prints the record again when the reason changes, and when the same reason
comes back after a frame the map fitted. The stitched archive is taken before
tracking, so its map has the outline and no players.

The existing AMD team/jersey inference and RTSP/WebRTC output gaps remain;
tracked-player map dots are available for AMD file encoding. The portable map
accepts team/jersey results when supplied; it never invents missing labels.
The default AMD runner's preview still has no minimap; the shared graph's
Program and Stitched previews draw it, except in a launch that plays there for
the scoreboard's selector alone.

`//src/gst-plugins/gst-rink-map:rink_map_gpu_test` validates 720p/4K P010 output
on both backends, including real GPU pixel changes, timing, stale-map suppression
and EOS. `rink_map_test` covers shared configuration layering and immutable
metadata; `defaults_preset_test` covers UI save/inheritance/reset.

Qt and both CLI backends now resolve initial Player boxes / Play tracking /
Rink mask selections from required `preview_overlays` baseline settings. An
explicit `HSTREAM_UI_PREVIEW_OVERLAYS` launch selection replaces those values.
The default AMD runner's preview still supports only Player boxes: Play/Rink
settings fail explicitly. The shared graph draws Play and Rink
too, except in a launch that plays there for the scoreboard's selector alone.
The fenced selectable-browser overlay protocol, mask and
next-Play mini-map consumer belong to the NVIDIA WebPreviewSession; no AMD browser-target or
EGL/HIP interoperability qualification is implied.

`PlayTrackerOverlay`, which builds the Play tracking marks, and the six live
breakaway detection fields of the tracker's runtime tuning are in the shared
play tracker and build for ROCm; their tests pass on `rocky`. The default AMD
runner shows no Play layer and sends no tracker runtime tuning, so there the
breakaway settings are read at startup like the other tracker settings. The
shared graph draws the Play layer on its Program and Stitched
previews, except in a launch that plays there for the scoreboard's selector
alone, and takes `dsplaytracker0 runtime-tuning-config-file` with the rest
of the allowlist. The follower scale setter, parser, accumulation and checkpoint
support are shared too; the live-command gap applies to this control on the
default runner, which the table under "Application work still required" above
has in its desktop row. The Camera Experiments gap is not a runner's: that
dialog's targets are `nvidia-only`, so the ROCm desktop build has no such
dialog whichever CLI it launches.

AMD calibration and saved Program playback accept signed end-relative references. The shared sampler handles circular still extraction, and the CLI selects the timed mask against the synchronized recording.
The shared CPU extraction, signed-reference planning, Defaults and experiment-store regressions pass on `ripper`.
The full `hstream-web-job` executable still depends on `@local_cuda//:cuda`, so its native experiment-create regression is qualified on NVIDIA only.

The shared watermark command validator accepts source-coordinate glyph heights on
large stitched canvases (including 21636×11479 scaled to 1280×680). The bounded
render workload remains unchanged. Wrapped player-scan planning and exact still
replay are shared, and the AMD CLI calibrates a fresh game and runs the scan
since. NVIDIA FakeSink lateness uses the required signed 64-bit property type.

BF16 detector startup preparation is currently NVIDIA-only (TensorRT 9/10 on
Ampere or newer). AMD Program retains its explicit FP32/FP16 selection and
MIGraphX cache path; BF16/INT8 remain unsupported there and fail explicitly,
without substituting another precision. `detector_settings_test` covers that
boundary. Automatic AMD BF16 preparation remains an existing port gap.

### Independent camera-tab playback

The idle desktop camera transport shares its timeline, ownership, pause/seek and
teardown code across NVIDIA and AMD. Its AMD branch connects `vah264dec` /
`vah265dec` DMABuf output directly to `glimagesink`; it never negotiates
system-memory video or sends VA surfaces through the NVIDIA renderer. This
source-only player does not add AMD Program source taps, calibration or WebRTC.
The player retains one GPU sample for paused redraw after a tab return or resize;
AMD uses `GstVideoOverlay` expose and NVIDIA reuses its retained GPU buffer.
Unchanged polling never remaps either native target. Container timing and
MP4/Matroska/AVI demux selection are shared between the two backends.

`source_camera_playback_test` supports both builds with two synthetic chapter
playlists. The AMD player library builds with `--config=rocm`; NVIDIA playback,
audio and paused source-frame presentation are verified locally. AMD hardware
qualification remains pending: `ripper` was unreachable over SSH during this
change. DMABuf/EGL import, paused seeks and full decoder retirement must pass
there before claiming AMD runtime parity. The Qt targets retain their existing
Jetson incompatibility.

The NVIDIA HEVC camera seek workaround restarts NVDEC between identical flushing
seeks to discard stale 8K HEVC surface regions. VA decoding keeps its existing
seek implementation. `source_camera_seek_pixels_test` exercises the shared
player and compares full displayed frames against software decoding, including
the rightmost strips, repeated seeks and chapter replacement. At that change
the AMD branch passed a local compile check and `ripper` was unreachable; the
next paragraph has the RX 9060 XT's later comparison of the VA camera player
with software decoding.

Each VA frame carries its chapter’s display matrix into the first HIP color
conversion. This kernel rotates the image and applies the optional horizontal
and vertical corrections as it writes the stitcher input.
On the Radeon RX 9060 XT in `ripper`, the seven-format conversion test covers
both axes, separately and together. With `GST_GL_PLATFORM=egl`, the standalone
VA camera player also matches a software-decoded asymmetric H.264 frame after
seek, chapter replacement, and paused changes through all four orientations.
Fresh calibration runs on AMD since, and the shared graph shows each camera's
channel; the default runner has no source channel.

Calibration reference defaults use the shared Qt controls on both backends: zero
inherits Playback start, while nonzero references retain their sign. The shared
CPU reference sampler wraps end-relative samples to the frozen Playback start.
The AMD alignment graph passes the resolved reference and Playback start to the shared stitcher.

The calibration's map renderer, `stitching.canvas_renderer` (**Map renderer** on
the Stitched Alignment tab), is the same shared Qt control and configuration key
on both backends. The ROCm desktop shows it, saves it and sends it with its other
options. Both AMD runners resolve the canonical key and
`pipeline.hmstitcher.canvas-renderer` by configuration layer and pass the
selected renderer to the calibration stitcher. Saved playback opens the maps
produced by that renderer.

`create_control_points` is shared, and so is what it does with calibration
stills on both backends: it reads the frames' metadata ahead of the stills,
from a GoPro chapter itself and with ExifTool from any other, tags only the
stills of a pair a solve attempt is given, with their stand-ins where the
solve matched from memory, or that a plan or inspection keeps, passes ExifTool
`-fast`, and decodes stills that are files ahead of the matcher.
`calibration_stills_test`, `calibration_frame_exif_test` and
`gopro_frame_metadata_test` pass under `--config=rocm` on `rocky`. The AMD calibration graph feeds the shared stitcher from its stereo VA/HIP source.

Canonical control configuration now resolves `video_out.tone` and `playback`
instead of independent AMD tone/start/pacing defaults. Legacy AMD keys normalize
within their original layer, and the shared camera mapper consumes
`rink.camera.motion_overrides` without a UI-generated file. This does not add
any live-control capability or close the outstanding backend workflow gaps above.
See [canonical-runtime-controls.md](canonical-runtime-controls.md).

Validation for this consolidation: the shared runtime-control, camera-mapping,
Program output and GPU tests passed on `ripper` with ROCm. The full AMD CLI/UI
build stopped then in the `VaDetectorImage.cpp` toolchain include chain
(`/usr/include/c++/12/cstdlib` could not find `stdlib.h`); the CLI and the
desktop build and run on that host since.

Ownership Request stop and explicit force release use the abort path, never graceful partial publication. Completion checks durable ownership again before standalone file links and managed completion. AMD in-progress video uses a temporary inode; ordinary abort closes and discards it. A fatal exit on the named fallback can leave a hidden temporary and its quarantine directory for manual cleanup. Named working files and logs remain subject to the shared retention rules in `ownership-recovery.md`.


### Manual ice mask review

AMD Program can review its existing saved calibration when **Edit rink mask
after detection** is enabled. It displays the saved stitched still, uses the
same Paint and Erase brushes and mask publication as the NVIDIA calibrator, and loads the
accepted full-resolution mask for player filtering. A game without a saved
alignment, or without a valid mask for the current output geometry, calibrates
first, and that calibration reviews the mask it makes.

The AMD lifecycle test accepts `review_sigint review_sigterm` as case
arguments. Use a disposable game with an unreviewed saved mask. Each case
waits for the editor's ready record, sends the signal, and checks that the
original mask survives while the review directory and game owner are released.

### Rink map editor's mask run

**Rink map and goals…** proposes board lines from the game's saved ice mask.
When that mask is missing, or does not fit the saved calibration, **Use rink
mask** has the build's own CLI make one. In a ROCm desktop that is the AMD
CLI, with the command line the NVIDIA desktop gives its runner:

```sh
hstream-cli -g <game> -c configs/ds_hockey_app_config.yaml \
  --enable-sources=URI-MULTIPLE --enable-sinks=FAKE \
  --stitching-calibration-only --stitching-calibration-with-ice-mask --time-limit=1
```

The run resumes the completed alignment under its saved owner, makes the mask
at the configured time, publishes it and plays one second of the panorama
into the `FAKE` sink. It claims the game for itself, as any standalone run
does, and removes none of the alignment. The editor shows each
`HSTREAM_CALIBRATION ... message=` record as progress. From the AMD runner an
operator sees "Looking for the ice surface in the stitched panorama", "Ice
surface calibration is ready", "Starting playback" and "Playback restarted".
The runner also reports "Stitching calibration complete", which "Starting
playback" replaces at once. The NVIDIA runner says "Preparing mask at
recording time ..." first and words its last records differently. When the
run has ended, the editor opens the published mask again and checks its
generation and dimensions before it uses it; a run that ends well is not
taken as proof of a mask.

On a private copy of a two-camera recording with a completed, leveled NONA
calibration, the editor prepared a missing mask and a stale one on the Radeon
780M (29 s for each check) and on the RX 9060 XT (40 s and 38 s) and added the
far-board line and the near-board arc. Pressed when the progress said "Looking
for the ice surface", **Stop** ended the run in 1.9 s and 2.1 s and left no
owner and no mask, and the next **Use rink mask** prepared the mask.
Through the desktop window (`HSTREAM_UI_E2E_RINK_MAP_MASK`) two of these ran
on each GPU, a missing mask and a Stop: the suggestions were added, and the
stopped run left no owner.

**Stop** asks the run to end and waits for it. The run has claimed the game,
and only a run that ends by itself gives the game back: one that is killed
leaves `_hockeymon/game-operation.yaml` naming a dead process, and the game
then needs **Review ownership**. The editor used to kill the run half a
second after asking. The AMD CLI ends a cancellation by itself, but needs
longer than that from the mask stage on: 2.8 s on the Radeon 780M and 2.1 s
on the RX 9060 XT while the rink model's session is being made, and 0.6 s
and 0.9 s at two later points on the RX 9060 XT. The editor now
gives a stopped run `workflow.shutdown_timeout_seconds` from the baseline,
through the second `hm::run_command` in `common/Process.h`, which takes the
time between SIGTERM and SIGKILL; every other caller keeps half a second.
The AMD CLI gives its own helpers that same time before it gives up its
claim, so a run that needed all of it would be killed as it finished. A mask
run starts no helper that lives that long.

What a stopped or failed run leaves: the alignment, its owner and
`status: complete` as they were, no mask, and no claim. The record's
`rink_mask_status` keeps the value it had, where the NVIDIA configurator has
already written `pending`; the next run on either backend checks the mask
file itself and makes the mask.

A run that fails ends as a failure: the editor shows what the runner said
and keeps the marks, and the game has no owner. Before this change a failure
in the mask pass, such as a rink model that is named and absent, hung the CLI
on the RX 9060 XT host (GStreamer 1.24.2): it reported the failure, then
never finished stopping its graph and did not answer a stop. The videoprep
element kept every input its algorithm turned down after the failure. A batch
holds one buffer from each camera converter's pool, those pools hold
`runtime.amd.reader_queue_frames` buffers (two), and with two batches kept
both camera threads waited for a pool buffer while the source bin was being
stopped. `gst_videoprep_submit_input_buffer` now releases an input that is
turned down, as `GstBaseTransform` expects of the function it hands the buffer
to. NVIDIA builds compile the same line. `videoprep_element_test` fails its
algorithm, hands the element one more input and requires its release.
With the release the failing run ends with an error on the RX 9060 XT host,
as it does on the Radeon 780M host (GStreamer 1.28.2, where it also ended
before); the editor reports it, and the next **Use rink mask** prepares the
mask.

Limits. The checks used one recording, on the shared NFS home, and the
desktop window ran under Xvfb. After a Stop the editor says "Stopped.
Previous marks are retained." whether the run ended by itself or had to be
killed, so a run that outlived its time leaves the game owned without the
editor saying so; none did here. On NVIDIA every stopped run is of that kind:
see [Seen along the way](gpu-backend-parity-design.md#seen-along-the-way).

`rink_map_dialog_test` holds the editor's side on every build: the command
line, that the AMD option parser reads it as this run, the runner's directory
and environment, the progress, a stopped run that needs a second and a half,
that the time it gets is the baseline's and that a baseline without one
starts no run, a failing run, and a run that publishes nothing. Its
`--prepare-mask` mode runs the real thing on a private copy, and
`HSTREAM_UI_E2E_RINK_MAP_MASK=1` does so through the desktop window; see
[the rink map's checks](rink-map.md#checks) and
[the desktop's](hstream-ui-e2e-testing.md#rink-map-editors-mask-assistance).

### Independent scoreboard recording

The optional scoreboard-only camera uses the shared bounded `CameraSession`, VA
hardware decode, DMABuf/HIP import and compact GPU crop. Program output samples
that independent image using the same scoreboard placement plan. Recorded seeks
retire its old session; missing frames fail instead of silently reusing an expired
image. The shared VA reader has RTSP tests, but the AMD Program runner still has
its existing recorded-game-only admission. See [scoreboard camera](scoreboard-camera.md)
for offset semantics, tests and performance limits.

Both AMD Program paths can read a calibrated scoreboard while processing its
game. They read the panorama or the same synchronized camera image used for
the inset, once per sample across outputs. The generated board is drawn on
Program preview and archive outputs. See [scoreboard readings](scoreboard-readings.md).

### Opt-in streaming Program archive CLI

Build the separate ROCm binary with
`bazelisk build --config=opt --config=rocm //src/apps/hstream-cli:hstream-cli-streaming`.
For a calibrated stereo game with an approved saved mask, run

```sh
bazel-bin/src/apps/hstream-cli/hstream-cli-streaming -g GAME \
  --enable-sources=URI-MULTIPLE \
  --enable-sinks=ENCODE_FILE,ENCODE_PROGRAM_4K_FILE,ENCODE_PROGRAM_MOBILE_FILE \
  --start-time=60 -t=1 \
  --options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml
```

The recording passes through the lossless stereo mux, Hugin stitcher, MIGraphX
detector, saved field mask, tracker, Program camera and cropper. The CLI
resolves the normal saved-game camera, audio, crop, tone, geometry and bitrate
settings. Its launch description is `configs/amd_streaming_archive.yaml`. The
ordinary AMD CLI remains the default. The frozen FP16 detector comparison
still misses the documented 99% gate.

The cropper renders Program once, at the Program size. Each selected Program
sink is a branch that borrows that picture and converts it into its own VA
surface. The stitched archive takes the panorama before the cropper. With the
shipped settings:

| Sink | Output |
| --- | --- |
| `ENCODE_FILE` | HEVC Main 10 at the Program size |
| `ENCODE_PROGRAM_4K_FILE` | HEVC Main 10, Program fitted inside 3840x2160 with `video_out.program_4k_interpolation` |
| `ENCODE_PROGRAM_MOBILE_FILE` | H.264, Program fitted inside `video_out.program_mobile` with its `interpolation` |
| `ENCODE_STITCHED_FILE` | HEVC Main 10, the uncropped panorama fitted to what the encoder takes |
| `FAKE` | The same conversion at the Program size, written nowhere |
| `RENDER` | Program in a window, with the recorded track where the run reads one |

The settings resolve as they do for the default runner. A sink's own
`interpolation-method`, and the mobile sink's `max-output-width` and
`max-output-height`, take the place of the canonical keys by the usual layer
rule. `ENCODE_FILE` accepts a size of its own in Program's aspect through
`pipeline.sink2.width` and `height`; that archive has no filter setting, and
its branch then resizes with the nearest pixel.

Any of the sinks can run together. Several Program outputs share the picture
behind a tee and a queue of one buffer for each branch. A queue holds a reference to
the cropper's buffer and no copy of it. The structural file gives the cropper
a pool of one buffer, so its next picture waits until every branch has
converted the last. A larger `pipeline.hmplaycropper.num-output-buffers`
allows more than one picture to be outstanding; a branch that has not taken
its picture still holds the cropper back through its queue. The default AMD
runner validates and logs the archive's filter setting, then renders the crop
again at each archive's size with its own kernel, which is bilinear and
averages a reduction of 1.75x or more. Each archive is rendered from the
panorama crop and not from Program, so that reduction is there whatever
`runtime.amd.output` says, and the archive's configured filter selects nothing
because the kernel is fixed. This opt-in streaming runner is the opposite: it
resizes each branch from Program with that archive's own `interpolation`, so
the key is live here — and with the shipped sizes all 3840x2160 there is no
reduction left for it to make.

Every archive, `FAKE` and the Program preview read the recorded camera audio,
each through a reader of its own. An archive carries it and the Program
preview plays it. `FAKE` reads it and drops it, so a run without
archives meets the audio faults a run with them would. The Stitched and source
previews read none. A game configured
without audio gets video alone. Without `--time-limit` or `--clip-end-time`
the run ends with the recording. A pair counts as completed, and its
`HSTREAM_AMD_FRAME` and progress records are printed, when every output has
accepted it; a Stitched or source preview that is not shown, or has failed,
accepts a pair without converting its picture. The runner checks each finished archive's frame count, codec and
size on its pinned descriptor before committing any of them.

The stitched archive is not a copy of Program. When it is selected the
stitcher gives its ten-bit panorama, BGR10A2, to a tee, as the NVIDIA graph
does. `VaStitchedArchiveBranch` takes it from there: its bridge fits it to a
VA surface, draws the brand mark there and encodes it. The Program path works
in eight-bit RGBA, so behind a queue of one buffer `dsxvideoconvert` makes it
a copy of its own, the place the NVIDIA application's converter has. The copy
has its own metadata, which the Program path changes while the archive branch
reads the panorama's. The runner stops if the tee is given anything but the
ten-bit panorama.

This runner stitches in high bit depth, and the tone controls are the
stitcher's there, as in the NVIDIA configurator: the shadow lift and the
exposure are applied to the panorama once, reach the Program picture and the
stitched archive alike, and the cropper is given none. The detector then sees
the toned panorama, as it does behind the NVIDIA high-bit stitcher. Where the
run reads the scoreboard from its saved corners in the panorama, the runner
gives the stitcher those corners as `scoreboard-ungraded-polygon` and the
stitcher leaves the pixels inside them untoned, as the NVIDIA configurator
arranges for a high-bit run; `scoreboard-readings.md` says why. Stitched
playback gives its stitcher the same entry, as described with that mode.
`scoreboard_cropper_properties_test` holds both entries' text and conditions.
The stitcher also takes that setting while it runs, through its element's
`scoreboard-ungraded-polygon` property. This runner sets it when the operator
saves a selection during the run, at the first picture of a game without
corners or when the desktop asks for one: `ScoreboardSelectionWatch` keeps
the corners the cropper saved, with the output they were chosen on, and the
run's own thread gives them to the stitcher at its next turn, as the NVIDIA
application does. The pairs stitched until then keep their tone, and the
cropper keeps them from its reader: a frame is read only where it says that
the stitcher left the reader's corners untoned. What a
rotation during Play does to the board a run reads, and the order in which
the stitcher is given its rotation and its corners, is in
[The scoreboard's corners and a rotation](#the-scoreboards-corners-and-a-rotation).
A launch that reads the board
and has no corners yet needs the selector for that, with the overlay hidden
too (`ProgramScoreboardUnselected`), so it plays on this graph. Stitched
playback has no cropper and no selection. `@set-property` does not admit the
setting: it is not in `RuntimePropertyAllowlist.h`.
On an RX 9060 XT the board the streaming runner sampled in a Program run of
`blackhawks-e1`, and the board in that game's Stitched playback, had 2.45%
and 2.36% of their values at 250 or more, as the untoned board has on NVIDIA
(2.37%); a toned one has 4.21%. That game has no rotation. Launched at one
degree, with corners chosen on that output, the two boards had 2.36% and
2.30%.

The archive's size is the panorama's shape inside the selected VA HEVC
encoder's bounds, even, and never larger than the panorama: the runner asks
the encoder for those bounds at the start and prints `HSTREAM_AMD_PANORAMA`
with both sizes. Its settings are the sink's own:

- The filename is the sink's `output-file`. A bare name goes into the output
  directory as it is. The NVIDIA application adds `-with-audio` to a bare name
  when the archive has audio; the AMD archives do not.
- The bitrate is `pipeline.sink5.bitrate` when a launch, the user or the game
  sets it. Otherwise it is the cameras' highest bitrate per pixel over the
  archive's own pixels, where Program inherits the highest bitrate. That
  derived rate is held at the highest bitrate the selected VA HEVC encoder
  states, which the runner asks it for; the NVIDIA sink holds its own at the
  integer range. Without camera bitrates it is the structural file's, where
  that has one. The camera bitrate is the video track's, as for the Program
  archives; the NVIDIA application reads the container's through OpenCV, about
  half a percent higher on the reference recording.
- The reduction uses the sink's `interpolation-method`, which the structural
  file sets to `default`. A launch, the user or the game can set another. A
  sink that ends up without one is refused.
- The keyframe interval is the sink's `iframeinterval` when a launch, the
  user or the game sets it, else Program's.
- A size on the sink is refused. `video_out.output_video_path`,
  `video_out.bit_rate` and `runtime.amd.output.bitrate_kbps` name Program's
  file and bitrate and do not supply the stitched archive's.

Selected alone, it still runs the Program path, for the camera and its
telemetry, and drops that picture where it leaves the cropper. The default
AMD runner refuses the sink.

The shared cropper draws the scoreboard into the Program picture, so every
Program output carries it; the stitched archive is the panorama without it. `program/ScoreboardCropperProperties` turns the launch's
resolved settings into the cropper's properties: the saved corners, or the
independent scoreboard camera with its recording, and the placement and
flips. The projected sizes go as configured, pixels or a percentage, and the
cropper resolves them itself as it does for the NVIDIA application. The scale
goes as the number it parsed to. `configs/amd_streaming_archive.yaml` leaves
the cropper's `show-scoreboard` on, as `configs/ds_hockey_app_config.yaml`
does for the shipped runners.

Saved corners are coordinates in one stitched output. This runner produces the
saved calibration's output turned by the launch's post-stitch rotation, refuses
corners saved for another, and stops if a frame carries an output its stitcher
was not given: the launch's, or one a rotation during the run gave it. With the scoreboard camera off, a
game whose scoreboard is drawn or read and was never selected is not refused: the
cropper is given the placement and no corners, and asks for them at its first
picture as it does for the NVIDIA application. A game switched off by the four
zeros keeps the overlay and its placement too, so that corners chosen while it
plays are drawn. [Scoreboard selection on AMD](#scoreboard-selection-on-amd)
has what a run does while the selector is open.

For the recorded scoreboard camera the runner gives the cropper the first
pair's frame number on the synchronized game clock, from which the cropper
finds each picture's game time. It counts that frame as the NVIDIA application
does: the first at or after the requested start. Other scoreboard filters and
sharpening stay refused.

The shared play tracker records its DriveGPT database in this runner.
`program/ProgramTelemetryConfig` decides whether and where, from the play
tracker's private properties and the two switches, as the NVIDIA application's
`configure_job_telemetry` does for those settings.

- A direct run records when it names a directory with
  `pipeline.ds-playtracker.private-properties.telemetry-db-dir`, or its alias
  `telemetry-csv-dir`. It records into that directory as given and does not
  read the switches. `telemetry-game-id` comes from the same place; without
  one the play tracker names the database after the directory. During desktop
  Play without a manifest, unchecking **DriveGPT database** disables a saved
  telemetry directory for that launch.
- A managed run reads `telemetry.enabled`, then
  `hstream_ui.job.capture_telemetry` where the launch or the saved job sets
  it. It records into the directory the private properties name, else its
  working directory, else `<output root>/<game>`. A directory inside the game
  is mapped into the game's `_hockeymon/work`, unless it is already under
  `_hockeymon`. The database always carries the game's name. The finalizer
  publishes it beside the archives with their version.

On the Radeon 780M, desktop Play with only **DriveGPT database** checked
published 15 frames and 168 track observations after Stop. Selecting both
Program archives as well published 16 frames and 180 observations alongside
two decodable HEVC/AAC files. Both databases passed SQLite integrity and
foreign-key checks. On the RX 9060 XT, a headless telemetry-only run
published 16 frames using the shipped hockey-roles detector. Canceling with
SIGTERM left the destination empty.

<a id="desktop-telemetry-only-qualification"></a>

To exercise telemetry-only desktop Play on a private calibrated game, set
`HSTREAM_UI_E2E_AMD_PROGRAM=1`, `HSTREAM_UI_E2E_AMD_TELEMETRY=1` and
`HSTREAM_UI_E2E_GAME_ID` when running `hstream_ui_test`. Leave
`HSTREAM_UI_E2E_AMD_ARCHIVES` unset. The first frame can take longer than
the test's default two minutes while MIGraphX compiles an uncached detector.
For a cold-cache run, set `HSTREAM_UI_E2E_TIMEOUT_MS=360000`. To check the
same database publication with **Render video** unchecked, also set
`HSTREAM_UI_E2E_AMD_NO_PREVIEW=1`. This case waits for processed frames.
The preview case requires a native frame on a compatible X11 display.
With every video archive unchecked, the PCM-only fixture published the
following SQLite counts after Stop. The run with Render off started with an
empty detector cache on each machine. All four databases passed integrity
and foreign-key checks and no MP4 was created.

| GPU | Render video | Frames | Track observations |
| --- | --- | ---: | ---: |
| Radeon 780M | Off | 8 | 84 |
| Radeon 780M | On | 14 | 156 |
| RX 9060 XT | Off | 12 | 132 |
| RX 9060 XT | On | 13 | 144 |

The ROCm CLI then cleaned a private copy of each of these four recordings,
with `--clean` for the two taken with Render off and
`--clean-from-control-points` for the two taken with Render on. Each run
removed the same 14 files: the two project files, six maps, the seam, the
panorama, the rink mask, the stitched snapshot and the two generation records.
Each left the published database byte for byte as it was, and all four
databases passed the same SQLite checks afterwards. All four copies carry a
promoted frame selection, so both commands kept the camera stills. A cleanup
uses no GPU, and all four ran on the Radeon 780M host.

Three things differ from the NVIDIA application. It lets a typed
`pipeline.ds-playtracker.properties.plugin-private-config` replace the private
properties, the telemetry directory with them; this runner refuses that key
wherever it is set. It takes a missing `telemetry.enabled` as on; a managed
run here requires the switch in its effective configuration. And a directory
set to null is unset here. That application takes the null's text as the
directory's name: `null` where its job resolver reads it, for a managed run or
an encode job, and `~` in a direct run.

The database stores the run's configuration, which
`program/ProgramRunConfiguration` builds. It holds the resolved settings, with
the telemetry directory in effect and the name where the run has one. It holds
the four layers the settings came from: the user's and the game's as they
were read, and the launch's with its aliases normalised. It holds the saved
game, the requested start, the time of the first sample, and the three
configuration files the launch read. The application adds `referenced-files`,
the text of the configuration files the settings name. It reads them during
startup, before the mask review, and stores those three as the launch parsed
them. Where the list also holds one of the three under another path and the
same file name, as a tree of links gives it, that entry is taken out: a reader
that looks a configuration up by its file name refuses two. The archive
differs from the NVIDIA application's:

- The first-party reader keeps the structural file's settings under the
  baseline's as one layer, archived as `defaults`. The NVIDIA application
  archives the baseline, and each structural document and settings overlay
  with its path and role as `input-documents`.
- The settings overlay and the options are one layer, `launch`.
- There is no `launch.gpu-override`. The GPU is `resolved.runtime.amd.gpu_id`.
- `resolved` carries `pipeline.hmstitcher.left-frame-offset-ns` and
  `right-frame-offset-ns` because the archive puts them there. The NVIDIA
  configurator derives the same two values, and its lookup of a game's
  recording compares them.
- `launch.first-sample-time-ns` and `launch.configuration-files` are this
  runner's. The samples count their time from the run's first pair, which lies
  up to one frame after `launch.start-time-ns`.

Camera Experiments refuses this archive where it would drive stitching.
`CameraExperimentSource` reads an `input-layers.defaults` map as its mark and
stops, because the precision and tone this runner resolves before
materialization do not mean what the NVIDIA replay path reads them to mean.
That is the refusal a database from this runner meets, and it is on the
original-camera path only. The limit follows the database and not the host, so
an NVIDIA desktop refuses an AMD run's database too and a game recorded here
has no original-camera replay on either backend. `ReplaySession` carries the
same check, but only on the recorded-only path it takes for a frame with no
`replay_frames` row. A database this runner wrote has those rows, because the
shared `vpplaytracker` writes one per sample, so that second copy guards a
hand-made file rather than anything this runner produces. Panorama and
metadata-only replay of such a database are not refused today. Lifting the
original-camera limit means mapping this archive's pre-materialization
semantics onto that reader, not widening the check.
`docs/camera-experiments.md` states it from the dialog's side, and the Camera
Experiments buttons being disabled in the ROCm desktop build, above, is the
separate half of this gap.

The database is closed as complete only at the end of a complete run. Every
output must have ended, and the application must have checked each archive's
video track: its frame count, codec and size. The runner then stops its bus
monitor, reads any error still on the bus, and looks once more for an abort.
That look is the cutoff. After it the runner tells the play tracker the
outcome, stops the graph while the source is still part of it, checks that
the whole graph stopped, and lets the play tracker close the database. A run
that fails before that, or whose abort that last look sees, leaves its
database marked failed.

The Program camera can frame by the game's reviewed rink map in this runner.
The play tracker has four private settings for it, which the baseline holds:
`rink-camera-enable`, `rink-camera-anticipate`, `rink-camera-frame-goals` and
`rink-camera-adaptive-zoom`. `program/ProgramRinkFraming` resolves them. It
requires all four and checks each one whether or not framing is on. The NVIDIA
configurator has defaults of its own for them and reads the three adjustments
only when framing is on. Two refusals are that configurator's. A run that
turns framing on and selects no adjustment is refused in its words. A run that
turns framing on for a game without a usable map is refused with its message.
Both come after the launch has read its configuration and holds the game's
claim, and before it opens an archive or a recording. A run with framing off
needs no map for it. Each setting is 0, 1, false or true, the spellings the
play tracker takes. The same names with underscores are refused: the play
tracker would take them, and the resolver would not have seen them. Any other
name that begins `rink-camera-` is refused, as the play tracker refuses it.
`rink-camera-game-directory` is the exception. A name of this group among the
keys of the element's typed `properties`, or beside them among the keys of
`pipeline.ds-playtracker`, is refused too: nothing would read it there. The
element's node, its `properties` and its `private-properties` must each be a
map where it is there, as the NVIDIA application requires of the two groups.
A name written deeper is not looked for. When framing is on, the runner gives
the play tracker the four settings and the game's own directory, whatever a
configuration holds. With framing off it gives the play tracker none of the
five. In a run that frames, the play tracker prepares the map itself. It
prints `HSTREAM_RINK_CAMERA status=prepared` when it starts. It prints
`status=ready` at the first frame of the map's calibration. A frame the map
does not fit stops the run. A recording of such a run holds a `program-native`
camera row beside each `program` row. It holds the settings as a `rink-camera`
event. Its stored configuration names, among the resolved settings, the
directory the play tracker was given. The default AMD runner still refuses
rink framing.

A launch can ask this runner's cropper and play tracker for their diagnostic
drawing. Three switches do: the cropper's `plot-player-tracking` and
`plot-play-tracking`, and the play tracker's `draw`.
`program/ProgramDiagnosticDrawing` resolves them. Each is its element's own
key, as `pipeline.hmplaycropper.plot-player-tracking`. Two canonical switches
map onto each, by the rule of the NVIDIA configurator's mapping:
`plot.debug_play_tracker` or `plot.plot_individual_player_tracking` onto the
players' switch, and `plot.debug_play_tracker` or `plot.plot_moving_boxes`
onto the other two. Both canonical switches are required. The mapped value is
on when either is on. It has the layer of the highest canonical switch that is
on, or of the highest one when neither is; the baseline's count as the lowest
layer. The element's own key stands in place of the mapped value where the
user's, the game's or the launch's layer wrote it, at the mapped value's layer
or a higher one. A key that only the structural file wrote stands where it has
a value and both canonical switches are the baseline's. Where the own key
stands against the higher of the two canonical layers, neither canonical
switch is read, so one that is no boolean is no error there, as it is none to
the NVIDIA mapping.

A canonical switch is one of YAML's words for a boolean, as the NVIDIA mapping
reads it: `true`, `yes`, `on` and their opposites, and no number. The
element's own key is a number to the element. This resolver takes `0`, `1` and
YAML's words for a boolean there, and refuses the rest by name. That is
stricter than the element, which would read another number as on and text that
is no number as off.

The words are there because the desktop writes them: its **Program player
boxes** checkbox saves `pipeline.hmplaycropper.plot-player-tracking: true`
into the game, beside the canonical switch, and passes the same at launch. The
NVIDIA application reads `0`, `1` and the words for these three switches too,
and hands the element `1` or `0`: their fields in `deepstream_dsfieldmask.h`
are booleans. While they were `gboolean`, an `int`, `value.as<int>()` threw on
`true`, `set_config_from_yaml` printed the error and the field kept its zero:
a launch with the checkbox set drew no boxes there, and the canonical switch
beside it was not read either because the key outranks it. What still differs
between the two is every other value. Another number (`2`, `-1`), which the
`gboolean` read as on, and text that is no such word: this resolver refuses
the launch by name, and the NVIDIA application prints the error and leaves the
switch as it was. A word in mixed case (`tRuE`, `oN`) is refused here and read
by the NVIDIA application, which compares it in lower case. The element reads its
`private-properties` after its own key, so the same name there wins, whichever
layer wrote it. It takes the same values there, by the same rule. The name
under the element's typed `properties` is refused, because it is no property
of the element. The element's own key spelled with underscores is refused,
because the resolver would not have seen it. A `properties` or
`private-properties` that is written and is no map is refused, as the NVIDIA
application refuses it. The streaming runner refuses the cropper's typed
`plugin-private-config` too, whatever it holds. The NVIDIA application lets it
replace the cropper's private settings, and this runner builds those itself.
It also refuses `player-drawing-layers` and `player-overlay-layers` among the
cropper's `properties` and `private-properties`: the cropper takes
`player-drawing-layers` in place of its players' switch and adds
`player-overlay-layers` to it, and this runner hands the cropper the switch
alone.

With the players' switch on, the cropper draws each tracked player's box on
the Program picture, and the runner has the play tracker colour the tracked
players for it. Every Program output is made from that picture, so the
archive, the 4K copy, the mobile copy and the Program preview carry the
boxes. The Program preview's Players layer then adds none to them. The
stitched archive and the Stitched and source previews are made from other
pictures, which carry no boxes of the cropper's; the Stitched preview draws
its own, under the desktop's Players layer. With `draw` on, the play tracker attaches
its own drawing to each frame. No archive shows that drawing. The cropper
puts it only in the window its `show` switch opens, and this runner gives the
cropper no `show`. A preview shows it through the Play layer, whether `draw`
is on or not. The default AMD runner refuses a launch that resolves any of
the three switches on.

The detector of this runner can pass frames by. `pipeline.primary-gie.interval`
is the number of frames it passes by after each one it reads. Where a
configuration has the key, it replaces the inference file's own `interval`,
as the NVIDIA application's replaces it. On a frame the detector passed by,
the tracker predicts each confirmed track forward from where it was last
measured and publishes that, and the play tracker and the cropper go on as on
any frame. That is not what NVIDIA does on the same key: its NvDCF tracker
measures each track from the image on every frame, while this one has no
image to measure and extrapolates. A track carried far enough drifts, and one
that was shrinking when it was last measured eventually has no box left; that
track is dropped and the run carries on.

Nothing bounds how long a track is carried: a track the tracker publishes
counts as current on every frame, passed by or not, so
`runtime.amd.tracker.keep_lost_frames` never retires one across a gap. What
ends the carry is the box collapsing, which happens the sooner the faster the
track was shrinking when it was last measured. The prediction and that drop
are in the shared `tracking/NativeTracker`, so the default runner has them too,
where the only track carried on prediction alone is one the detector missed.

That key bounds a different thing, and it is why the interval is bounded by
it. A track the detector does not find keeps the last frame it was current
on, so the next detection is `interval + 1` frames away, and the key is how
many frames it may wait before the tracker erases it. An interval of the
budget or more therefore loses every track the detector misses once, and is
refused at admission, as is tiled inference together with a nonzero interval,
which the detector refuses as well. A new track still needs its two
confirming detections after that, which at an interval is two more read
frames away. The structural file carries `interval: 0`
so the key is always present and the value admission checks is the one the
detector uses. The default AMD runner reads every frame and refuses another
interval.

A recording made with an interval writes samples whose `detection_count` is
zero, with no `detections` rows, while `track_count` and the `tracks` rows
carry the predictions. That pair identifies a passed-by sample: on a frame the
detector read, the tracker publishes only tracks it matched to a detection of
that frame, so zero detections there means zero tracks as well. The interval
itself is in the run's `run-configuration` event, or in the archived detector
file where the interval came from there.

Five other canonical switches ask for drawing that no native code makes:
`plot.plot_boundaries`, `plot.plot_all_detections`, `plot.plot_trajectories`,
`plot.plot_speed` and `plot.plot_ice_mask`. Both AMD runners refuse one that
is on. `plot.plot_tracking_circles` and `plot.plot_referees` have no reader
either and ship on, so neither runner can refuse them.

A graceful Stop drains the accepted pairs, but for the ones behind the mask of
a rotation during Play that is still pending
([Rotation during Play](#rotation-during-play)). An abort while the archives are
still uncommitted retires them. A standalone run then links its archives one at a
time, as the default runner does, but every one of them is attempted: an
archive whose commit or registration fails does not end the sequence, since
the others are complete and leaving the loop would retire them. Those
already linked stay published, each failure is reported as
`HSTREAM_AMD_OUTPUT status=commit-failed`, and the first ends the run once
the rest have had their turn. A managed run
publishes its set through the finalizer. The ordinary
`hstream-finalize --game-dir DIR --new-run -- RUNNER ARGS...` wrapper runs the
same managed publication and cleanup transaction as for the default runner.

The runner takes `@process-pause N` and `@process-resume N` as the default
runner does, on any run. The acknowledgement of a pause is the last step of
it. The runner first waits until every output has taken every pair the source
was given: its bridge has handed what the output takes of the pair to the
output's own pipeline. While a rotation during Play is pending the pairs behind
its mask cannot be taken, and the runner waits for the frames the stitcher has
put out. An archive, `FAKE` and the Program preview take the
picture and the pair's audio. A Stitched or source preview takes the picture
alone, and lets it go without converting it while it shows nothing. An archive's muxer may still hold the last picture
then, until the next one gives it its length. A run with no Program output
still works on each pair in the Program path, and the runner waits for that
path's end too. It then pauses each output's own pipeline, except a preview whose bridge has
already kept a failure, and stops the scoreboard camera's clock, and then
answers `status=prepared`. If the wait or
a pause fails, the pause is not acknowledged, and the error ends the run. A
resume starts the outputs and the clock again in the same order.

A Stop that arrives while a paused run has been given a pair resumes the
outputs and drains them, so the archive keeps every accepted pair but those
behind a pending rotation's mask. A Stop
before the first pair ends the run as interrupted, paused or not. An abort
ends a paused run without an archive. So does the loss of the command stream,
unless a Stop is already pending when the run looks at it: the Stop then has
its way. So does a failure of the graph or of an output's own pipeline: a
paused run looks for both each time its wait for a command has passed a poll
period. A Stitched or source preview's pipeline is the exception: its failure
is kept as the preview's own, as described with the previews below.
`@set-render-audio-muted 0|1` answers with one branch where the run has a
Program preview and reads the recorded track, and with none otherwise. A run
reads no track where the resolved audio block is off, which
`pipeline.hmaudio.enable` decides unless a numbered block overrides it at a
higher layer. Where audio resolves on and the selected MP4 has no track, the
start fails instead.

Each pair that every output has taken prints one `HSTREAM_PROGRESS` record,
the default runner's: the place in the run, the estimated time left, the
speed, and the frame rate now and on average. The application keeps the rates
for both runners (`AmdPlaybackRecord`, whose text and rates
`amd_playback_record_test` holds at moments it chooses). They count completed
pairs, which arrive in the order the outputs finish them. The rates start
when the run is ready for its first pair. A resume starts them again, and so
does `@reset-progress-rate` with a newer generation.

A run that writes no archive and records no telemetry seeks, as the default runner's does:
`@seek POSITION_NS GENERATION` to a place in the run, and
`@seek-relative DELTA_NS GENERATION` from where it is. The control parser the
two runners share answers `playback-paused` while the run is paused, and
otherwise `stale-generation` to a generation that is not newer than that of
the last seek it handed on. The runner's own refusals are tried in this
order. A run with an archive answers `local-render-required`, as before,
whether or not it records. A run that records its telemetry answers
`recording-telemetry`: its database holds one run from start to end. A run
that replays a recording's observations answers `historical-telemetry`. A
place named outright that lies past the run's horizon answers
`position-out-of-range`. A jump is not refused for its place: a target
outside the run is moved to the nearer end of it. Then a run whose rotation
during Play is still pending answers `rotation-pending`. Last, a run that has
not settled while its scoreboard selector is open, or is to open at the
cropper's next picture, answers `scoreboard-selection`.

A seek that moves the run ends the parser's turn, in both AMD runners: the
run looks at where the seek put it before the next queued command is taken. A
pause queued behind a seek to the recording's end is so not taken, and the
run ends. A seek the run refuses moves nothing and does not end the parser's
turn. A Stop queued behind it before the first pair is so taken in the same
turn, and the run writes no archive, where the turn's input budget holds both
commands: `runtime.amd.maximum_runtime_command_bytes`, 8192 as shipped. Once
its last pair has reached the recording's end, the streaming runner also
looks for that end before its next look for a command, so a pause queued
behind a seek that lands on the last pair is not taken either: the run plays
that pair and ends. Before that the runner looks for its commands before it
reads the next pair, so a Stop that this look takes does not wait for that
pair.

At a seek the runner does what the contracts ask of a graph owner, in this
order. It waits until the outputs have taken every pair the source was given,
as before a pause, so the flush finds no picture in work. A jump counts from
where the run then stands: the end of the last pair the source was given, on
the recording's clock, or the place the last seek answered where no pair has
come since, or the run's start before either. Each output's bridge retires
its work on the old place (`BeginSeek`). The runner takes the bus from its
monitor, and
`VaStereoGraphSource::Seek` flushes the graph, replaces the camera chain and
positions the reader. The tracker's stream is ended and started again, as the
NVIDIA application does at a seek; object ids go on counting. A run that
draws the scoreboard camera tells the cropper the frame, on the game's clock,
of the pair the seek found: the run's first pair's frame and the pairs
between the two. The place that was asked for does not enter it, so two seeks
that find the same pair give the cropper the same frame. A run that reads the
recorded track tells each bridge that takes it where the track stands at the
new first pair, which is that pair's time plus the audio camera's
synchronisation offset (`SetAudioOrigin`). A new place with no pair has
neither to tell. The play tracker keeps its camera through the flush, as
it does on NVIDIA. It is then given the camera a recording of the game holds
for the new first pair's time, where a recording fits.
`program/RecordedSeekCamera` looks through the telemetry databases in the
game's directory, newest version first. In each it takes the latest completed
run that carries the game's name. The run fits when its stored configuration
has this run's stitched output, camera files and camera starts, says where on
the game's clock it began, and began no later than the place. The play
tracker's state there is replayed from the recording's checkpoints, without
decoding video, and sent to the play tracker as the seed event the NVIDIA
application sends. `HSTREAM_SEEK_TRACKER source=recording database=FILE
origin=recorded elapsed_ms=N` names the recording that was taken.
`HSTREAM_SEEK_TRACKER skipped=FILE reason=...` names one that was passed
over. `HSTREAM_SEEK_TRACKER source=last-position` says none was taken, and
the camera stays where the run left it. A recording that does not say where
it began is passed over, and so is a game directory that cannot be read, with
its own reason. The four comparisons are the first of two gates: the play
tracker applies its own, rejecting a state whose box count, arena, box names
or motion units differ from the ones it is running with, and the reason for
that one goes to the run's diagnostics rather than into the record. The NVIDIA application also takes an older desktop
recording's archived start when the recording's two copies of it agree, and
this runner does not. A seek whose new place has no pair seeds nothing and
prints none of these three records: there is no frame for a camera to be in
front of.

The answer gives the place of the first pair found, which lies up to one
frame after the place asked for. A new place with no pair is the recording's
end, and the answer gives the run's horizon. A seek starts a new run of
pairs. A time limit without a clip end counts the pairs of every run of
pairs, before and after the seeks. A clip end is a place: the run ends
before the pair that lies the clip's length or more after the run's first
pair, whatever the run has played. A
forward seek can so take a run with a time limit past its horizon: its
record then shows the horizon, and its rates go on counting. A run that a
seek puts at the recording's end completes with the pairs it had before the
seek, which is none where the seek came before the first.

`RENDER` shows Program's picture in a window as the run plays, as the default
runner does. It is one more Program output: its bridge converts the cropper's
picture to a P010 VA surface, and the same `VaProgramSink` the default runner
uses presents it through GL. Where the run reads the recorded track that sink
plays it on the ALSA device, and with `--render-realtime`, or normal-speed
playback configured, it paces the run to the source clock. Neither depends on
which channel is shown: Program's bridge converts every picture and its sink
takes every one, shown or not.

The runner takes the desktop's preview launch arguments, its preview launch
variables and its preview commands. It also takes the desktop's property
commands, its players' drawing and its Pipeline tab, which the section on
runtime commands below describes: it answers every command the desktop
sends, where the default runner answers most of them as commands it does not
have. The NVIDIA CLI's typed `set-tone-controls` and `query-tone-controls`
transaction, which the desktop does not use — its tone sliders are property
commands — is still not implemented here. The desktop cannot start this binary for
playback: it names an application YAML, which this entry point refuses. It
reaches the shared graph through the standard CLI, which takes that file: for
a run that records telemetry, whose stitched output is rotated after
stitching or that draws or reads a scoreboard without saved corners, and for
any run when
`HSTREAM_AMD_PROGRAM_RUNNER=streaming` asks for it
([below](#asking-the-standard-cli-for-the-shared-graph)). The cases that
qualify the previews launch the runner with the desktop's arguments and
without that file.

A launch gives the previews their windows in one of two ways, which do not go
together.

- `--render-window-id=XID` names Program's window, and `RENDER` without it
  leaves the sink to open one. The window is never hidden. The run has no
  channels: `@set-preview-active CHANNEL GENERATION` answers `unavailable` for
  every channel and for `none`, as it does in a run without `RENDER`.
- `--ui-preview-windows=CHANNEL:XID,... --ui-preview-active=CHANNEL|none` is
  the desktop's launch; the list must name `program`. A channel then has a
  route where the list gives it a window and the run has a picture for it:
  `program`, `stitched`, `source0` and `source1`. The launch's parser also
  takes a window for `source2`; a stereo game has no picture for it, and it
  has no route. Every channel starts hidden, Program's too, and the launch's
  channel is selected as the first request, number 1: `none` leaves every
  window dark.

The run takes the desktop's commands as the default runner does:

- `@set-preview-active CHANNEL GENERATION`, with a generation above zero. The
  selection is made by
  `PreviewRouteOwner`, the owner the NVIDIA application selects through, and
  the answers are its answers, as `HSTREAM_PREVIEW channel=CHANNEL
  status=STATUS generation=GENERATION` records. A request that is not newer
  than the last one taken is `stale`. The shown channel asked for again is
  armed again and answers `activated`. Another route is shown in place of the
  one before: the one before answers `deactivated` under the new request, as
  the NVIDIA renderer does when it is switched off, and the new one
  `activated`. A channel with no route answers `unavailable`, and `none`
  answers `deactivated`; either switches the shown channel off, which says so
  the same way, and leaves no channel shown. The desktop takes a channel to
  be the active one until it is told otherwise. The record matters where no
  replacement becomes ready: a later ordinary tab change would otherwise
  trust the old active channel and send nothing. Where a replacement does
  become ready the desktop makes that one active, and recovery and
  render-toggle requests go out in any case.
  `status=ready` follows once the shown channel's window has drawn a picture
  of a pair the source was given after the request, with the number of the
  request that armed the channel and the channel's picture size. The answer
  is also given while the run is paused, for a picture handed over before
  the pause, and at the run's end for a picture drawn by then. A Stitched or
  source window that has been hidden draws no picture older than the selection
  that shows it again, not even one its sink still holds: its next draw of
  such a picture clears the window instead. No picture of a selection made
  during a pause comes before the resume. The shown channel asked for again
  keeps the pictures it has been shown since it was hidden last. Program's
  sink draws the picture it holds until a newer one comes, and is not `ready`
  before that one. A selection asks for no draw by itself: what a window
  shows changes at its next draw.
- `@set-preview-overlays GENERATION PLAYERS PLAY RINK`, with a generation
  above zero and each of the three `0`
  or `1`. It draws the Players, Play and Rink layers on Program and on
  Stitched; a source channel has none. `HSTREAM_UI_PREVIEW_OVERLAYS` names the
  layers a run starts with: `players`, `play`, `rink`, or several.
- `@set-render-audio-muted 0|1`, and the `HSTREAM_RENDER_AUDIO_MUTED` start
  state. The answer counts one branch where the run has a Program preview
  and reads the recorded track, and none otherwise.
- `@capture-preview-frame CHANNEL PATH`, for every channel the run shows; the
  default runner answers it for Program
  ([Diagnostic preview frame capture](#diagnostic-preview-frame-capture)).
- Pause, and seek. A preview does not keep a run from seeking; an archive
  beside it does, and so does a recording of the run's telemetry. A seek
  starts the previews' timelines again. Where the new place has a pair, the
  shown channel answers `ready` again, with the same number, once it has drawn
  a picture of it.

A Stitched or source preview waits for no surface: a picture that comes while
its window still has every surface is left out, and the pair is taken. It can
still hold the run up, since the run counts the slowest output and this one
waits for its conversion like any other; what it cannot do is wait for a
window that has stopped taking pictures. Its sink's own waits, the stream's
end among them, get a quarter of the time the run gives each of its waits,
and its poll interval comes down with them where the run's own is longer. A failure of its
conversion or of its own sink, after it has opened, is kept by its bridge: a
picture it cannot convert, or a window that is gone. The bridge stops the
window's pictures, converts nothing more, and goes on taking each pair as a
hidden preview does, so the run and an archive beside it go on. It does not
unmap the window: the last picture can stay on it until Qt, which owns the
window, takes the failure record and hides its own. The channel answers
`status=failed` with the failure where the readiness poll finds it while that
channel is still the one shown, and `status=failed` to each newer request for
it. A request that arrives first clears the selection, and its answer carries
the route owner's own reason instead of the sink's text. What the graph hands a preview
is not the preview's own: caps it cannot take, or a frame without its
metadata, end its branch and the run, as they do for any output. A failure of
Program's own preview ends the run, as a failure of any other Program output
does, and so does a preview that cannot open at the start.

The layers are drawn in a preview's bridge, on its VA surface, and nowhere
else: an archive beside the preview never has them. On Stitched they lie
under the brand mark and the mini-map, which the bridge draws after them. On
Program they lie under the mini-map; Program's mark is already in the
cropper's picture, and a layer can cover it there, as the NVIDIA preview's
layers can. The play tracker freezes
the tracked players on each frame while its players bit is set, the same
snapshot the encoded rink map reads, and the cropper leaves its transform on
the frame. `VaPreviewLayers` maps each player's box through that transform
and draws its outline in the track's colour. A player the camera ignores is
grey and labelled, and a goalie or a referee is named, with the shared label
the NVIDIA preview uses. Where the cropper's transform says the cropper drew
the boxes on the Program picture, the layer draws none on Program, as the
NVIDIA preview draws none. The default runner draws the boxes from its own
tracker's observations.

The Play layer is the play tracker's own drawing: the rectangles, lines,
arrows and circles it would have the NVIDIA preview draw. The play tracker
freezes them in the same snapshot while its play bit is set, which the runner
sets with the layer. `VaPreviewLayers` draws each as the NVIDIA preview's
scene builder shapes it from that snapshot: a rectangle's ground and its
border, a line, an arrow with its heads, and a circle of 48 sides with its
ground. The NVIDIA preview measures a line's width in pixels of its window.
Here a width of one is the picture's height over 1080, held between a half
and eight pixels. A picture whose boxes and Play drawing are more than the
command list holds, or more than the compositor's budget, is shown without
either; a Rink tint already on it stays. On stderr
`HSTREAM_PREVIEW_OVERLAY status=suppressed` says when that starts, and
`status=drawn` when it ends.

The Rink layer tints the ice green, 28% where the saved field mask covers
it, as the NVIDIA preview does. It needs the mask and no tracked player. The
runner reads the mask once for each stitched output the run is on: when the
layer is first asked for, and again when an output the Rotation control turned
the run to plays ([Rotation during Play](#rotation-during-play)). It is
`rink_mask_0.png` of that output, read under the
calibration's locks against that output's generation, with the NVIDIA
preview's loader and its bounds. A mask that cannot be read is said once
for each of Program and Stitched the run has, as
`HSTREAM_PREVIEW_OVERLAY channel=CHANNEL rink-mask=FILE
status=validation-failed`, and the layer then draws nothing while the run is
on that output. A preview's bridge copies a mask to the GPU at the first
picture it tints with it, which is one of that mask's output that it converts
with the layer on, and keeps the copy also while the layer is off.
`program/MaskTint`
blends the tint on the preview's VA surface, under the other layers, through
the cropper's transform or over the whole panorama. A preview prints
`HSTREAM_PREVIEW_OVERLAY channel=CHANNEL rink-mask=FILE status=loaded` once
for each mask, when it has made that copy. Program converts every picture,
shown or not.
Stitched converts the ones it shows. A GPU that cannot take the copy leaves the pictures
without their tint and is asked again after the NVIDIA preview's delays, 2 s
at first and up to 30 s; `status=texture-upload-failed retry=Ns` says so,
once until a copy is made.

The Stitched channel shows the whole panorama, where the desktop gave it a
window. Its branch takes the picture the play tracker passes on, behind a tee,
a queue of one and a batch demux, as the NVIDIA application's Stitched preview
takes its picture there. The cropper reads the same picture, and neither
writes to it or to its metadata. The panorama is shown in its own shape, as
large as the desktop's budget for one preview allows
(`hm::preview::NativePreviewSize` with `desktop_preview`, the low-memory
budget on a card of 8 GiB or less) and with even sides: 7032x1900 for a
12050x3258 panorama under the ordinary 512 MiB, and 1778x468 for a 12348x3258
one under the low-memory 32 MiB. Program's size does not bound it. The
branch's bridge averages the panorama down to that size on a P010 VA surface
of its own. It draws the layers scaled to the whole panorama, and over them
the brand mark and the mini-map, since the panorama carries neither. A second
`VaProgramSink` presents it in the Stitched window. That sink presents unpaced, each
picture when it comes rather than at the run's rate, and has no audio. It
does not promise every picture: one that arrives while its pool is full is
left out, and one already pushed is cleared instead of drawn where the
channel is hidden before its draw. While Stitched is not selected its
bridge takes each picture and converts none, nor one that was on its way when
the channel was selected.

A source channel, `source0` or `source1`, shows that camera's picture as the
stitcher is given it: decoded, turned and flipped as the game has it, in
packed RGB. A tee before the stitcher gives the pair of pictures to each
channel's branch, which takes its camera's picture of the pair behind a queue
of one and a batch demux. The stitcher reads the same pair, and neither writes
to it or to its metadata. `VaProgramBridge::CreateCameraPreview` fits the
picture inside the same preview budget, on a VA
surface and a `VaProgramSink` of its own, in the channel's window. The
picture has its camera's own size: the caps of the branch are the pair's, and
name one size for two cameras that may differ. Nothing is
drawn on it, neither layers nor mini-map: the players are not known there, and
the brand mark belongs to Program and to the panorama. Like the Stitched
preview it is shown as it comes, has no audio, and converts nothing while its
channel is not selected.

`HSTREAM_AMD_PREVIEW_OFFSCREEN=1` makes either runner's preview draw into no
window: `VaOffscreenDisplay` opens the GPU's render node through GBM and EGL,
and each sink draws there what it would draw in its window. A hidden channel
still draws no picture. Nothing is shown and
nothing is read back. It is for qualifying the preview and its protocol on a
host without an accelerated X11 display; the window numbers of a launch then
only name its channels, and the CLI selects GStreamer's `surfaceless` window
system with GLES 2 in place of X11, whatever `GST_GL_WINDOW` names. A
streaming run then also prints
`HSTREAM_AMD_PREVIEW_DRAWN channel=CHANNEL pictures=N cleared=M` for each of
its previews, once its outputs have ended without an error: how many of its
window's draws drew a picture, and how many cleared the window instead. A run
stopped before its first pair prints none. A draw can repeat a picture.
Without the variable the preview draws in an X11 window.

The runner takes the launch variables of the desktop's **Show rink mini-map
during playback**. `HSTREAM_UI_PREVIEW_RINK_MAP=1` asks for the map; the value
must be `1`, and the run must have `RENDER`. `HSTREAM_UI_PREVIEW_RINK_MAP_RUN`
is the number of the run the desktop starts.
`HSTREAM_UI_PREVIEW_RINK_MAP_SIZE` and `HSTREAM_UI_PREVIEW_RINK_MAP_POSITION`
are the map's size and place, and the configuration's
`hstream_ui.preview_rink_map.size` and `position` where a launch leaves one
out; a size or a place the map does not have fails the start. The application
prepares the game's reviewed map and answers
`HSTREAM_RINK_MAP status=ready teams=unknown run=N`, or
`status=unavailable run=N` with the reason. A stop ends the tools of that
preparation where the preview is what asks for it; a launch that also writes
the map into its archives prepares it for them first, without a stop, and the
preview takes that result. A stop seen when the preview's own load gives up
ends the start, so that rink-aware framing does not load the same map again
behind it. Without the map the run
goes on and its previews have none, unless rink-aware framing is on: that
needs the same map and fails the start without it. Program's bridge and
Stitched's draw the prepared map with the drawer the archives use, from the
same frozen players; a source channel has no map. Each prints
`HSTREAM_RINK_MAP_FRAME channel=program run=N`, or `channel=stitched`, as the
NVIDIA preview does: the answer for the first picture it converts, `ready` or
the reason it is not, and after that an answer other than the last one it
printed, at most once a second. `ready` is said when the compositor has taken
the map's drawing for a picture, which is before the picture is finished and
handed to the sink; a picture whose drawing ran out of the compositor's budget
is said to be without its map. The previews' map is their own: an archive
beside them carries a map only when `output.rink-map` asks. The default
runner's preview has no map.

The runner also takes what the desktop tells a running graph by name. The
stitcher is `hmstitcher0`, the play tracker `dsplaytracker0` and the cropper
`playcropper0`, the names the desktop addresses.

- `@set-property ELEMENT PROPERTY=VALUE`, and `@set-properties`, which holds
  several assignments separated by `;`. `program/RuntimeProperties` applies
  one command's assignments together or not at all. Each is checked first:
  the list must admit it, the graph must hold the element, and the property
  must be one the element lets change while it plays, and its value must
  convert and be in range. Then each is set in order, and a failure puts back
  what was set before it. An assignment that was applied is answered `runtime
  property ELEMENT PROPERTY=VALUE`, with the value as it was sent. A command
  that failed is answered once, with `runtime command failed:` and the
  element, the property and the reason.
- A command of several assignments is put back whole, so every property in
  one must be able to go back to what it was. The NVIDIA application refuses
  a batch holding a property it cannot read; this runner refuses the same,
  and also one whose getter does not answer with what its setter wrote.
  `runtime-tuning-config-file` is the first kind, and the tracker takes the
  file as it is set. `fixed-edge-rotation-angle` is the second: it writes the
  left and the right angle and reads one number, so putting back what it read
  would lose a launch that gave the sides different values. So is the
  cropper's `player-drawing-layers`, which reads zero until the first live
  mask is set. Each is still set by a command of one, which has nothing
  before it to put back.
- The list is the NVIDIA application's, `RuntimePropertyAllowlist.h`, less
  one property this runner has no owner for.
  `scoreboard-perspective-polygon` is the selector's
  to save: the NVIDIA application sets it by name to put a selection back into
  a graph it rebuilt, and this runner rebuilds none. `scoreboard-reselect`
  opens the selector, and `scoreboard-position` moves the board.
  `stitched-output-epoch` is the desktop's rotation control, and is checked
  against the game before it is set
  ([Rotation during Play](#rotation-during-play)).
- The list admits `dsplaytracker0 draw`, and setting it is answered as a
  failure: the element is a `vpplaytracker`, which reads `draw` from its
  private configuration and has no property of that name for either runner
  to set. The NVIDIA application admits and then refuses it the same way.
  The desktop's live drawing does not go through this command; it sends
  `@set-player-drawing`, which this runner answers.
- Every `runtime property` and `runtime command failed:` line is framed on
  its own lines, as the `HSTREAM_` records are, because the desktop anchors
  both at the start of a line and an SDK diagnostic can otherwise leave a line
  unfinished before one of them. The CLI's print handler does it, so the lines
  reach the session's diagnostics log as the other records do.
- The desktop's tone sliders use those commands. A run prints
  `HSTREAM_HIGH_BIT_DEPTH mode=forced-on enabled=1 sources=0 unknown=0
  minimum-source-bit-depth=0` when it starts: this runner always stitches in
  high bit depth, and the record makes the desktop send the tone to
  `hmstitcher0`. The launch gives the tone to the stitcher, and the edge
  angles to the play tracker and the cropper, as those elements' own
  properties, as the NVIDIA application does. A property then reads what its
  element applies.
- A tone edit the desktop addresses to `playcropper0` is applied to the
  stitcher. The desktop picks the element from the precision record, and a
  run it has not read one from yet sends the cropper, which has the same
  videoprep properties: the edit would adjust the Program picture a second
  time, after the panorama the stitched archive keeps. The answer names the
  element the command named, failures too, since that is what the desktop
  matches its own pending edit against.
- `@set-player-drawing GENERATION LAYERS` has the cropper draw the layers on
  the Program picture. It is answered `HSTREAM_PLAYER_DRAWING status=applied
  generation=G layers=L`. A generation that is not newer than the last one
  applied is answered `status=failed` with `reason=stale-generation`. While
  the boxes are among the layers, the runner keeps the play tracker's players
  bit set, which colours the tracked players. The other four layers draw
  player analytics, which this runner does not compute.
- The cropper's `player-drawing-layers` can also be set by name or by the
  Pipeline tab, as it can on NVIDIA. All three go through one owner here: a
  command that wrote it is followed by a read of what the element now holds,
  and the play tracker's bit is computed from that, so boxes a property
  command turned on are coloured like the ones `@set-player-drawing` turns
  on. Before the first live mask the property reads zero whatever the launch
  asked the cropper to draw, so that zero is not written back as a mask.
- The Pipeline tab. `program/PipelineInspector` answers `@inspect-pipeline`,
  `@inspect-properties` and `@inspect-set-property` with
  `HSTREAM_PIPELINE_INSPECTOR` records, from what
  `pipeline_controller/GstPropertyService` reads of the graph. A `session`
  record opens the tab's first session once the graph plays. A seek replaces
  the cameras' elements, and the record after it opens the next session. A
  request of another session is answered as stale. The tab can set a property
  that can be read, that its element declares changeable while playing, and
  whose value is a switch, a number or a choice. A text value is never sent.
  It can set only what the property commands above admit: the tab offers no
  other property for editing and refuses one with `This run does not change
  this property`, so one reader cannot write what the other is fenced from.
- Reading a property calls its element's getter on the thread servicing the
  command, and `gst_videoprep_fixate_caps` writes the stitcher's and the
  cropper's output dimensions on the streaming thread while the first pair
  negotiates. The NVIDIA application publishes its session at the same point,
  once the graph plays and before data flows, and its Pipeline tab reads
  through `GstPropertyService` the same way: the exposure is the element's,
  shared by both runners, and is not narrowed here for one of them.

The typed `set-tone-controls` transaction is still not implemented, and the
session record does not offer it. The default runner refuses the property
commands, the Pipeline tab's requests and `@set-player-drawing` alike, as
commands it does not have, but for the footer's `scoreboard-reselect` and
`scoreboard-position`, which it refuses by name. It does not answer the drawing command in that
command's own form: the desktop clears what it published on a typed refusal
and schedules its selection again, so a runner that can never draw would turn
one operator click into a command every debounce for the rest of the run. The
typed `reason=no-drawing-targets` belongs to a runner that draws and found no
target on this graph, which is how the NVIDIA application uses it.

`--progress-ui` draws the terminal screen the NVIDIA application draws:
`TerminalProgressUi`, with a table, a progress bar, the run's output and a
graph panel. Both AMD runners take the option and its companions:
`--progress-bar-lines` or `--progress-ui-lines`, `--progress-ui-refresh-ms`,
`--progress-ui-start-threshold`, `--progress-ui-graph`,
`--progress-ui-no-graph` and `--progress-ui-no-capture`. A companion without
`--progress-ui` is refused, and so are the lines given under both names, the
two graph switches together, a line count below one, a refresh below one
millisecond, a negative start threshold, and a number that is not a whole
one or does not fit the screen's. The NVIDIA application takes a companion
given on its own and ignores it, and takes `0` and a negative number and
lets the screen clamp them; it refuses a number too large or not a number,
as this one does, and it reads the base from the text, so `010` is eight
lines there and ten here. The screen's own floor is 100 ms whatever the
refresh asks for, so a value between one and ninety-nine is taken and has no
effect. A number that is not given is the screen's own. The screen needs stderr to be a terminal. Where it is not, the run says
so and prints as it does without the option. From before the screen takes
the terminal until the run installs its own signal handlers, an interrupt
puts the terminal back before it ends the process, so a run stopped during
startup does not leave the shell in the alternate screen. `AmdProgressScreen` gives the
screen the NVIDIA application's rows from each playback record: the output's
frame rate with its average, the video's length, what is done and left, the
time left, the speed, the stage, the sources, the sinks, the stitching and
the audio. For the streaming runner it also gives the graph panel the
runner's graph, with a bin standing for what it holds, once the graph plays
and again after a seek. The default runner's screen has no graph panel.

Live input and alternate application YAMLs are outside this entry point. The
default runner has the Program channel and the Players layer alone.

### Asking the standard CLI for the shared graph

`HSTREAM_AMD_PROGRAM_RUNNER` asks one launch of the ROCm CLI for a Program
runner. `streaming` selects the shared graph. The standard CLI prints
`HSTREAM_AMD_RUNNER runner=streaming
selected-by=HSTREAM_AMD_PROGRAM_RUNNER` once, as soon as it has read that
value, so that an export someone forgot shows in the run's output. Every
launch of the standard CLI that reads `streaming` prints it: a Program
launch, also one that telemetry, a rotated output or a scoreboard without
saved corners would have sent to the
shared graph anyway, a calibration-only launch and a player frame scan, which
run no Program runner, and a launch that is refused afterwards. The opt-in binary never prints it. `default`, an empty
value and no variable ask for nothing, and none of them forces the default
runner: the opt-in binary runs
the shared graph, and the standard CLI runs it where the run records
telemetry, its stitched output is rotated after stitching or its scoreboard
has no saved corners, and the default runner otherwise. Any other value fails a Program
launch, a calibration-only one and a player frame scan, by the variable's
name, in either binary, before the launch reads the game or claims it
(`program/ProgramRunner`, `runner_test`; the scan's launch was tried by hand
and no case holds it). The lifecycle case `runner_variable` holds the game's
ownership lock for that launch, which a launch needs to read the saved
configuration and to claim, and fails if the launch is seen at the lock. The
cleaner and the benchmarks never read the variable. The desktop hands its
environment to the CLI it starts, so one build serves both runners: the
desktop's check above, and
`//src/apps/hstream-cli:amd_program_lifecycle_streaming_test`, which is the
lifecycle harness with `--request-streaming`. On a game that sends its
launches to the shared graph by itself, one saved with a post-stitch rotation,
the harness takes `--shared-graph` instead: the streaming runner's cases
through the standard CLI with nothing asked for in the environment, so that
the game is what selects the runner. That mode has no rule of its own: it is
given to `amd_program_lifecycle_test` as a test argument
(`--test_arg=--shared-graph`), on a copy of a game saved with a rotation, and
with more time than the rule's own limit (`--test_timeout`). The variable is a
switch for qualification. Which runner the standard CLI runs by default does not change.

A launch the variable sends to the shared graph is the standard CLI's in
everything else. It takes `-c`, as the desktop's launch needs, and without
one reads `configs/ds_hockey_app_config.yaml`, where the opt-in binary refuses
`-c` and reads `configs/amd_streaming_archive.yaml`. The two files sit under
every other layer, the baseline included, and give the shared graph different
settings where no layer above names one. The detector is not one of them: the
baseline names `pipeline.primary-gie.config-file`
(`config_infer_yolov8m_hockey_roles.yaml`, FP32), so a launch that names no
detector, for a game that saves none, runs that one with either file. Both
ROCm CLIs carry that file beside the two the structural files name.

| Setting | `ds_hockey_app_config.yaml` | `amd_streaming_archive.yaml` |
| --- | --- | --- |
| `primary-gie.config-file` | names `config_infer_yolov8_hockey.yaml`, to no effect: the baseline's name outranks it | names `config_infer_yolov8_hockey_fp16.yaml`, to no effect likewise |
| `hmstitcher.num-output-buffers` | 2 | 1 |
| `hmplaycropper.num-output-buffers` | 3 | 1 |
| `sink5.interpolation-method`, the stitched archive's filter | none | `default` |
| `sink6.bitrate`, the 4K copy where the cameras state no bitrate | 45 Mbit/s | none |
| Archive file names where no layer above names one | `program_8k_output.mkv` and its like, each written with `.mp4` in place of its extension; `container: 2` is not read from this layer | `program_output.mp4` and its like |

The stitched archive is the row that refuses a launch. Its filter is the
sink's own and nothing assumes one, so `ENCODE_STITCHED_FILE` through the
standard CLI ends with `The stitched archive needs a scaling filter:
pipeline.sink5.interpolation-method` until a launch, the user or the game
names one. This was shown at the CLI: on the RX 9060 XT a launch with a
telemetry directory named, which is what the desktop's **DriveGPT database**
gives a launch, and a launch under the variable were each refused with that
message, and the second wrote the archive once it named the filter. No
desktop case selects the stitched archive. The desktop names neither the sink
nor a filter, so its **Stitched archive** output with the database checked
should end the same way, and if it does that is a defect of today's desktop.
The lifecycle list holds both sides through the standard CLI: its stitched
cases name the filter, and one launch without it is refused by that message
before it plays a pair.

### Low-memory desktop preview budget

AMD Program resolves the same machine/session `runtime.gpu_memory_profile` aliases
and ≤8 GiB automatic threshold as NVIDIA, ignoring game-local profile selection.
The low profile applies the shared desktop preview byte cap on both AMD Program
paths. The HIP compact gathered stitcher also releases unused remap images. This
change does not map NVIDIA decoder or DeepStream pool controls onto AMD; AMD retains
its VA reader, output-pool and detector settings.

Validation on ripper: the native CLI/UI build, preview policy tests and packed
remap tests pass, as does the compact gather storage/restoration case. The full
`blendRemapped_test` has three existing HIP failures, reproduced at the unchanged
`dd2c89c` pin: `ARefusedLevelIsLeftToTheFirstFrame`,
`TheTappedKernelWritesTheTwoCameraKernelsBytes` and
`TheTappedKernelWritesWhatItsTableSays`. They remain outside this storage change.

Program camera role filtering ranks all person tracks before removing referees
or goalies. An excluded role inside the largest N consumes a size-removal slot;
a smaller ref does not. `ProgramCamera` and the NVIDIA frame adapter use the same
`CameraRoleFilter.h`, with regressions in `program_tracking_test` and
`playtracker_baseline_defaults_test`. Camera Experiments uses the original
archived observation order for the same ranking. This changes only metadata
selection, with no GPU video readback or processing-stage changes.
