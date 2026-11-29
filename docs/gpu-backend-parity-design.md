# One pipeline for NVIDIA and AMD

**Status: proposed.** Nothing in this document is implemented except milestone
1. `docs/amd-gpu.md` describes what the ROCm build does today. This is revision
3, after two review rounds; see [Review record](#review-record). The testable
detail is in `docs/gpu-backend-element-contracts.md`, and every count below
comes from `docs/gpu-backend-batch-contract.md`, which a script generates.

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
- **No file marked `LicenseRef-NvidiaProprietary` is compiled into or shipped
  with an AMD build.** `LICENSING.md` says such files may need an express
  NVIDIA licence.

The fourth limit needs care, because the tag is the only thing a build can
check and it does not track where code came from:

- 62 source files carry it, 18,980 lines: `deepstream_source_bin.cpp` (5,572),
  `deepstream_sink_bin.cpp` (2,401), the config model and parsers,
  `deepstream_app.h`, the GIE, tracker and OSD bins, `WebRtcSignaling.cpp` and
  the `dsfieldmask` element shell.
- Four config files carry it, among them `configs/ds_hockey_app_config.yaml`,
  which the ROCm CLI already ships as data. That is an existing exception.
  Milestone 5 removes it.
- Tagged files contain code written here. `WebRtcSignaling.cpp` was created in
  this repository from code moved out of the sink bin, and the source bin
  nearly tripled here, including the playlist frame barrier.
- Untagged files contain sample-derived code. `deepstream_app.cpp` has no
  notice and still has the sample's `create_common_elements`.

So the limit as enforced is "the tag", and the plan below is the conservative
reading: the AMD build uses no tagged file and takes no code out of one. That
plan needs no answer from the owner to proceed. Each of the
[three open questions](#open-questions-for-the-owner) removes work if the
answer is yes.

## Where we are

Measured on master at `cd0633469` by `scripts/batch_contract_inventory.py`.
Lines are `wc -l` over C, C++ and CUDA sources and headers, tests excluded.

| | NVIDIA | AMD today |
| --- | --- | --- |
| Application | `PipelineApp.cpp` (10,555 lines), `configurator.cpp` (10,580), `deepstream_app.cpp` (2,990), plus `apps-common` | `AmdPipelineApp.cpp` (886) over first-party source, sink and config libraries |
| Graph | One streaming GStreamer pipeline with tees, preview routes, WebRTC and calibration graphs | A loop that pushes one stereo pair at a time through six thin elements (`gst-amd-program`, 861 lines) |
| Our plugins | `gst-videoprep` (14,020), `gst-dsxvideoconvert` (2,630), `gst-playtracker` (1,998), `gst-player-analytics` (1,487), `gst-fieldmask` (973), `gst-rink-map` (507) | `hmamdstitch`, `hmamdinfer`, `hmrinkfilter`, `hmobjecttrack`, `hmcameratrack`, `hmamdcrop` |
| Kernels | CUDA-only: `cudaHighBitStitch.cu`, `cudaPlayCropper.cu`, `ScoreboardCuda.cu`, `cudaDrawText.cu`, `PreviewTexture.cu` | Nine `gpu_library` targets already build for both |

The AMD port began on 2026-10-23, after telemetry, Camera Experiments,
analytics, Highlights and WebRTC already existed on NVIDIA. Features added since
(tiled inference, hockey roles, scoreboard camera) landed on both. So the gap is
a backlog that was never ported, sitting behind a second application that
rejects it in `AmdProgramAdmission`. What would close it structurally is having
the feature code compile for both backends instead of being written twice.

How the application divides under the fourth limit:

| Directory | Free of tagged files | Includes a tagged header | Tagged |
| --- | ---: | ---: | ---: |
| `src/apps/apps-common` | 10,063 | 3,149 | 17,338 |
| `src/apps/hstream-cli` | 7,235 | 27,631 | 1,143 |

"Includes a tagged header" is 20 files that are untagged but cannot be compiled
for AMD as they are, because they include a tagged header directly or through
another header. `PipelineApp.cpp`, `configurator.cpp` and `deepstream_app.cpp`
are 24,125 of those lines. No plugin element and no library is in that state:
all twenty are application code, one of them a plugin's test program.

The DeepStream surface that portable code touches:

| Tier | Files | Distinct SDK names | Uses |
| --- | ---: | ---: | ---: |
| Portable: must go through `hm::batch` | 81 | 131 (38 types, 43 functions, 11 macros, 39 enumerators) | 903 |
| Includes a tagged header | 10 | 70 | 222 |
| NVIDIA-tagged | 17 | 50 | 126 |
| NVIDIA's side of a seam, and SDK-driving directories | 7 | 122 | 272 |
| Unbuilt sources | 7 | 73 | 180 |
| Tests, fixtures, benchmarks | 47 | 82 | 837 |

The portable tier is the contract. Revision 2 said 262 names; that count
included sources no target builds, NVIDIA's side of the converter,
`deepstream_app.cpp`, and words that were not names.

Other measured facts the design depends on:

- 20 casts to `NvBufSurface*` outside tests. `memory:NVMM` is in 93 string
  literals, 53 of them outside tests; 51 of the 93 are part of a longer literal
  such as a caps string.
- NPP: two functions (`nppiResize_8u_C4R_Ctx`, `nppiWarpAffineBack_8u_C4R_Ctx`).
  TensorRT outside the nvinfer parser: five files.
- Fifteen files outside `deepstream_config.h` name an NVIDIA element as a
  literal, among them Highlights, Camera Experiments and `WebPreviewTarget`.
- Both backends write `bazel-out/k8-opt` today, and the CLI stages every
  `libgst*.so` it finds under `bazel-bin/src/gst-plugins`.

## Decisions

### 1. `hm::batch`: one name for batched frames and their metadata

A new library, `src/libs/batch/`, namespace `hm::batch`. BUILD selects one
backend's headers and sets a define; any other combination is an `#error`.

**On NVIDIA** it is aliases and references to the SDK's own entities, and it is
header-only:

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

A function reference is the SDK function: a direct call in optimised builds,
and the same address when code takes it. A type alias keeps mangled names. The
memory feature is a macro because 51 uses concatenate it into a longer
literal.

**On AMD** the same names are first-party structs, enums and functions written
here. Structs expose the members our code uses, in the same order where code
initialises positionally. Enums are distinct types, because code specialises
templates on them. A member missing on AMD is a compile error there; adding it
also adds it to the shape test, so NVIDIA is checked for the same member and
type.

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
- A surface transform, the counterpart of `NvBufSurfTransform`: scale, crop,
  flip and format change between two surfaces. The converter's surface path
  and videoprep call it.
- Macros that expand to code. `PROP_NVBUF_MEMORY_TYPE_INSTALL` and
  `PROP_INTERPOLATION_METHOD_INSTALL` install GObject properties, and
  `GET_DEFAULT_MEM_TYPE` picks a default: each becomes a function in the
  layer, with the same property names and the AMD memory types.
- The pool's configuration keys and the `nvbuf-memory-type` caps field, as
  named constants.
- `nvds_set_input_system_timestamp` and its output counterpart, which the
  latency measurement uses: no-ops on AMD until latency measurement is ported.
- The SDK's dummy-metadata sample left in `CustomAlgorithmBase.cpp` under
  `#ifdef HAS_NVDS_CUSTOMUSERMETA`. It stays behind that define, which the AMD
  build never sets.

**Behaviour, not only shape.** On AMD `hm::batch` is one shared library.
Plugins are separate `.so` files that link first-party code statically, so a
static library would give each its own metadata type and registry;
`DecodedFrameSequenceMeta.cpp` already works around exactly that. What the AMD
implementation must do is section 1 and 2 of the contracts document: ownership
and deep copy, what `tee` shares, object parents, locks, pools, the registry,
descriptors and shutdown order.

Packaging the shared library:

- Its implementation is a private static library linked only into it. A test
  fails if any plugin defines an `hm::batch` symbol.
- It has a SONAME. Bazel sets none by default, and two copies under different
  names would load side by side.
- Each plugin's `plugin_init` checks an ABI stamp against the library's.
- The CLI stages plugins as symlinks, which breaks their `$ORIGIN` RUNPATH,
  and `gst-plugin-scanner` blacklists what it cannot load. The library's
  directory goes on `LD_LIBRARY_PATH` before the registry scan, through the
  helper milestone 1 added.

Three tests enforce the contract:

- A **shape test**: one table of types, members, enumerators and constants,
  `static_assert` on each, built as an ordinary `cc_test` in each backend's
  suite.
- A **behaviour suite**: the contracts document, written once against
  `hm::batch` and run against real DeepStream on NVIDIA and against the AMD
  implementation.
- A **lint**, modelled on `no_python_runtime_test`: a file in a migrated
  directory may not name an SDK identifier from the inventory. The name list
  is committed, so the lint runs on a host with no SDK headers.

**Migration is generated and checked.** A committed script performs the
rename. It does not touch string literals: about forty in portable code name
SDK identifiers in bus errors and element metadata, and those are edited by
hand in separate commits. Rename commits are pure text substitution: no
reformatting, every hunk keeps its line count, and they are separate from the
surface-primitive, caps and `#if` edits. The claim that NVIDIA is unaffected is
then checked, not asserted; see [per-PR gates](#per-pr-gates).

### 2. AMD memory model

Two kinds of video memory on AMD:

- **VA surfaces as linear DMA-BUF** at the edges: from the decoder, to the
  encoder and the display.
- **HIP device memory** in between, from a first-party allocator and pool in
  `src/libs/batch/`. `gst_buffer_map` returns an `hm::batch::Surface`, as NVMM
  returns `NvBufSurface`. A batch is N independent entries that may differ in
  size; pitch is a multiple of four; colorimetry comes from caps. The allocator
  implements `mem_copy`, because GStreamer's default would copy only the
  descriptor.

Nothing on the video path allocates or frees device memory per frame, because
`hipFree` waits for the whole device. That has two consequences:

- HIP memory is pooled, and a consumer that shares a pooled buffer's memory
  pins the buffer with `GstParentBufferMeta`, or GStreamer's pool discards it.
- VA imports are cached. `VaHipFrame` imports a surface for one use and frees
  the import afterwards, which is a `hipFree` per camera frame and per sink
  frame. The converter keeps one import per pooled VA surface instead, stored
  on the surface's `GstMemory` and destroyed with it. This is a new object,
  and qualifying it gates milestone 4. The contracts document has its rules
  and its fallback.

**The converter imports, not the batcher.** The VA frame is imported inside the
element that consumes it. That element is the converter at the decode
position, in front of the batcher. The batcher is then a zero-copy aggregator
of HIP memory, like NVIDIA's. Source taps for the Source preview channels sit
before the converter, on VA surfaces, as NVIDIA's sit on decoder surfaces; they
never pin a HIP pool.

**Completion rule**, the one videoprep already follows on NVIDIA: an element
releases its reference to an input buffer only after every GPU operation it
queued on that buffer has completed. The shared videoprep completion fence
enforces it for the stitcher, play tracker and cropper.

**Bounds.** Every pool has a maximum, taken from the properties that already
carry it on NVIDIA and resolved from the baseline. The VA pool that feeds the
converter is bounded through the converter's allocation reply. A tap never
holds a producer's only buffer. Acquisition from an exhausted pool waits, and
the wait ends on a returned buffer, a flush or shutdown.

**Shutdown and seek** follow one order: stop admission, wake everything that
waits, retire workers, complete GPU work, release storage. The contracts
document states each step and the cases that test it.

### 3. AMD elements at the positions NVIDIA's SDK occupies

Our plugins become single-source. NVIDIA's closed elements cannot be built for
AMD, so AMD gets first-party elements in the same graph positions.

| Position | NVIDIA | AMD |
| --- | --- | --- |
| Decode | `nvv4l2decoder` | `vah264dec`/`vah265dec` + `vapostproc` from the private VA build, selected per render node as `VaElement` does |
| Convert / scale | `nvvideoconvert`, or `dsxvideoconvert` | `dsxvideoconvert` with a HIP/VA backend, in three modes |
| Batch | `hstreamlosslessmux`; SDK `nvstreammux` in one place | A new first-party aggregator registered as `hstreamlosslessmux` |
| Unbatch | `hstreambatchdemux`, in the stitched-archive branch only | None. The converter's HIP to VA mode takes a batch of one |
| Inference | `nvinfer`, with ROI tiling | `hminfer`: the same inference YAML through `ProgramDetectorSettings`, `HipDetector`, object metadata out; tiles are its batch-two mode |
| Tracker | `nvtracker` (NvDCF) | `hmtracker`: `tracking/NativeTracker` |
| Encode | `nvv4l2h264enc`, `nvv4l2h265enc` | `vah264enc`, `vah265enc` |
| Preview sink | `hmgpupreviewsink` over GLX and CUDA/GL interop | The same element over EGL: HIP renders into a VA surface, NV12 or P010, which becomes an `EGLImage`; a GL fence orders the read before the surface returns to its pool |

**The converter.** `dsxvideoconvert` carries an NVIDIA copyright under
Apache-2.0, already has a backend seam and is already a selectable converter.
The seam is narrower than revision 2 said:

- The backend is one concrete class whose header has SDK includes and
  `NvBufSurface` members. That class stays NVIDIA-only.
- HIP to HIP becomes single-source by calling the layer's surface transform.
- VA to HIP and HIP to VA are new element code: pad templates, caps handling
  and pools are NVMM-or-raw today.
- It is a product path on Jetson, where it handles packed 10-bit input. Its
  PRs need a Jetson hardware run with a 10-bit source.

Modes, properties, colorimetry and allocation are in the contracts document.

**The source side.** On NVIDIA the stereo rendezvous, chapter switching and
positioning live in the tagged source bin. AMD keeps what it already has:
`VaStereoVideo` yields exact pairs with a sequence number, and feeds one
`appsrc` per camera. The contracts document states what that guarantees to
the graph, and defines seek by what holds afterwards.

**No unbatcher.** NVIDIA uses `hstreambatchdemux` in one place, the
stitched-archive branch, after the stitcher has reduced the batch to one
frame. No product path splits a multi-frame batch by source. On AMD the HIP
to VA conversion at each sink takes a batch of one and that is where batching
ends.

**Inference and tracking** must reproduce two SDK behaviours. `hminfer` orders
serialized events with buffers, as `nvinfer` does; seek recovery relies on it.
`hmtracker` resets a stream's history on the pad-deleted and pad-added events
the application sends at seek. The fields each writes are in the contracts
document. Tiling is simpler on AMD: `hminfer` submits both tiles as one tensor
and merges them with the shared `detection::MergeTileProposals`. The region
objects and the merge probe in `TiledInference.cpp` exist because `nvinfer` is
closed, and stay NVIDIA-only.

Everything else in the graph is ours and builds from one source: `hmstitcher`,
`vpplaytracker`, `playcropper`, `hmplayeranalytics`, `hmrinkmap`,
`hmpreviewisolation`. Factory names are the same on both backends, as
`hmrinkmap` already is. `RuntimePropertyAllowlist.h` and the Pipeline tab key
on first-party instance names and are unaffected.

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
bin, the config model and `AppCtx` are tagged files, and 30,780 more lines of
application code include them. Under the fourth limit none of that can be the
AMD application. So the two backends share an application at the level of
first-party code, not by compiling one program twice.

**The AMD streaming application is today's AMD application with its frame loop
replaced by a graph.** It is not a new program and not a port of
`PipelineApp.cpp`. `AmdPipelineApp.cpp` already owns first-party sources, audio,
sinks, publication, runtime commands and game ownership, none of which includes
a tagged header. Milestone 5 replaces `AmdProgramGraph`, which pushes one pair
at a time through six elements, with a streaming pipeline built from the
single-source plugins and the AMD elements.

What is shared, and what it costs:

- **Already shareable.** Preview routing and transport (`PreviewRouteGraph`,
  `PreviewRouteOwner`, `SelectedPreviewStream`, `WebRtcEndpoint`,
  `WebPreviewTarget`), progress, publication, paced playback and tiled
  inference include no tagged header and take plain handles and callbacks.
- **Configuration.** `configurator.cpp` is the place that knows the layers and
  the canonical-to-native mapping, and its product is a resolved YAML
  document. It includes tagged headers for two reasons only: enumerator values
  such as `NV_DS_SINK_ENCODE_FILE` on 58 lines, and a 300-line tail that works
  on `NvDsConfig`. Splitting those off makes the configurator the one producer
  for both backends. The AMD application reads the resolved document with a
  first-party reader into its run description. The `Program*Config` resolvers
  become that reader instead of a second set of rules. The enumerator values
  are numbers our YAML schema defines; a first-party header states them, and
  an NVIDIA-only `static_assert` checks them against the SDK-derived ones.
- **The structural YAML.** `configs/ds_hockey_app_config.yaml` is tagged.
  The AMD build gets a first-party structural file with the same schema and
  only the sections AMD uses.
- **Trapped in tagged files.** Sources, playlists and the stereo rendezvous;
  every sink and encoder setup; signalling. AMD has first-party equivalents
  for the first two and needs one for signalling at milestone 11.
- **Welded to tagged types.** Runtime commands, seek and calibration staging
  in `PipelineApp.cpp`, which refers to `AppCtx` about 580 times; graph
  assembly in `deepstream_app.cpp`; the stitcher bin in
  `deepstream_dsfieldmask.cpp`. Where a feature needs this logic on AMD, the
  logic moves into a first-party library that both applications call.

Moving logic out of `PipelineApp.cpp` is the part of this design that can
regress NVIDIA. Each such move:

- Records a scripted NVIDIA session's `HSTREAM_*` transcript before and after:
  start, pause, seek, preview route switch, stop. The two must be equal.
- Keeps the order of backend operations. The seek sequence is spelled out in
  the contracts document so both backends can be checked against it.
- Returns attachment points, such as `RouteTap` values and retained peer
  links, from the backend's graph builder instead of reaching into its bins.

**Backend operations are part of the interface**, because matching pads and
properties does not reproduce them: detector flush recovery, tracker stream
reset, decoder pool retirement before source replacement, encoder
configuration (NVENC and VA disagree on bitrate units, keyframe properties,
profiles and I/O modes), model preparation before graph construction, and
process initialisation (NVIDIA forces the GLX vendor; AMD needs EGL and, on a
host with two GPUs, the AMD render node).

Features inside a plugin's algorithm arrive on AMD when the plugin is
single-source. Complete features mostly do not, because they span the plugin
and the application. Telemetry is the example: `vpplaytracker` writes the
database, but the application supplies detection snapshots
(`deepstream_app.cpp:1297`) and configuration snapshots
(`PipelineApp.cpp:1847`) and finalises the recording
(`deepstream_app.cpp:259`). Each row in [Feature ownership](#feature-ownership)
is delivered with its application half and an end-to-end test, or it is not
delivered.

Rules the AMD application follows from its first streaming build:

- **A fail-closed capability table**, the successor to `AmdProgramAdmission`:
  every feature the backend does not yet deliver is refused at startup by name,
  never silently skipped.
- **A check of where each element came from**, by plugin file and plugin
  name, at construction and whenever an element is added. A host with both
  SDKs must not run NVIDIA elements in an AMD pipeline unnoticed.
- **Configuration values that name factories** resolve through a per-backend
  table or fail startup naming the key. `runtime.video_converter` ships as
  `nvvideoconvert` in the shared baseline.
- **AMD-only settings stay under `runtime.amd`** in the shared baseline, which
  stays byte-identical with HockeyMON's.

During bring-up the streaming application is a separate ROCm target. `make
perf-rocm` and the desktop keep today's CLI; the desktop can already launch an
alternate native CLI through `--backend-runner`, which is how the new one is
qualified before it replaces the old.

### 5. Kernels

- Move four CUDA-only kernels to `gpu_library`: `cudaHighBitStitch`,
  `cudaPlayCropper`, `ScoreboardCuda`, `cudaDrawText`. `gpu_library` gains the
  `copts` and `hdrs` they set, and a dependency file for its HIP objects, which
  it does not write today.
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
- **Player analytics.** A MIGraphX session beside the TensorRT one. Callers
  send any batch from one to eight. `MigraphxSession` is static-shape, so the
  AMD session compiles a few sizes and pads to the next one.
- **Appearance tracking** is new tracker code on AMD: `NativeTracker` is
  metadata-only, and `tracker_reid` only writes NvDCF configuration. Which
  model it may use is an open question for the owner.
- **Calibration models** (feature matchers, rink segmentation, scoreboard
  proposals, landmarks) run through ONNX Runtime, which here has CPU and CUDA
  providers. On AMD they run on CPU, as they already do. The default matcher,
  AKAZE, is CPU on both.

## Build rules

- **Every target is one of three kinds: NVIDIA-only, portable, or AMD-only.**
  Never two. A library built in both configurations is harmless until one
  binary links both copies, then loads one per SONAME and silently runs the
  wrong backend.
- **The kind is a target tag.** One tag feeds three things: a lint that every
  target under `src/` has exactly one; the licence check below; and
  `build:rocm --build_tag_filters`, which makes `--config=rocm //...` the set
  that needs no NVIDIA SDK. A host with both SDKs clears the filter to build
  the fenced CUDA consumers as it does today.
- **The licence limit is checked by the build.** An aspect enabled in
  `build:rocm` fails when a `srcs`, `hdrs` or `data` file of a target
  configured for HIP carries the tag. It reads the file, not the dependency
  graph: `//src/apps/apps-common:webrtc_signaling` compiles a tagged file over
  portable dependencies, and a lint on dependencies alone would call it
  portable. As a second check, on rocky no compiler dependency file of a ROCm
  build may name a tagged file.
- **Fences come off bottom-up.** A plugin cannot be portable while it sits on
  fenced libraries; `dsfieldmask_lib` sits on fenced `//src/libs/common:utils`
  and `//src/libs/stitching`. Milestone 3 does the libraries first.
- `gst_cc_plugin` always injects DeepStream and CUDA today. It gains a portable
  mode; NVIDIA link options move under `select`.
- The `cuda_only` transition covers `deps`, not `data`. Fenced targets that
  load a plugin `.so` as data would get the HIP one, so NVIDIA-only tests are
  marked incompatible under `//:use_hip`, and the `@deepstream` and CUDA roots
  likewise, so an AMD target that reaches NVIDIA fails analysis. `@local_cuda`
  is generated by rules_cuda and referenced from 21 BUILD files; it is marked
  through a wrapper `cc_library`, after checking how Bazel 6.5 treats
  `target_compatible_with` on an alias.
- `build:rocm --platform_suffix=rocm`, so the backends stop sharing
  `bazel-out/k8-opt`.

## Equivalence and validation

Tolerances are defined on decoded code values, per frame, on fixed inputs.

**Fixtures.** A cross-backend comparison needs a reference that exists on both
hosts:

- The NVIDIA host writes it. A manual target per stage records the reference
  with its provenance: revision, SDK versions, GPU model, model hash.
- Numeric references (boxes, hashes, small tensors) are committed beside the
  test. Frames and anything large are release assets pinned by SHA-256, the way
  model assets are. No video is committed.
- Two tests read each one. On AMD the consumer test compares its own output
  with the reference and fails on the AMD host. On NVIDIA a drift test
  regenerates the reference and fails when NVIDIA's output has moved, which
  means re-recording deliberately.

| Stage | Definition |
| --- | --- |
| Stitch, crop, tone, overlays | Same kernel source. 8-bit: at most 2 on at least 99.9% of samples in every channel, no sample over 8. 10-bit: the same at 8 and 32. Extends `ConvertImageTest`, `ProgramGpuTest`, `HighBitStitchCudaTest`, `RinkMapGpuTest` with paired outputs |
| Colour conversion | Not the same source: NVIDIA's is closed. The AMD converter is gated against a CPU reference for each matrix, range and siting, within 1 code value. The NVIDIA converter is measured against the same reference and recorded, not gated |
| Resize, affine | AMD kernels against NPP output for the two functions and the interpolation modes used: at most 1 on at least 99.9% of samples, no sample over 2 |
| Detector | A pinned model and 32 pinned frames. The reference is TensorRT FP16 on the recorded GPU model; the AMD side is MIGraphX FP16. Boxes are matched greedily by IoU within a class, a pair counting from 0.5. Of matched pairs, 99% have IoU of at least 0.95 and confidence within 0.02. An unmatched box is allowed only within 0.05 of the confidence threshold, where a small difference flips it. `DetectorGpuTest` covers preprocessing and filtering with synthetic input and does not serve for this; the comparison is a new test |
| Tracker | Not comparable box for box with NvDCF. `NativeTracker` is deterministic on metadata, so AMD is gated on exact equality with its own recorded track ids and boxes for a fixed detection sequence. Comparing quality with NvDCF needs labelled sequences and stated metrics, which is separate work |
| Telemetry | Identical schema. Replay through `playtracker_replay` within the 0.02 pixels `ReplaySession` already accepts; extends `ReplaySessionTest` and `PlayTrackerTelemetryDbTest` with AMD recordings |
| Archives | One comparator over `VaProgramOutputTest`, `EncodedColorimetryTest`, `Program4kArchiveGpuTest`. Equal frame count, dimensions and colour tags. First PTS zero, and frame n within one container tick of n divided by the frame rate. Audio length within one AAC frame of the video's, and audio starting within one AAC frame of the video after the priming edit |

**The reference run** for budgets is defined once:

- The private validation copy of a calibrated game, starting 60 seconds in.
- 3,600 output frames, into the 3840x2160 Program archive only, telemetry off.
- Frame rate is frames over the wall time between the first and last progress
  record, so model preparation is excluded.
- GPU memory is the peak of the vendor tool's reading, sampled once a second.
- Three runs; the median is the result and their spread is the noise floor.

Budgets:

- NVIDIA, for any PR that changes a plugin or the application: frame rate and
  peak GPU memory within the larger of 2% and the noise floor of the recorded
  base.
- AMD at cutover: at least what today's CLI does on the RX 9060 XT in the
  reference run. The 16.3 fps in `docs/amd-gpu.md` came from 120 frames, so
  the floor is measured first, at milestone 1b.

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
| Rename only | Every compile output that `aquery` lists, `.o` and `.pic.o`, and every linked output, base against head, under `--config=opt` and `--config=opt --config=jetson`: `cmp`; failing that, equal `nm`, equal `objdump -dr` with string-table addends masked, and no difference in `strings` other than compiler-generated names. Targets tagged `manual` are built explicitly, since `//...` skips at least thirty hardware tests. One commit is first built twice to confirm objects are reproducible, nvcc included. Unoptimised builds are not compared: at `-O0` a function reference is an indirect call. No hardware run |
| BUILD only: fence removal, `gst_cc_plugin` portable mode | NVIDIA deliverables hash-equal to base. AMD targets build on `rocky` |
| AMD-only code | NVIDIA deliverables hash-equal to base. AMD targets build on `rocky` without an NVIDIA SDK. AMD tests, including the element's conformance suite |
| Portable kernel | Equal PTX from nvcc, base against head; command lines differ in output paths when a target is renamed. Both kernel suites pass |
| Plugin or application | CUDA suite, both NVIDIA memory profiles, the NVIDIA budget above, the session transcript where orchestration moved, AMD end-to-end, Jetson cross-build, and a Jetson hardware run where a Jetson path is touched |

"AMD end-to-end" means the legacy CLI's lifecycle test until milestone 5, and
the streaming application from then on.

## Feature ownership

"M" is the milestone that delivers the feature on AMD. "Have" means today's AMD
CLI already does it, and cutover must keep it. "Refused" means startup rejects
it by name today.

| Feature | AMD today | M |
| --- | --- | --- |
| Recorded stereo sources: chapters, playlists, trims, mixed rate and resolution | Have | 5 moves decode into the graph |
| Single-panorama playback, without stitching | Refused | 7 |
| Stitching from saved calibration: three blend modes, high bit depth, compact workspace | Have | 5 |
| Saved calibration with post-stitch rotation | Refused | 5 |
| Detector FP32 and FP16, tiled inference, hockey roles | Have | 6 |
| Detector interval other than every frame | Refused | 6 |
| Detector BF16 and INT8, INT8 preparation | Refused | 9, if MIGraphX can |
| Field mask | Have | 6 |
| Geometric tracking | Have | 6 |
| Camera policy | Have | 6 |
| Rink framing: anticipation, goal framing, adaptive zoom | Refused | 6, with `vpplaytracker` |
| Telemetry recording (DriveGPT database) | Refused | 6, with its application half |
| Telemetry-backed seek history | Refused | 8, after seek |
| Program crop, tone, saved scoreboard overlay, scoreboard camera | Have | 6 |
| Watermark on Program, stitched preview and stitched archive | Missing | 6 and 7 |
| Program and 4K archives, mobile archive, managed publication | Have | 7 |
| Audio: one source-linked track from one camera | Have | 7 |
| Audio: independent file or ALSA input, offsets, routing | Refused | 7 |
| Stitched archive | Missing | 7 |
| Running with a mandatory stage off: render-off, Stitched-only jobs | Refused | 7 |
| Encoded rink map overlay | Have | 7 |
| Program preview with player boxes, normal-speed playback, pause, local seek | Have | 8 |
| Ice-mask review | Have | 8 |
| Source camera player in the idle camera tabs | Have | 8 keeps it |
| Game ownership, recovery and forced release | Have | 8 keeps it |
| Source and Stitched preview channels, Play and Rink diagnostics, preview mini-map | Missing | 8 |
| Diagnostic drawing: play tracking, player tracking, trajectories, ice mask | Refused | 8 |
| Runtime property controls, live tone controls, Pipeline tab | Missing | 8 |
| AMD package, installed runtime layout, installed `run.sh` | Missing | 8 |
| Automatic calibration, stitching calibration mode, reframe | Missing | 9a |
| Timed rink mask | Missing | 9b |
| Live rotation | Missing | 9b: a changed output regenerates the mask |
| Stitching experiments, player frame scan, match editor | Refused | 9c |
| Interactive scoreboard selection and proposals | Missing | 9d |
| Player analytics: pose, jersey, action, team, and their overlays | Refused | 10 |
| Appearance tracking | Refused | 10 |
| Browser preview and WebRTC | Missing | 11 |
| Exported jobs, `hstream-web-job`, distributed GPU stages | Missing or fenced | 11 |
| Cluster setup and node qualification, which require the NVIDIA runtime | NVIDIA only | 11 |
| Highlights, Camera Experiments | Disabled | 11 |
| RTMP, RTSP and YouTube outputs; USB and RTSP live inputs | Missing | 11, with a deadline mode in the batcher |
| TensorRT helpers for the HockeyMON Python backend | NVIDIA only | Not applicable |
| CSI capture | Jetson only | Not applicable |

Sample elements with no product path are out of scope: `nvdsanalytics`,
`nvmsgconv`, `nvmsgbroker`, `nvdewarper`, `nvspot`, `nvaisle`, `nvbboxfilter`,
`nvsegvisual`, `nvinferserver`, `nvinferaudio`, `nvmultistreamtiler`,
`nvdsosd`, secondary inference, `ds-example` and `hm-image-meta-merger`.
`configs/ds_hockey_app_config.yaml` disables each; the packaged sample
`configs/deepstream/deepstream_app_config.txt` enables tiler and OSD.
Configuration that asks for one on AMD is refused by name.

## Milestones

Stacked PRs. The legacy AMD CLI stays the ROCm CLI and stays tested until
cutover.

1. **Runtime discovery.** The CLI and the desktop select the private VA
   runtime and MIGraphX core themselves.
   **1b. Build isolation:** `--platform_suffix=rocm`, an explicit plugin
   staging list, the target-kind tags and their lint, the licence check, the
   ROCm set that builds on `rocky`, and the AMD frame-rate floor measured on
   the reference run.
2. **`hm::batch`.** NVIDIA alias headers, the AMD shared library (metadata,
   surface, allocator, pool, surface transform, events and queries), the shape
   test, the behaviour suite on both backends, the inventory lint with its
   committed name list. No consumers.
3. **Portable foundations.** The libraries plugins sit on, `gst_cc_plugin`'s
   portable mode, the four kernels, the conversion kernels and the NPP
   equivalents.
4. **AMD edge elements,** each with its conformance suite: the import cache
   first, then the converter in three modes and the batcher. Proven in a small
   graph: decode, convert, batch, convert, encode.
5. **Streaming skeleton.** Today's AMD application with its frame loop replaced
   by a pipeline: `VaStereoVideo` into `appsrc`, convert, batch, `hmstitcher`,
   fake sink. The configurator split, the first-party reader and the AMD
   structural YAML arrive here, and with them the tagged config leaves the AMD
   build.
6. **The Program path, one element per PR:** `hminfer`, field mask, `hmtracker`,
   `vpplaytracker` with rink framing and telemetry recording including its
   application half, `playcropper`.
7. **Outputs.** Archives, audio, publication, watermark, encoded rink map,
   single-panorama playback, runs with a stage off.
8. **Preview and control,** then the **cutover gate**:
   - Every "Have" row passes in the streaming application, including ice-mask
     review with the lifecycle test's `review_sigint` and `review_sigterm`
     cases.
   - `amd_program_lifecycle_test` and the `HSTREAM_UI_E2E_AMD_*` cases run
     against it. The desktop case expects "GPU preview unavailable" for the
     Stitched channel today; it is parameterised by runner, so the legacy
     runner keeps that expectation and the streaming one expects the channel.
   - The frame-rate floor holds on the reference run.
   - The ROCm release set builds on a host with no NVIDIA SDK: the CLI, the
     desktop, the experiment task and the runtime plugins. The package
     installs, `hstream-cli` and `run.sh` run from it on a clean host, and
     runtime discovery finds the private runtimes at their installed location,
     which milestone 1 does not search.
   The streaming CLI then becomes the ROCm CLI.
9. **Calibration family,** as separate deliveries a to d above. Live rotation
   comes with 9b, because a changed output generation regenerates the mask.
10. **Analytics and appearance tracking.**
11. **Browser preview, jobs, cluster setup, Highlights, Camera Experiments,
    live I/O.** The browser overlay painter needs GL to GPU, which EGL DMA-BUF
    import does not give; a linear GBM render target imported like a VA
    surface is spiked before this milestone is committed.
12. **Retire the old AMD path.** Its VA fixes stay: `EncodedColorimetry`,
    render-node selection, the unused-stream valves, the `vapostproc` NULL
    cycle and the seek-prefix discard in `VaVideoReader`.

## Risks and known limits

- **Application parity is per feature.** Under the licensing limit there is no
  single program compiled twice. Two graph builders can preserve today's
  divergence, because important behaviour lives in orchestration and
  lifecycle. The capability table exposes a missing feature; it does not
  prevent drift in one that exists. What holds drift in check is moving the
  logic into shared libraries, the seek contract both must meet, and the
  feature table.
- **Moving logic out of `PipelineApp.cpp` can regress NVIDIA.** The session
  transcript and the budgets are the guard.
- **MIGraphX and Mesa.** On ROCm 6.4.1 the GPU module's LLVM collides with
  Mesa's; the private core fixes it and milestone 1 selects it. MIGraphX 2.19
  built without MLIR exports no LLVM symbols and passes the interop tests
  unpatched. The interop test only creates the target; it should compile a
  model.
- **The import cache is unproven.** If a driver cannot keep an import across
  uses, that driver pays a device-wide wait per frame.
- **Memory.** By arithmetic, 6 to 7 GB at pools of one, 10 to 13 GB with every
  archive and analytics. 8 GB is marginal; 16 GB fits. No AMD GPU memory figure
  has been measured. Measure at milestone 5.
- **The Radeon 780M** ran the current path at about 2 fps. It is a build host.
- **Tracker parity is functional.** AMD tracks will not match NvDCF's.
- **Precision modes** may not exist on the AMD stack.
- **Jetson is only built** in the gates, while its EGL paths sit in plugins
  being single-sourced. The rename gate covers optimised Jetson objects; a
  Jetson hardware run is added for the PRs that touch those paths.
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
  903 NVIDIA uses semantically, each a regression risk, for no gain in AMD
  capability. The alias layer leaves room to evolve the API behind its names.
- **Stand-in headers that reuse NVIDIA's type names on AMD.** Fewest edits. It
  puts NVIDIA's identifiers into first-party AMD headers. Rejected.
- **Compile the NVIDIA application for AMD.** The first draft of this design.
  It would compile 62 NVIDIA-tagged files into an AMD build.
- **A separate AMD converter element.** No risk to the Jetson path, at the
  cost of a second property surface that must be kept identical by hand.
  Rejected in favour of one element and a Jetson hardware run for its PRs.
- **An AMD unbatcher.** Nothing would use it.

## Open questions for the owner

The plan above assumes "no" to each and proceeds without an answer. A "yes"
removes the work named.

1. **May NVIDIA-tagged files be built for AMD?** If so, the AMD application can
   reuse the source bin, the sink bin and the config model, and milestones 5,
   7, 8 and 11 shrink considerably.
2. **Does the limit follow the tag or where code came from, and may code
   written here be moved out of a tagged file?** If code written here may be
   moved out, signalling and the playlist barrier can be shared instead of
   rebuilt. If the limit follows provenance instead of the tag, the untagged
   but sample-derived files need an audit before milestone 5, and some
   "shareable" code may not be.
3. **Which appearance model may AMD use?** The ReID model is NVIDIA's
   ReIdentificationNet under NVIDIA's terms, and team affiliation uses it too.
   A "yes, the same one" removes finding and qualifying another.

## Review record

Round 1: seven reviewers, all "agree with changes". What changed in response:

- Import VA frames in the converter, not the batcher; three converter modes;
  new conversion kernels; `PreviewTexture.cu` stays NVIDIA-only.
- The batcher contract is written down and tested by a conformance suite,
  including the events and fields the first draft omitted.
- `hm::batch` on AMD is one shared library with a behaviour suite; function
  references instead of forwarders; explicit homes for what cannot be renamed.
- The contract is a measured inventory, not "about seventy" names.
- "NVIDIA object code is unchanged" became an object-file comparison.
- Build rules: three target kinds, bottom-up fences, a platform suffix.
- A feature table, a cutover gate that keeps what AMD has today, and a
  reordered plan with the streaming skeleton before plugin ports.
- Tolerances are executable, and telemetry replay is 0.02 pixels, not exact.
- The application layer was redesigned around the NVIDIA-tagged files.

Round 2: the same seven, all "agree with changes". What changed:

- The inventory was wrong and is fixed: it classifies names from their SDK
  declarations, reads only the SDK headers our code includes, ignores string
  literals and `#include` lines, and separates files that include a tagged
  header, NVIDIA's side of a seam and unbuilt sources. The contract is 131
  names, not 262. Every count in this document now comes from its report.
- The metadata, pool and shutdown contracts are specified in a separate
  document, with which cases hold on both backends and which are AMD
  guarantees.
- "Steady-state playback never calls `hipFree`" was false for per-use imports.
  Imports are cached per pooled VA surface, as a new object that gates
  milestone 4.
- The source side has a contract, and seek is defined by postconditions.
- There is no AMD unbatcher. The existing mux and demux tests cannot be reused
  and are replaced by backend-neutral suites.
- The claim that plugin features arrive with no per-feature work is gone.
  Telemetry's application half is named and placed.
- The application section publishes the split with sizes, starts from today's
  AMD application, and makes the configurator the shared producer.
- The licence limit covers shipped files, counts the four tagged configs, is
  checked by the build, and has a third owner question about provenance.
- The rename gate compares every compile and link output at optimisation, the
  rename script skips string literals, and manual targets are built
  explicitly.
- Validation has a fixture protocol, concrete comparators, a defined
  reference run with a noise floor, and a frame-rate floor measured instead of
  quoted.
- The cutover gate no longer contradicts a successful implementation, names
  the release set and the installed checks, and keeps ice-mask review.
- Feature rows were added or corrected: single-panorama playback, rotation,
  detector interval, audio split, running with a stage off, diagnostic
  drawing, ownership recovery, the source camera player, cluster setup, live
  tone controls and the installed launcher. Live rotation moved behind the
  timed mask, seek history behind seek, and live inputs gained a deadline mode.
