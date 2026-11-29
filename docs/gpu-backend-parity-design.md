# One pipeline for NVIDIA and AMD

**Status: proposed.** Nothing in this document is implemented except milestone 1.
`docs/amd-gpu.md` describes what the ROCm build does today. Revision 2, after
the first review round; see [Review record](#review-record).

## What we want

`--config=rocm` builds the same plugins and offers the same features as the CUDA
build. NVIDIA behaviour, performance and features do not change along the way.

Four limits:

- **A feature** is anything reachable from the shipped configs, CLI flags, the
  desktop UI or the web workspace. [Feature ownership](#feature-ownership)
  lists every one with the milestone that delivers it on AMD.
- **Output is equivalent, not bit-identical.** The vendors have different
  decoders, colour converters, inference runtimes and trackers. Each stage gets
  a stated, testable tolerance.
- **No NVIDIA binary or SDK header is part of an AMD build**, and no HIP handle
  reaches an NVIDIA library. `src/libs/gpu/Runtime.h` already states this.
- **No file marked `LicenseRef-NvidiaProprietary` is compiled into an AMD
  build.** `LICENSING.md` says such files may need an express NVIDIA licence.
  There are 62 of them, 18,980 lines: `deepstream_source_bin.cpp` (5,572),
  `deepstream_sink_bin.cpp` (2,401), the config model and parsers,
  `deepstream_app.h`, the GIE, tracker and OSD bins, `WebRtcSignaling.cpp` and
  the `dsfieldmask` element shell. This is an assumption the owner can lift;
  see [Open questions for the owner](#open-questions-for-the-owner). Everything
  through milestone 6 is the same either way.

## Where we are

Measured on master at `cd0633469`. Line counts exclude tests.

| | NVIDIA | AMD today |
| --- | --- | --- |
| Application | `PipelineApp.cpp` (10,555 lines), `configurator.cpp` (10,580), `deepstream_app.cpp` (2,990), `apps-common` (44,025, of which 59 files are NVIDIA-tagged) | `AmdPipelineApp.cpp` (886) over first-party source, sink and config libraries |
| Graph | One streaming GStreamer pipeline with tees, preview routes, WebRTC and calibration graphs | A loop that pushes one stereo pair at a time through six thin elements (`gst-amd-program`, 861 lines) |
| Our plugins | `gst-videoprep` (14,608), `gst-dsxvideoconvert` (3,696), `gst-playtracker` (1,998), `gst-player-analytics` (1,487), `gst-fieldmask` (973), `gst-rink-map` (507) | `hmamdstitch`, `hmamdinfer`, `hmrinkfilter`, `hmobjecttrack`, `hmcameratrack`, `hmamdcrop` |
| Kernels | CUDA-only: `cudaHighBitStitch.cu`, `cudaPlayCropper.cu`, `ScoreboardCuda.cu`, `cudaDrawText.cu`, `PreviewTexture.cu` | Nine kernels already build for both through `gpu_library` |

The AMD port began on 2026-10-23, after telemetry, Camera Experiments,
analytics, Highlights and WebRTC already existed on NVIDIA. Features added since
(tiled inference, hockey roles, scoreboard camera) landed on both. So the gap is
a backlog that was never ported, sitting behind a second application that
rejects it in `AmdProgramAdmission`. What would close it structurally is having
the feature code compile for both backends instead of being written twice.

The DeepStream surface our code touches is measured, not estimated.
`scripts/batch_contract_inventory.py` reads the SDK headers and writes
`docs/gpu-backend-batch-contract.md`:

| Tier | Files | Distinct SDK names | Uses |
| --- | ---: | ---: | ---: |
| Portable: must go through `hm::batch` | 121 | 262 (63 types, 60 functions, 139 constants) | 1,737 |
| NVIDIA-tagged files | 37 | 47 | 184 |
| NVIDIA-only directories | 24 | 15 | 85 |
| Tests, fixtures, benchmarks | 66 | 86 | 930 |

Other facts the design depends on:

- 20 places map a `GstBuffer` to a batched surface. `memory:NVMM` appears in 51
  places outside tests, 50 of the 93 total inside longer string literals.
- NPP: two functions (`nppiResize_8u_C4R_Ctx`, `nppiWarpAffineBack_8u_C4R_Ctx`).
  TensorRT outside the nvinfer parser: five files.
- Sixteen files outside `deepstream_config.h` name NVIDIA elements as literals,
  among them Highlights, Camera Experiments and `WebPreviewTarget`.
- Both backends write `bazel-out/k8-opt` today, and the CLI stages every
  `libgst*.so` it finds under `bazel-bin/src/gst-plugins`.

## Decisions

### 1. `hm::batch`: one name for batched frames and their metadata

A new library, `src/libs/batch/`, namespace `hm::batch`. BUILD selects one
backend's headers and sets a define; any other combination is an `#error`.

**On NVIDIA** it is aliases and references to the SDK's own entities:

```cpp
namespace hm::batch {
using Surface = ::NvBufSurface;
using Meta = ::NvDsBatchMeta;
using FrameMeta = ::NvDsFrameMeta;
using ObjectMeta = ::NvDsObjectMeta;
inline constexpr auto& acquire_object = ::nvds_acquire_obj_meta_from_pool;
}
#define HM_BATCH_MEMORY_FEATURE "memory:NVMM"
```

A function reference is the SDK function: a direct call, and the same address
when code takes it. A type alias keeps mangled names. The memory feature is a
macro because 50 uses concatenate it into a longer literal.

**On AMD** the same names are first-party structs, enums and functions written
here. Structs expose the members our code uses, in the same order where code
initialises positionally. Enums are distinct types, because code specialises
templates on them.

Not everything is a rename. These get explicit homes:

- `hm/batch/Forward.h` for forward declarations (`PipelineApp.h:55-60`).
- A GLib-free surface header for `.cu` signatures that take a surface
  (`cudaHighBitStitch.h`). `Runtime.h` already records that GLib breaks HIP
  device compiles.
- An NVIDIA-only tier for the Jetson EGL mappers (`Surface.cpp:130-232`) and
  for `#if NVDS_VERSION_MAJOR` blocks.
- Surface access primitives matching what the code does today: `peek` (map,
  take the descriptor pointer, unmap, as `getNvBufSurface()` does), a scoped map
  where a site already holds one, and `wrap` for descriptors a producer builds
  by hand (`PreviewGpuSurface.cpp:215-220`). No site's lock lifetime changes.
  The AMD allocator guarantees a stable descriptor address, because the
  stitcher keys a map by it.

**Behaviour, not only shape.** On AMD `hm::batch` is one shared library.
Plugins are separate `.so` files that link first-party code statically, so a
static library would give each its own metadata type and registry;
`DecodedFrameSequenceMeta.cpp` already works around exactly that. The AMD
implementation must match what our code relies on, and each item below is a
test:

- Copying a buffer deep-copies its batch metadata, including through tee and
  `gst_buffer_make_writable`, and when videoprep copies metadata onto a new
  output buffer without its memory.
- User metadata without a copy function is dropped on copy. Copy and release
  callbacks receive the user-metadata record.
- Pools: acquire and add, remove, exhaustion, and the metadata lock.
- A process-wide user-metadata type registry shared by every plugin.
- Text owned by display metadata is freed by the layer.
- The descriptor pointer outlives unmap and may be wrapped memory.
- Events, queries and frame fields listed under
  [batcher contract](#batcher-and-unbatcher-contract).

Two tests enforce the contract:

- A **shape test**: one table of types and members, `static_assert` on each,
  built as an ordinary `cc_test` in each backend's suite.
- A **behaviour suite**: the list above, written once against `hm::batch` and
  run against real DeepStream on NVIDIA and against the AMD implementation.

A lint test, modelled on `no_python_runtime_test`, fails when a file in a
migrated directory names an SDK identifier from the inventory.

**Migration is generated and checked.** A committed script performs the
rename. Rename commits are pure text substitution: no reformatting, every hunk
keeps its line count, and they are separate from the surface-primitive, caps
and `#if` edits. The claim that NVIDIA is unaffected is then checked, not
asserted; see [per-PR gates](#per-pr-gates).

### 2. AMD memory model

Two kinds of video memory on AMD:

- **VA surfaces as linear DMA-BUF** at the edges: from the decoder, to the
  encoder and the display.
- **HIP device memory** in between, from a first-party allocator and pool in
  `src/libs/batch/`. `gst_buffer_map` returns an `hm::batch::Surface`, as NVMM
  returns `NvBufSurface`. A batch is N independent entries that may differ in
  size; pitch is a multiple of four; colorimetry comes from caps. The allocator
  implements `mem_copy`, because GStreamer's default would copy only the
  descriptor. Memory is pooled: steady-state playback never calls `hipFree`,
  which synchronises the whole device.

**The converter imports, not the batcher.** `VaHipFrame` binds one HIP stream at
import and requires all work on it before `Complete()`. So the VA frame is
imported inside the element that consumes it, for one transform, and released
before that element returns. That element is the converter at the decode
position, in front of the batcher and in front of the source tee. It is the
topology NVIDIA already has (`native_source_conversion`). The batcher is then a
zero-copy aggregator of HIP memory, like NVIDIA's.

**Completion rule**, the one videoprep already follows on NVIDIA: an element
releases its reference to an input buffer only after every GPU operation it
queued on that buffer has completed. The shared videoprep completion fence
enforces it for the stitcher, play tracker and cropper.

The `vapostproc` pool that feeds the converter is bounded from the converter's
allocation reply; the element has no pool property. Queues are bounded by
buffer count.

### 3. AMD elements at the positions NVIDIA's SDK occupies

Our plugins become single-source. NVIDIA's closed elements cannot be built for
AMD, so AMD gets first-party elements in the same graph positions.

| Position | NVIDIA | AMD |
| --- | --- | --- |
| Decode | `nvv4l2decoder` | `vah264dec`/`vah265dec` + `vapostproc` from the private VA build, selected per render node as `VaElement` does |
| Convert / scale | `nvvideoconvert`, or first-party `dsxvideoconvert` | `dsxvideoconvert` built single-source with a HIP/VA backend |
| Batch / unbatch | `hstreamlosslessmux`, `hstreambatchdemux`; SDK `nvstreammux` and `nvstreamdemux` in two places | New first-party implementations registered under `hstreamlosslessmux` and `hstreambatchdemux` |
| Inference | `nvinfer`, with ROI tiling | `hminfer`: the same inference YAML through `ProgramDetectorSettings`, `HipDetector`, object metadata out; tiles are its batch-two mode |
| Tracker | `nvtracker` (NvDCF) | `hmtracker`: `tracking/NativeTracker` |
| Encode | `nvv4l2h264enc`, `nvv4l2h265enc` | `vah264enc`, `vah265enc` |
| Preview sink | `hmgpupreviewsink` over GLX and CUDA/GL interop | The same element over EGL: HIP renders into a VA surface, which becomes an `EGLImage` |

**The converter has three modes**, because the graph uses it in three kinds of
place:

- VA to HIP at the decode position: NV12 or P010 in, RGBA or RGB10A2 out, which
  is the only input `hmstitcher` accepts.
- HIP to HIP inside the graph: format and size changes.
- HIP to VA at sinks: into `VaOutputPool` surfaces, `VaHipFrame::Complete()`
  before the encoder or display takes the buffer.

It keeps `nvvideoconvert`'s property surface (`flip-method`, crops,
interpolation, `output-buffers`), takes colorimetry from caps, and its sink
accepts every format and size the main graph produces, because inactive preview
branches still forward caps queries. `dsxvideoconvert` is first-party,
Apache-2.0, already has a backend seam and is already a selectable converter.

**Inference and tracking must reproduce two SDK behaviours.** `hminfer` orders
serialized events with buffers, as `nvinfer` does; seek recovery relies on it.
`hmtracker` resets a stream's history on the pad-deleted and pad-added events
the application sends at seek.

#### Batcher and unbatcher contract

`docs/lossless-streammux.md` defers to the SDK for most of this. The AMD
elements need it written down, and the existing tests
(`hstream_lossless_nvstreammux_inputs_test`, `HStreamBatchDemuxTest`,
`uri_multiple_mux_inputs_test`, `one_pass_stitcher_test`) become
backend-neutral conformance suites that both implementations pass.

- **Batching.** No deadline. Each still-active input contributes to a batch;
  an input stops contributing only after its queue and EOS have drained.
  Cancellation wakes the task before pad deactivation. The exact stereo
  rendezvous is the application's barrier, not the batcher.
- **Per-frame fields the batcher fills:** `source_id`, `pad_index`, `batch_id`,
  `frame_num`, `buf_pts`, `ntp_timestamp`, source width and height, the frame
  counts on the batch, and `batch-size` on caps.
- **Input metadata carried through.** Each input buffer's `GstMeta` is attached
  as frame user metadata; the stitcher fails without the sequence metadata it
  finds there.
- **Events.** Stream-start, stream-segment, stream-EOS, stream-reset, pad-added
  and pad-deleted, serialized with data. Queries: batch size and stream count.
- **Unbatching.** Routes by `pad_index`, restores per-source timestamps, and
  finishes a source on its stream-EOS. A plain EOS alone does not finish sinks.

Everything else in the graph is ours and builds from one source: `hmstitcher`,
`vpplaytracker`, `playcropper`, `hmplayeranalytics`, `hmrinkmap`,
`hmpreviewisolation`, `dsxvideoconvert`. Factory names are the same on both
backends, as `hmrinkmap` already is. `RuntimePropertyAllowlist.h` and the
Pipeline tab key on first-party instance names and are unaffected.

One exception: the `dsfieldmask` element shell is NVIDIA-tagged. Its logic,
`dsfieldmask_lib`, is not. NVIDIA keeps its shell; AMD gets a first-party shell
over the same library.

Each single-source element replaces its AMD twin when it is qualified in the
streaming graph: `hmstitcher` for `hmamdstitch`, the field-mask shell for
`hmrinkfilter`, `vpplaytracker` for `hmcameratrack`, `playcropper` for
`hmamdcrop`. `hminfer` and `hmtracker` are `hmamdinfer` and `hmobjecttrack`
rehoused onto `hm::batch` metadata. The six old factories and
`hstreamamdprogram` are deleted together, at milestone 12.

### 4. The application layer

The NVIDIA application is NVIDIA-derived at its base: the source bin, the sink
bin, the config model and `AppCtx` are tagged files. Under the fourth limit
they cannot be the AMD application. So the two backends share an application at
the level of first-party code, not by compiling one program twice.

- **A first-party run description**, `src/libs/pipeline/`: sources with trims
  and synchronisation, enabled stages, outputs with their dimensions and
  bitrates, preview routes and runtime options, resolved from the same layers
  (baseline, user, game, CLI). AMD already resolves most of it first-party in
  `program/ProgramLaunchConfig`, `ProgramOutputConfig`, `ProgramArchiveConfig`
  and `ProgramDetectorSettings`; those become its producers.
- **Graph builders per backend** behind one interface: sources, processing,
  sinks, preview routes, and the operations seek and shutdown need. The AMD
  builders are new first-party code that assembles the single-source plugins
  and the AMD elements. NVIDIA keeps its existing builders unchanged; an
  adapter presents them through the interface only where shared code needs it.
- **Backend operations are part of the interface**, because matching pads and
  properties does not reproduce them: detector flush recovery, tracker stream
  reset, decoder pool retirement before source replacement, encoder
  configuration (NVENC and VA disagree on bitrate units, keyframe properties,
  profiles and I/O modes), model preparation before graph construction, and
  process initialisation (NVIDIA forces the GLX vendor; AMD needs EGL).
- **Shared first-party feature code** moves behind that interface as each
  feature reaches AMD: preview route ownership, runtime commands, seek
  orchestration, progress, publication. Where such code uses the `NVGSTDS_*`
  helpers from the tagged `deepstream_common.h`, first-party equivalents
  replace them in the shared files.

What this means for parity: features inside plugins arrive on AMD when the
plugin is single-source, with no per-feature work. Features in the application
need AMD graph-builder code each, over shared libraries, and each is a row in
[Feature ownership](#feature-ownership).

Rules the AMD application follows from its first streaming build:

- **A fail-closed capability table**, the successor to `AmdProgramAdmission`:
  every feature the backend does not yet deliver is refused at startup by name,
  never silently skipped.
- **Per-backend plugin paths and an explicit plugin list.** After construction
  it checks the plugin file of every element in the graph, so a host with both
  SDKs installed cannot run NVIDIA elements in an AMD pipeline unnoticed.
- **Configuration values that name factories** resolve through a per-backend
  table or fail startup naming the key. `runtime.video_converter` ships as
  `nvvideoconvert` in the shared baseline.

During bring-up the streaming application is a separate ROCm target. `make
perf-rocm` and the desktop keep today's CLI; the desktop can already launch an
alternate native CLI through `--backend-runner`, which is how the new one is
qualified before it replaces the old.

### 5. Kernels

- Move four CUDA-only kernels to `gpu_library`: `cudaHighBitStitch`,
  `cudaPlayCropper`, `ScoreboardCuda`, `cudaDrawText`. `gpu_library` gains the
  `copts` and `hdrs` they set.
- `PreviewTexture.cu` stays NVIDIA-only. Its input is a surface object from
  `cudaGraphicsGLRegisterImage`, which the AMD stack rejects. AMD preview does
  not use it.
- New conversion kernels for the converter: NV12 and P010 to RGBA and RGB10A2
  and back, with matrix, range and chroma siting from caps.
- NPP has no AMD equivalent. NVIDIA keeps NPP. AMD gets resize and affine
  back-warp with the same sampling rules; the back-warp already exists portably
  in `cudaHighBitStitch.cu`.
- hm-cupano's HIP build already covers fused RGB10A2 remap, borrowed canvases,
  the three blend modes and the compact workspace; those tests are in
  `portable_gpu_tests`. jetson-utils builds `cudaCrop`, `cudaWarpAffine`,
  `cudaOverlayPitch`, `cudaDraw*` and `cudaFont` for HIP but smoke-tests only
  `cudaNormalize` and `cudaResize`. The missing tests go there.

### 6. Inference, tracking and analytics runtimes

- **Detector.** MIGraphX through `HipDetector` and `MigraphxCache`. FP32 and
  FP16 are qualified. BF16 and INT8 fail startup by name until qualified.
- **Model preparation.** NVIDIA prepares TensorRT engines before graph
  construction (`TensorRtModelCache`, `PlayerModelCache`). The AMD equivalent
  compiles and caches MIGraphX programs at the same point, behind the backend
  interface.
- **Player analytics.** A MIGraphX session beside the TensorRT one. TensorRT
  changes batch per call; `MigraphxSession` is static-shape, so the AMD session
  compiles the batch sizes the work plan uses.
- **Appearance tracking** is new tracker code on AMD: `NativeTracker` is
  metadata-only, and `tracker_reid` only writes NvDCF configuration. Which
  model it may use is an open question for the owner.
- **Calibration models** (feature matchers, rink segmentation, scoreboard
  proposals, landmarks) run through ONNX Runtime, which here has CPU and CUDA
  providers. On AMD they run on CPU. The default matcher, AKAZE, is CPU on both.

## Build rules

- **Every target is one of three kinds: NVIDIA-only (fenced by
  `cuda_dependencies`), portable, or AMD-only.** Never two. A library built in
  both configurations is harmless until one binary links both copies, then
  loads one per SONAME and silently runs the wrong backend. A lint test checks
  the classification.
- **Fences come off bottom-up.** A plugin cannot be portable while it sits on
  fenced libraries; `dsfieldmask_lib` sits on fenced `//src/libs/common:utils`
  and `//src/libs/stitching`. Milestone 3 does the libraries first.
- `gst_cc_plugin` always injects DeepStream and CUDA today. It gains a portable
  mode; NVIDIA link options move under `select`.
- The `cuda_only` transition covers `deps`, not `data`. Fenced targets that
  load a plugin `.so` as data would get the HIP one, so NVIDIA-only tests are
  marked incompatible under `//:use_hip`, and the `@deepstream` and CUDA roots
  likewise, so an AMD target that reaches NVIDIA fails analysis.
- `build:rocm --platform_suffix=rocm`, so the backends stop sharing
  `bazel-out/k8-opt`.
- A ROCm release target set that needs no NVIDIA SDK. `--config=rocm //...`
  still builds fenced CUDA consumers and needs both.

## Equivalence and validation

Tolerances are defined on decoded code values, per frame, on fixed inputs.
Each threshold is frozen in its test the first time a cross-backend run
measures it; the numbers below are the starting bounds.

| Stage | Definition |
| --- | --- |
| Stitch, crop, tone, overlays | Same kernel source. 8-bit: at most 2 on at least 99.9% of samples in every channel, no sample over 8. 10-bit: the same at 8 and 32. Extends `ConvertImageTest`, `ProgramGpuTest`, `HighBitStitchCudaTest`, `RinkMapGpuTest` with paired outputs |
| Colour conversion | Not the same source: NVIDIA's is closed. The AMD converter is gated against a CPU reference for each matrix, range and siting, within 1 code value. The NVIDIA converter is measured against the same reference and recorded, not gated |
| Resize, affine | AMD kernels against NPP output on the same inputs, as stored fixtures |
| Detector | Pinned model and frames in `DetectorGpuTest` and `hip_detector_fixture`. TensorRT FP16 against MIGraphX FP16: matched boxes IoU at least 0.95, confidence within 0.02, with a limit on unmatched boxes above the product threshold |
| Tracker | Not comparable box for box with NvDCF. Needs labelled sequences and stated metrics before tracker qualification; until then AMD is gated against its own recorded baseline |
| Telemetry | Identical schema. Replay through `playtracker_replay` within the 0.02 pixels `ReplaySession` already accepts; extends `ReplaySessionTest` and `PlayTrackerTelemetryDbTest` with AMD recordings |
| Archives | One comparator over `VaProgramOutputTest`, `EncodedColorimetryTest`, `Program4kArchiveGpuTest`: dimensions, frame count, normalised PTS, colour tags, audio alignment |

Budgets, measured on a sustained reference run:

- NVIDIA, for any PR that changes a plugin or the application: frame rate and
  peak GPU memory within 2% of the recorded base.
- AMD at cutover: at least today's 16.3 fps on the RX 9060 XT.

Hosts: `ripper` has an RTX 3060 Ti with DeepStream 9.2 and an RX 9060 XT with
ROCm 6.4.1 on the shared checkout. Its 8 GB NVIDIA card selects the low-memory
profile, so the standard profile is checked on `mini`, `monster` or `meshy`.
`rocky` has ROCm 10.2 and no NVIDIA SDK, which makes it the check that AMD
targets build without one. `stubby` is the Jetson. Validation runs use a
private copy of a game's calibration state, so an aborted run cannot leave a
claim on a real game.

### Per-PR gates

Master is recorded red for `hstream_ui_test`. Every gate is "no new failures
against the recorded base", not "all green".

| PR type | Gate |
| --- | --- |
| Rename only | For every `.pic.o` under `--config=opt` and `--config=jetson`, base against head: `cmp`; failing that, equal `nm`, equal `objdump -dr` with string-table addends masked, and `strings` differences that name only `hm::batch`. One commit is first built twice to confirm objects are reproducible, nvcc included. No hardware run |
| AMD-only code | NVIDIA deliverables hash-equal to base. AMD targets build on `rocky` without an NVIDIA SDK. AMD tests, including the element's conformance suite |
| Portable kernel | `aquery` shows unchanged nvcc command lines. Both kernel suites pass |
| Plugin or application | CUDA suite, both NVIDIA memory profiles, the NVIDIA budget above, AMD end-to-end in the streaming graph, Jetson cross-build |

## Feature ownership

"M" is the milestone that delivers the feature on AMD. "Have" means today's AMD
CLI already does it, and cutover must keep it.

| Feature | AMD today | M |
| --- | --- | --- |
| Recorded stereo sources: chapters, playlists, trims, mixed rate and resolution | Have | 5 moves decode into the graph |
| Stitching from saved calibration: three blend modes, high bit depth, compact workspace | Have | 5 |
| Detector FP32 and FP16, tiled inference, hockey roles | Have | 6 |
| Detector BF16 and INT8, INT8 preparation | Refused | 9, if MIGraphX can |
| Field mask | Have | 6 |
| Geometric tracking | Have | 6 |
| Camera policy | Have | 6 |
| Rink framing: anticipation, goal framing, adaptive zoom | Missing | 6, with `vpplaytracker` |
| Telemetry (DriveGPT database), telemetry-backed seek history | Refused | 6, with `vpplaytracker` |
| Program crop, tone, saved scoreboard overlay, scoreboard camera | Have | 6 |
| Watermark on Program, stitched preview and stitched archive | Missing | 6 and 7 |
| Program, 4K and mobile archives, audio, managed publication | Have | 7 |
| Stitched archive | Missing | 7 |
| Encoded rink map overlay | Have | 7 |
| Program preview with player boxes, normal-speed playback, pause, local seek | Have | 8 |
| Source and Stitched preview channels, Play and Rink diagnostics, preview mini-map | Missing | 8 |
| Runtime property controls, live rotation, Pipeline tab | Missing | 8 |
| Automatic calibration, stitching calibration mode, reframe | Missing | 9a |
| Timed rink mask, ice-mask review | Review only | 9b |
| Stitching experiments, player frame scan, match editor | Refused | 9c |
| Interactive scoreboard selection and proposals | Missing | 9d |
| Player analytics: pose, jersey, action, team, and their overlays | Refused | 10 |
| Appearance tracking | Refused | 10 |
| Browser preview and WebRTC | Missing | 11 |
| Exported jobs, `hstream-web-job`, distributed GPU stages | Missing or fenced | 11 |
| Highlights, Camera Experiments, source camera player | Disabled | 11 |
| RTMP, RTSP and YouTube outputs; USB and RTSP live inputs | Missing | 11 |
| AMD package and installed runtime layout | Missing | 8 |
| CSI capture | Jetson only | Not applicable |

Sample elements with no product path are out of scope: `nvdsanalytics`,
`nvmsgconv`, `nvmsgbroker`, `nvdewarper`, `nvspot`, `nvaisle`, `nvbboxfilter`,
`nvsegvisual`, `nvinferserver`, `nvinferaudio`, `nvmultistreamtiler`,
`nvdsosd`. `configs/ds_hockey_app_config.yaml` disables each; the packaged
sample `configs/deepstream/deepstream_app_config.txt` enables tiler and OSD.
Configuration that asks for one on AMD is refused by name.

## Milestones

Stacked PRs. The legacy AMD CLI stays the ROCm CLI and stays tested until
cutover.

1. **Runtime discovery.** Done: the CLI selects the private VA runtime and
   MIGraphX core itself.
   **1b. Build isolation:** `--platform_suffix=rocm`, an explicit plugin
   staging list, the target-kind lint.
2. **`hm::batch`.** NVIDIA alias headers, the AMD shared library (metadata,
   surface, allocator, pool, events and queries), the shape test, the behaviour
   suite on both backends, the inventory lint. No consumers.
3. **Portable foundations.** The libraries plugins sit on, `gst_cc_plugin`'s
   portable mode, the four kernels, the conversion kernels and the NPP
   equivalents.
4. **AMD edge elements,** each with its conformance suite: the converter in
   three modes, the batcher and unbatcher. Proven in a small graph: decode,
   convert, batch, unbatch, convert, encode.
5. **Streaming skeleton.** A first-party AMD streaming application and graph
   builders, with the videoprep base and `hmstitcher` as the first
   single-source plugin: decode, convert, batch, stitch, fake sink.
6. **The Program path, one element per PR:** `hminfer`, field mask, `hmtracker`,
   `vpplaytracker` (telemetry and rink framing arrive here), `playcropper`.
7. **Outputs.** Archives, audio, publication, watermark, encoded rink map.
8. **Preview and control,** then the **cutover gate**: every "Have" row passes
   in the streaming application; `amd_program_lifecycle_test` and the
   `HSTREAM_UI_E2E_AMD_*` cases run against it; the fps floor holds; an AMD
   package installs and runs. The streaming CLI then becomes the ROCm CLI.
9. **Calibration family,** as separate deliveries a to d above.
10. **Analytics and appearance tracking.**
11. **Browser preview, jobs, Highlights, Camera Experiments, live I/O.** The
    browser overlay painter needs GL to GPU, which EGL DMA-BUF import does not
    give; a linear GBM render target imported like a VA surface is spiked
    before this milestone is committed.
12. **Retire the old AMD path.** Its VA fixes stay: `EncodedColorimetry`,
    render-node selection, the unused-stream valves.

## Risks and known limits

- **Application parity is per feature.** Under the licensing limit there is no
  single program compiled twice. The risk is the same lag that exists today,
  held in check by the capability table, the feature table above and shared
  first-party libraries.
- **MIGraphX and Mesa.** On ROCm 6.4.1 the GPU module's LLVM collides with
  Mesa's; the private core fixes it and milestone 1 selects it. MIGraphX 2.19
  built without MLIR exports no LLVM symbols and passes the interop tests
  unpatched. The interop test only creates the target; it should compile a
  model.
- **Memory.** By arithmetic, 6 to 7 GB at pools of one, 10 to 13 GB with every
  archive and analytics. 8 GB is marginal; 16 GB fits. No AMD GPU memory figure
  has been measured. Measure at milestone 5.
- **The Radeon 780M** ran the current path at about 2 fps. It is a build host.
- **Tracker parity is functional.** AMD tracks will not match NvDCF's.
- **Precision modes** may not exist on the AMD stack.
- **Jetson is only built** in the gates, while its EGL paths sit in plugins
  being single-sourced. The rename gate covers `--config=jetson` objects; a
  Jetson hardware run is added for the plugin PRs that touch those paths.
- **`CalibrationFailure` classifies by CUDA and SDK log text.** AMD failures
  need their own patterns when calibration arrives at milestone 9.
- **Web.** The workflow kernel hard-codes NVIDIA GPU stages and is mirrored in
  HockeyMONWeb, and the precision catalogue is in the generated contract.
  Milestones 9 and 11 owe companion PRs there.

## Alternatives considered

- **Keep adding features to the AMD application as it is.** Every feature is
  written twice. This design keeps a separate AMD application layer, forced by
  licensing, but moves the feature code into plugins and libraries that build
  for both.
- **A new accessor API over both backends.** Cleaner in isolation. It rewrites
  1,737 NVIDIA uses semantically, each a regression risk, for no gain in AMD
  capability. The alias layer leaves room to evolve the API behind its names.
- **Stand-in headers that reuse NVIDIA's type names on AMD.** Fewest edits. It
  puts NVIDIA's identifiers into first-party AMD headers. Rejected.
- **Compile the NVIDIA application for AMD.** The first draft of this design.
  It would compile 62 NVIDIA-tagged files into an AMD build.

## Open questions for the owner

1. **May NVIDIA-tagged files be built for AMD?** This design assumes not. If
   they may, the AMD graph builders in Decision 4 become thin wrappers over the
   existing ones, and milestones 7 to 11 shrink considerably.
2. **Which appearance model may AMD use?** The ReID model is NVIDIA's
   ReIdentificationNet under NVIDIA's terms, and team affiliation uses it too.
   This design assumes AMD needs a differently licensed model.

## Review record

Round 1: seven reviewers (five Claude agents, two Codex), all "agree with
changes". What changed in response:

- Import VA frames in the converter, not the batcher; three converter modes;
  new conversion kernels; `PreviewTexture.cu` stays NVIDIA-only.
- The batcher and unbatcher contract is written down and tested by
  conformance suites, including the events and fields the first draft omitted.
- `hm::batch` on AMD is one shared library with a behaviour suite; function
  references instead of forwarders; explicit homes for what cannot be renamed.
- The contract is a measured inventory: 262 names, not "about seventy".
- "NVIDIA object code is unchanged" became an object-file comparison.
- Build rules: three target kinds, bottom-up fences, a platform suffix.
- A feature table, a cutover gate that keeps what AMD has today, and a
  reordered plan with the streaming skeleton before plugin ports.
- Tolerances are executable, and telemetry replay is 0.02 pixels, not exact.
- The application layer was redesigned around the NVIDIA-tagged files.
