# One pipeline for NVIDIA and AMD

**Status: proposed.** Nothing in this document is implemented. `docs/amd-gpu.md`
describes what the ROCm build does today.

## What we want

`--config=rocm` builds the same plugins, assembles the same application graph and
offers the same features as the CUDA build. NVIDIA behaviour, performance and
features do not change along the way.

Three limits:

- A feature is anything reachable from the shipped configs, CLI flags, the
  desktop UI or the web workspace. The dormant deepstream-app sample elements
  (`nvdsanalytics`, `nvmsgconv`, `nvmsgbroker`, `nvdewarper`, `nvspot`,
  `nvaisle`, `nvbboxfilter`, `nvsegvisual`, `nvinferserver`, `nvinferaudio`,
  CSI capture, `nvmultistreamtiler`, `nvdsosd`) are not product features.
  `configs/ds_hockey_app_config.yaml` disables every one of them. They compile
  out on AMD.
- Output is equivalent, not bit-identical. The vendors have different decoders,
  inference runtimes and trackers. Each stage gets a stated tolerance; see
  [Equivalence](#equivalence-and-validation).
- No NVIDIA header, source or binary is part of an AMD build, and no HIP handle
  reaches an NVIDIA library. `src/libs/gpu/Runtime.h` already states this rule.

## Where we are

Measured on master at `cd0633469`.

| | NVIDIA | AMD today |
| --- | --- | --- |
| Application | `PipelineApp.cpp` (10,555 lines), `deepstream_app.cpp` (2,990), `configurator.cpp` (10,580), `apps-common` (44,025) | `AmdPipelineApp.cpp` (886) |
| Graph | One streaming GStreamer pipeline with tees, preview routes, WebRTC and calibration graphs | An application loop that pushes one stereo pair at a time through six thin elements (`gst-amd-program`, 861 lines) |
| Our plugins | `gst-videoprep` (14,608), `gst-dsxvideoconvert` (3,696), `gst-playtracker` (1,998), `gst-player-analytics` (1,487), `gst-fieldmask` (973), `gst-rink-map` (507): 23,269 lines, 993 DeepStream references | `hmamdstitch`, `hmamdinfer`, `hmrinkfilter`, `hmobjecttrack`, `hmcameratrack`, `hmamdcrop` |
| Kernels | CUDA-only: `cudaHighBitStitch.cu`, `cudaPlayCropper.cu`, `ScoreboardCuda.cu`, `cudaDrawText.cu`, `PreviewTexture.cu` | Nine kernels already build for both through `gpu_library` |

The gap is structural. Every product feature lives in the large application and
its plugins. The AMD build has a second, small application that reimplements the
Program path and rejects the rest in `AmdProgramAdmission`. Adding features to
the small one, one at a time, is how it fell behind: telemetry, preview
channels, seek history, calibration graphs, WebRTC, analytics, Highlights and
Camera Experiments are all missing or refused.

The DeepStream surface our own code touches is bounded:

- Types and calls: batch, frame, object, user and display metadata, the
  batched surface, and about twenty functions (acquire/add/remove metadata,
  create/destroy/copy surfaces, `NvBufSurfTransform`, the buffer pool).
- About fifty struct members, led by `rect_params` (243 uses), `source_id`
  (217), `pitch` (191), `surfaceList` (136), `confidence` (119).
- Events, queries and messages from the SDK helper library: stream-EOS,
  pad-added and pad-deleted events, the batch-size query and the force-EOS
  message, about three uses each. Also latency measurement and user-metadata
  type registration. These are part of the `hm::batch` contract below.
- 19 places map a `GstBuffer` to a batched surface. 59 `memory:NVMM` literals.
- In the applications, about 300 real SDK-type references, half of them in ten
  files. Most `NvDs*` names there are our own structs inherited from the sample
  app (`NvDsConfig`, `NvDsSrcBin`), not SDK types.
- NPP: three functions. TensorRT outside the nvinfer parser: five files.
- SDK element names are macros in one header, `apps-common/deepstream_config.h`.

## Decisions

### 1. `hm::batch`: one name for batched frames and their metadata

A new library, `src/libs/batch/`, namespace `hm::batch`, selected per backend at
compile time the way `gpu/Runtime.h` is.

On NVIDIA it is aliases and inline forwarders, nothing else:

```cpp
namespace hm::batch {
using Surface = ::NvBufSurface;
using SurfaceParams = ::NvBufSurfaceParams;
using Meta = ::NvDsBatchMeta;
using FrameMeta = ::NvDsFrameMeta;
using ObjectMeta = ::NvDsObjectMeta;
using UserMeta = ::NvDsUserMeta;
using DisplayMeta = ::NvDsDisplayMeta;
inline Meta* meta(GstBuffer* buffer) { return gst_buffer_get_nvds_batch_meta(buffer); }
inline ObjectMeta* acquire_object(Meta* meta) { return nvds_acquire_obj_meta_from_pool(meta); }
inline constexpr char kMemoryFeature[] = "memory:NVMM";
}
```

On AMD the same names are first-party structs and functions written here. They
expose the members and calls our code uses, with the same names, so one source
file compiles for both.

Migration is a rename: `NvDsFrameMeta*` becomes `hm::batch::FrameMeta*`,
`nvds_add_obj_meta_to_frame` becomes `hm::batch::add_object`. Member access is
untouched. Because the NVIDIA side is `using` declarations and `inline`
forwarders, the NVIDIA object code is the same before and after, and the
compiler checks every site. That is the point of doing it this way: the rename
cannot change NVIDIA behaviour.

Two exceptions are real code changes, both small:

- **Buffer mapping.** The 19 sites that call `gst_buffer_map` and cast to
  `NvBufSurface*` use `hm::batch::SurfaceMap`, an RAII guard that does exactly
  that on NVIDIA.
- **Caps strings.** The 59 `memory:NVMM` literals use `hm::batch::kMemoryFeature`.

A contract test, built on both backends, touches every member and function in
the contract. The AMD structs cannot drift from what the code uses without
failing it. A second test fails the build if a migrated directory names a
DeepStream type directly.

### 2. AMD memory model

Two kinds of video memory on AMD:

- **VA surfaces as linear DMA-BUF**, at the edges: from the decoder, to the
  encoder and the display. This is what the tested `VaHipFrame`,
  `VaVideoReader`, `VaOutputPool` and `VaProgramSink` already use.
- **HIP device memory** for everything in between. A new allocator and buffer
  pool in `src/libs/batch/` hold an `hm::batch::Surface` with HIP pointers.
  `gst_buffer_map` returns that struct, exactly as NVMM returns `NvBufSurface`.

The batching element converts once. It imports each decoded VA frame into HIP
and emits one buffer whose memory presents the N frames as one batched surface.
The memory owns the imports and pins the decoder buffers. Decoder surfaces are
read-only downstream, so no VA consumer waits on a HIP stream. Every element
after the batcher sees one memory type, as on NVIDIA.

At the output edge `hmvideoconvert` renders from HIP memory into VA surfaces
from `VaOutputPool` and calls `VaHipFrame::Complete()` before the encoder or
display takes the buffer. That is the write path `hmamdcrop` uses today.

CPU access (`NvBufSurfaceMap`, `SyncForCpu`) becomes a staged device-to-host
copy on AMD. It is used only where NVIDIA already reads back: tests, saved
stills, the INT8 sampler and scoreboard snapshots. No new readback enters a
steady-state video path.

### 3. AMD elements at the positions NVIDIA's SDK occupies

Our plugins become single-source. NVIDIA's closed elements cannot be built for
AMD, so AMD gets first-party elements in the same graph positions, with the
same pad caps contract and the property names the application sets.

| Position | NVIDIA | AMD |
| --- | --- | --- |
| Decode | `nvv4l2decoder` | `vah264dec`/`vah265dec` + `vapostproc` from the private VA build |
| Batch / unbatch | `hstreamlosslessmux`, `hstreambatchdemux` (patched NVIDIA source) | New implementations registered under the same two factory names |
| Inference | `nvinfer` (+ `nvdspreprocess` for tiles) | `hminfer`: reads the same inference YAML through `ProgramDetectorSettings`, runs `HipDetector`, writes object metadata; tiles are its batch-two mode |
| Tracker | `nvtracker` (NvDCF) | `hmtracker`: `tracking/NativeTracker` |
| Convert / scale | `nvvideoconvert`, `dsxvideoconvert` | `hmvideoconvert`: shared HIP kernels into VA surfaces |
| Encode | `nvv4l2h264enc`, `nvv4l2h265enc` | `vah264enc`, `vah265enc` |
| Preview sink | `hmgpupreviewsink` over CUDA/GL interop | The same element over EGL DMA-BUF import, as `VaProgramSink` does today |

The AMD batcher is written from scratch against the documented contract in
`docs/lossless-streammux.md`: exact rendezvous, no deadline, sequence metadata,
cancellation, EOS. It does not derive from the NVIDIA source or its patches.

Everything else in the graph is ours and builds from one source: `hmstitcher`,
`dsfieldmask`, `hmplayeranalytics`, `vpplaytracker`, `playcropper`,
`hmrinkmap`, `hmpreviewisolation`. Element names stay the same on both backends.
A given build loads one backend's plugins, so names never collide, and configs,
the Pipeline tab, `RuntimePropertyAllowlist.h` and the web contract keep
working. Only the SDK substitutes carry new names.

Once a single-source element is qualified on AMD it replaces its twin:
`dsfieldmask` for `hmrinkfilter`, `vpplaytracker` for `hmcameratrack`,
`playcropper` for `hmamdcrop`, `hmstitcher` for `hmamdstitch`. `hminfer` and
`hmtracker` are the existing `hmamdinfer` and `hmobjecttrack` stages rehoused to
read and write `hm::batch` metadata.

### 4. One application

`PipelineApp`, `deepstream_app.cpp`, `configurator.cpp` and `apps-common` build
for both backends. The element-name macros select the AMD names. The
out-of-scope sample elements and their config parsing compile out under
`HSTREAM_USE_HIP`.

`AmdPipelineApp`, `AmdProgramGraph`, `AmdProgramProcessor` and `gst-amd-program`
stay until the unified pipeline passes Program qualification on AMD. During
bring-up the unified pipeline is a separate ROCm target,
`//src/apps/hstream-cli:hstream-cli-unified`. `make perf-rocm` and the desktop
keep launching today's CLI. At cutover the targets swap, and the old path is
deleted in the last milestone. The AMD build works at every commit.

### 5. Kernels

- Move the five CUDA-only kernels to `gpu_library` so they build with HIP.
- NPP has no AMD equivalent. NVIDIA keeps calling NPP. AMD gets HIP kernels
  for resize and affine warp with the same sampling rules, checked against NPP
  output on the same inputs. They go in `src/libs/gpu/`.
- `NvBufSurfTransform` on AMD maps to the same HIP conversion and resampling
  kernels (`gpu/ConvertImage`, `program/ProgramGpu`).
- A kernel needed by `hm-cupano` or `jetson-utils` goes there and is pinned
  here, following the existing HIP paths in both.
- `src/libs/kmeans` and `src/libs/k-means` have no dependents and are out of
  scope.

### 6. Inference, tracking and analytics runtimes

- **Detector.** MIGraphX through `HipDetector` and `MigraphxCache`, as today.
  FP32 and FP16 are qualified. BF16 and INT8 on MIGraphX are unverified; until
  qualified they fail startup with a clear message, as they do now.
- **Player analytics.** `player_analytics/runtime` gets a MIGraphX session
  beside its TensorRT one. Pre- and post-processing kernels are already shared.
- **Tracker appearance model.** NvDCF's default ReID model is a TAO ETLT file
  that only TensorRT loads. AMD uses the ONNX alternative that
  `src/libs/tracker_reid/` already names, run through MIGraphX inside
  `hmtracker`.

## Build and naming

- Plugin targets drop `cuda_dependencies()` as they become single-source.
  Backend-specific files exist only inside `src/libs/batch/` and the AMD SDK
  substitutes, chosen with `select({"//:use_hip": ...})`.
- `hstreamamdprogram` and its six factories are removed at cutover.
- The private VA runtime and MIGraphX are located by the binaries at startup.
  No wrapper script. This is independent of the rest and lands first.

## Equivalence and validation

Per stage, same decoded input on both backends:

| Stage | Tolerance |
| --- | --- |
| Colour conversion, stitch, crop, tone, overlays | Same kernel source. Absolute difference at most 2/255 on at least 99.9% of pixels |
| Detector | Matched boxes IoU at least 0.95, confidence within 0.02. Today's AMD FP16 against CPU FP32 measures 0.9534 and 0.0113 |
| Tracker | Not comparable box for box with NvDCF. Gate on identity switches and fragmentation against a labelled fixture; threshold set when the fixture exists |
| Telemetry | Identical schema. A database recorded on AMD replays through `playtracker_replay` to the recorded camera trajectory exactly, the rule NVIDIA meets |
| Archives | Same dimensions, frame count, timestamps and colour tags |

Every PR in the stack:

- Builds and passes tests on CUDA x86_64 and on ROCm.
- Runs a Program end-to-end check on real hardware for both. `ripper` has an
  RTX 3060 Ti with DeepStream 9.2 and an RX 9060 XT with ROCm 6.4.1 in one
  machine, on the shared checkout.
- Builds for Jetson on `stubby` when it touches code Jetson compiles.
- Records the NVIDIA and AMD results in the PR, per the lock-step rule in
  `AGENTS.md`.

`docs/amd-gpu.md` gains a feature-by-backend matrix that each milestone updates.

## Milestones

Stacked PRs. Each leaves both backends building, passing and releasable.

1. **Runtime discovery.** Binaries find the private VA runtime and MIGraphX
   themselves.
2. **`hm::batch`.** The layer, the AMD allocator and pool, and the contract
   tests. No consumers.
3. **Portable kernels.** The five CUDA-only kernels and the NPP equivalents,
   with cross-backend image tests.
4. **Single-source plugins**, one PR each, in pipeline order of risk:
   `dsfieldmask`; `gst-playtracker` with `vpplaytracker`; `playcropper`; the
   `videoprep` base with `hmstitcher`; `hmrinkmap`; `hmplayeranalytics`.
5. **AMD SDK substitutes.** Batcher and unbatcher, `hminfer`, `hmtracker`,
   `hmvideoconvert`.
6. **Unified application, walking skeleton.** `hstream-cli-unified` runs
   decode, batch, stitch, infer, field mask, track, play tracker, crop and a
   fake sink on AMD. Telemetry works here.
7. **Outputs.** Program, 4K, mobile and stitched archives, audio, publication.
8. **Preview and control.** Render, embedded desktop preview, all preview
   channels and overlays, runtime commands, seek. Cutover: the unified CLI
   becomes the ROCm CLI.
9. **Calibration and the rest of the graph family.** Stitching calibration,
   experiments, timed rink mask, INT8 sampling, player frame scan, scoreboard
   selection and camera, rink map, tiled inference, hockey roles.
10. **Analytics and appearance tracking** on MIGraphX.
11. **Browser preview, jobs, Highlights, Camera Experiments.**
12. **Retire the old AMD path.** Packaging, docs.

## Risks and known limits

- **MIGraphX and Mesa in one process.** `docs/amd-gpu.md` records that the
  MIGraphX GPU module exports LLVM symbols that collide with Mesa's. The fix is
  a patched private MIGraphX core, qualified only for ROCm 6.4.1. The unified
  pipeline puts inference, VA and GL in one process on every run with preview.
  ROCm 10.2 needs the same qualification before milestone 8.
- **hm-cupano on HIP.** The NVIDIA stitcher uses fused RGB10A2 remap, borrowed
  canvases and three blend modes. Whether the HIP build covers all of it is
  unverified and is the first thing milestone 4's stitcher PR checks.
- **Memory.** The 9060 XT has 16 GB; the NVIDIA floor is 8 GB with the compact
  profile. The AMD pools follow the same `runtime.gpu_memory_profile` policy.
  The Radeon 780M ran the current AMD path at about 2 fps; it is a build host,
  not a performance target.
- **Tracker parity is functional.** AMD tracks will not match NvDCF's.
- **Precision modes.** BF16 and INT8 may not exist on the AMD stack. If
  MIGraphX cannot provide them, the Detection tab offers what the backend has
  and says why.
- **GL interop.** `docs/amd-gpu.md` records that the current AMD stack rejects
  HIP texture registration. Preview goes through EGL DMA-BUF import instead.
- **Size.** About 1,700 call sites and five new AMD elements. The rename half
  is mechanical and compiler-checked; the element half is new code against
  contracts the NVIDIA elements already define.

## Alternatives considered

- **Keep growing the AMD application.** No architectural change, and it is
  what produced the gap. Every feature is written twice and the second copy
  lags.
- **A new accessor API over both backends** (`frame.objects()`,
  `object.rect()`). Cleaner in isolation. It rewrites 1,700 NVIDIA call sites
  semantically, so every one is a regression risk and a review burden, for no
  gain in AMD capability. The alias layer leaves room to evolve the API later
  behind the same names.
- **Compile the plugins against stand-in headers that reuse NVIDIA's type
  names on AMD.** Fewest edits. It puts NVIDIA's identifiers into first-party
  AMD headers and blurs which SDK a file is written against. Rejected.

## Questions for review

1. Is aliasing on NVIDIA and mirroring member names on AMD acceptable, or does
   mirroring the shape of DeepStream's metadata on AMD create a maintenance or
   licensing problem that a different shape would avoid?
2. Is converting VA to HIP once at the batcher correct for lifetime, fencing
   and the linear-layout requirement, including seek, flush and chapter change?
3. Does keeping factory names identical across backends break anything that
   inspects the plugin registry, packaging or the web contract?
4. Is the milestone order right? In particular, should the walking skeleton
   come before porting every plugin, to prove the layer end to end sooner?
5. What in the NVIDIA path does this risk that the per-PR hardware check would
   not catch?
