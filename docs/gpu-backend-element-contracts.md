# Contracts for the AMD batch layer and elements

**Status: proposed.** This is the testable detail behind
`docs/gpu-backend-parity-design.md`. Nothing here is implemented.

Each contract is stated from what first-party code relies on today, not from
the SDK's full behaviour. The NVIDIA side is the SDK and does not change. The
AMD side is written here and must satisfy every statement. Each statement is a
case in a suite; the suites are listed at the end.

Statements are marked one of two ways:

- **Shared**: holds on both backends. Written once against `hm::batch` and run
  against real DeepStream on NVIDIA and against the AMD implementation. These
  pin what first-party code depends on, so a difference fails on the backend
  that differs. Where a shared statement is about SDK behaviour, it was checked
  in DeepStream 9.2's `libnvds_meta.so` and `libnvdsbufferpool.so`.
- **AMD-only**: a guarantee the AMD layer gives where the SDK does something
  else, or where nothing first-party relies on the SDK's behaviour. What the
  SDK does is written next to the case when it is known.

## 1. Batch metadata

`hm::batch::Meta` is attached to a `GstBuffer` as a `GstMeta`. On NVIDIA that
is `NvDsBatchMeta` through `NvDsMeta`.

Ownership and copying:

- Shared: a buffer owns its batch metadata. It is destroyed exactly once, when
  the buffer's last reference goes or the meta is removed.
- Shared: `gst_buffer_copy`, `gst_buffer_copy_into` with
  `GST_BUFFER_COPY_META`, and `gst_buffer_make_writable` on a shared buffer
  each produce an independent deep copy: frames, objects, classifier, display
  and user metadata. Changing the copy does not change the source. This also
  holds when videoprep copies metadata onto a new output buffer without the
  source's memory.
- Shared: user metadata is copied through its copy function, which receives
  the user-metadata record. An entry without a copy function is not carried to
  the copy. The release function runs once for the source entry and once for
  each copy.
- Shared: text owned by display metadata is freed when the display metadata is
  released.
- Shared: a copy remains valid after its source buffer is destroyed, and the
  source after the copy is destroyed. The suite destroys one and then walks the
  other, in both orders, after a copy, after `make_writable`, behind a `tee`
  and behind the batcher.

What `tee` shares:

- Shared: `tee` does not copy. Its branches receive references to one buffer
  and therefore one metadata object.
- Shared: three first-party writers append to that shared object without
  making the buffer writable: `hmplayeranalytics` and the field-mask shell in
  passthrough, and videoprep's in-place path. Appending while another branch
  reads or copies is therefore part of the contract, and what makes it safe is
  the lock below.

Locking:

- Shared: each batch has one recursive lock. Acquiring an entry from a pool,
  adding it and removing it each take that lock themselves. Of the 42 such
  calls in portable code, 35 hold no lock of their own and depend on this.
- Shared: a caller may also hold the lock across a sequence, as
  `TiledInference.cpp` and the stitcher do. It is recursive.
- AMD-only: a deep copy holds the source's lock while it copies.

Object parents:

- Shared: within one buffer, an object's `parent` set by the detector stays
  valid until the object or its parent is removed. `TiledInference.cpp` reads
  the parent's rectangle, clears the pointer, and only then removes the
  parents.
- AMD-only: after a deep copy, `parent` points to the copy of the parent in
  the same batch, or is null when the parent was not copied. It never points
  into the source batch. The SDK's copy keeps a table from source objects to
  copies, which suggests the same; the suite records what it does.
- AMD-only: removing an object that is another object's parent clears the
  children's `parent`.

Pools:

- Shared: acquiring returns an entry that is not yet attached. Attaching it
  transfers ownership to the batch. An entry that is never attached is
  reclaimed with the batch.
- Shared: metadata pools grow on demand. Acquisition fails only when
  allocation fails, and then returns null.

Registry:

- Shared: `get_user_meta_type(name)` returns one value per name for the whole
  process, whichever plugin asks first. On AMD this is why `hm::batch` is one
  shared library.

Application payloads:

- Shared: the field-mask, play-tracker and stitched-output-generation payloads
  travel as user metadata in the SDK's custom payload record. On AMD the layer
  provides that record, and the payload code is unconditional. Today it sits
  behind `HAS_NVDS_CUSTOMUSERMETA`, which `ApplicationPayload.h` derives from
  the SDK version; left undefined on AMD, the field-mask payload, the camera
  arena and the telemetry mask checkpoint would silently disappear.

Input metadata on a batched frame:

- Shared: the batcher gives each frame one user-metadata entry of the
  buffer-as-frame-user-metadata type, whose payload is a `GstBuffer` that
  holds the input buffer's `GstMeta` and no memory. Copying the entry takes a
  reference to that buffer; releasing it drops one.
  `DecodedFrameSequenceMeta.cpp:224` reads the sequence metadata from there,
  and the stitcher checks it against `frame_num` and `source_id`. The reader
  is unchanged.
- AMD-only: the converter at the decode position carries its input buffer's
  metadata to its output, so the sequence metadata reaches the batcher. The
  case releases the original input buffers before the stitcher reads.

## 2. Surfaces and pools

`gst_buffer_map` on `hm::batch` memory returns an `hm::batch::Surface`
descriptor, as NVMM returns `NvBufSurface`.

Descriptor:

- Shared: the descriptor pointer taken during a map remains valid after unmap
  for as long as the memory lives. `getNvBufSurface()` and the stitcher's
  descriptor-keyed map depend on it.
- Shared: a batch is N entries that may differ in width and height.
  Mixed-resolution stereo pairs depend on this.
- AMD-only: pitch is a multiple of four bytes. Colorimetry comes from caps.

Two kinds of memory carry a descriptor, and they are not interchangeable:

- **Allocator memory** comes from the layer's allocator or pool and owns its
  device memory.
- **A borrowed wrapper** is ordinary memory holding a descriptor that points
  at device memory someone else owns, as `PreviewGpuSurface.cpp:215` builds
  with `gst_buffer_new_wrapped_full`. Its destroy notification keeps the owner
  alive.
- Shared: a wrapper can be mapped and read. Copying it copies the descriptor,
  not the pixels, and the copy does not keep the owner alive. Its consumers do
  not copy it.
- AMD-only: copying allocator memory copies the device memory. The SDK's
  allocator provides map, unmap and share only, so on NVIDIA a copy is a
  descriptor copy. The AMD allocator counts these copies, and steady-state
  playback must show none.

Pools. Every pool is a `GstBufferPool` with a maximum, and nothing on the video
path allocates device memory per frame. Each pool and what bounds it:

| Pool | Bounded by | Today |
| --- | --- | --- |
| VA surfaces out of each reader's `vapostproc` | The reader's `appsink` allocation reply, from `VaVideoReaderConfig` | Unbounded: the reply carries `GstVideoMeta` and no pool entry. AMD keys exist at `configs/baseline.yaml:181-182` |
| Converter output | `output-buffers` | Default 4 compiled into the element; moves to the baseline |
| Converter in front of videoprep | `pre-converter-output-buffers` | From the memory profile |
| videoprep output | `num-output-buffers` plus `output-pool-extra-buffers` | The first lives in the tagged structural YAML and moves to the AMD structural file; the second is in the baseline |
| VA output surfaces at sinks | `VaOutputPool`'s configured size | In the baseline under `runtime.amd` |

Sharing and retention:

- Shared: a consumer that puts a pooled buffer's memory into a second buffer
  attaches `GstParentBufferMeta`, as `WritableHeader` does. Without it
  GStreamer's pool discards the buffer on release instead of reusing it. The
  AMD pool counts discards, and steady-state playback must show none.
- Shared: videoprep's metadata copy onto a new output buffer does not carry a
  `GstParentBufferMeta` across. It does today, so a Program buffer pins the
  stitched buffer it came from, and with pools of one the stitcher waits on the
  sinks.
- A tap never holds a producer's only buffer. A tap holds up to two: one in
  its leaky queue and one in the element behind it. The graph builder sizes a
  tapped pool for its consumer plus two per tap, and where the profile fixes a
  pool at one buffer, the tap's first element copies into the preview's own
  surface.

Acquisition:

- Shared: acquisition from an exhausted pool waits. It does not drop frames
  and does not allocate past the maximum.
- Shared: the wait ends when a buffer returns, when the element is flushed, or
  when shutdown begins. In the last two cases the caller gets a flushing
  result and drops its work. `CustomAlgorithmBase::AcquireOutputBuffer` does
  this today. The sink's wait keeps the deadline it has in `VaProgramSink`.

## 3. Lifecycles

Stop, seek and abort are three different things. Two ordering constraints hold
in all of them:

- Whatever waits is woken before the thread that would join it.
- An element releases its last reference to a buffer only after every GPU
  operation it queued on that buffer has completed. The shared videoprep
  completion fence enforces this for the stitcher, play tracker and cropper;
  the AMD edge elements follow the same rule.

**Graceful stop** drains. Sources stop admitting new pairs and send EOS.
Everything already admitted flows through; nothing is flushed and nothing is
dropped. Paused output clocks are resumed first. Each sink finishes, and
outputs are committed only after that. Teardown follows.

**Seek** quiesces and keeps. Flush-start drops work in flight and wakes every
waiter. Work of the old generation completes before its buffers are released.
Workers stay alive, pools stay allocated, and compiled models and stitch
allocations are kept. Flush-stop resets what section 5 lists. videoprep already
behaves this way: it drops stale work by generation and keeps its worker.

**Abort** cancels. Waiters are woken, workers are joined, GPU work completes,
references are dropped and pools deactivate. Deactivation does not wait for a
buffer someone else still holds: that buffer stays valid and its device memory
is freed when it comes back, as `VaOutputPool` and GStreamer's pool already
do. The allocator outlives the last buffer.

Cases: a seek and an abort while a pool is exhausted; an abort while a sink or
tap still holds a buffer; a seek while the converter is using an imported VA
frame; a graceful stop while paused, which must lose no admitted frame.

## 4. VA imports

`VaHipFrame` imports a VA surface for one use and frees the import afterwards.
Freeing an import is a `hipFree`, which waits for the whole device. Per frame
that serialises the GPU.

The streaming graph imports through one library facility instead, and nothing
on the video path imports any other way. That covers the converter, the rink
map overlay, the archive watermark, the scoreboard camera and the preview
sink, which all use `VaHipFrame` today.

- One import per pooled VA surface, stored on the surface's `GstMemory` as
  qdata, created on first use and destroyed with the memory. gst-va exports a
  surface once at allocation and recycles its memory until the pool stops, so
  the memory is a stable identity.
- Creation is serialised. One surface has several users, possibly on
  different threads: a tap's converter and the stitch converter read the same
  surface, and the watermark and the rink map write one the converter just
  wrote.
- The import holds no buffer reference and no stream. It is destroyed on the
  VA pool's schedule, on any thread, possibly after the element that created
  it is gone.
- Every use waits for the producer before reading. A write requires an
  exclusively owned buffer, as today, and completes the HIP stream before the
  buffer leaves the element.

This is a new object. Whether a HIP import stays valid while the same surface
is reused is not shown by any existing test, because every one frees the
import first. Its cases:

- Many frames through a pool of K surfaces: K imports, no free in steady
  state, and correct content for every frame.
- A pool stop and restart, which every chapter change causes.
- A frame held past the stop and released on another thread.
- The write direction, through an encoder.
- With the rink map, the watermark and a tap enabled.
- On a busy GPU. Caching removes the export and import calls that sit between
  the VA write and the HIP read today and leaves `vaSyncSurface` as the only
  producer wait.

A stale mapping raises no error, so a checking mode re-exports the surface on
each use and compares the DMA-BUF's inode with the cached one. A driver that
fails these cases falls back to one import per use, which is today's tested
path, and the cost is recorded for it.

## 5. The AMD source side

On NVIDIA, chapter switching, initial positioning and the exact stereo
rendezvous live in the source bin. AMD already has first-party equivalents and
keeps them: `VaStereoVideo` owns both playlists and yields exact pairs with a
sequence number. Decode stays there. It feeds one `appsrc` per camera.

What the source side guarantees to the graph:

- Before the first buffer on each camera branch: stream-start, caps, segment.
- Pair k is pushed to every branch before pair k+1 is pushed to any. Every
  buffer of pair k carries the same PTS and the same sequence number in
  `DecodedFrameSequenceMeta`.
- Each buffer carries its own source timestamp, its chapter's URI and its
  orientation: the chapter's display transform followed by the camera's
  configured flips. The converter applies the orientation per buffer. A
  property set from the source thread would race the queue between them.
  Oriented dimensions are checked against the calibration, as
  `AmdVideoStages.cpp` does today. `VaVideoFrame` has no chapter field today
  and gains one.
- A branch never receives a buffer whose counterpart does not exist. When one
  recording ends, both branches end.
- EOS reaches every branch after the last pair, and nowhere before.
- Cancellation makes a blocked push return promptly with a flushing result.
- A pause is acknowledged only when no source, audio or output operation is
  waiting, as today. The reader's wall-clock deadline is safe only because of
  that, so the source thread is parked outside `Read()` first.

Seek is defined by what holds afterwards, not by how sources are replaced.
After a seek to time t returns successfully:

- Paced-playback mappings were cancelled before anything was flushed, and
  messages queued on the bus by the retiring sources were discarded.
- Flush-start reached every element downstream of the sources before any
  source surface was released.
- No buffer decoded before the seek reaches the batcher.
- Flush-stop with running time reset, carrying
  `hstream-preserve-playtracker`, reached every element before the first new
  buffer.
- The tracker received a stream reset for each source before the first new
  batch.
- The detector's first output after the seek belongs to an input after the
  seek.
- The camera policy is seeded for t, from telemetry when a compatible run
  exists.
- The scoreboard camera's timeline was rebound to the new origin and rate.
  Flush-start cancels its session; without the rebinding it stays cancelled or
  keeps the old origin.
- The first new pair is the first pair at or after t in the stereo frame
  plan, in a new segment whose PTS starts at zero. `frame_num` restarts at
  zero.

A failed seek leaves the graph stopped with an error. It never resumes on old
sources. `VaVideoReader::Cancel()` is permanent today, so a seek cannot
interrupt a read and waits up to the operation timeout; the reader gains an
interruption that a seek can use.

Source taps for the Source preview channels sit on the VA side, before the
converter, as NVIDIA's sit on decoder surfaces. They never pin a HIP pool.

Cases beyond the ordering ones: a nonzero and a backward seek with the
scoreboard camera enabled; rotated and flipped chapters across a chapter
change; a pause held longer than the reader's deadline.

## 6. The converter

`dsxvideoconvert` in three modes. Its sources carry an NVIDIA copyright under
Apache-2.0. It is a product path on Jetson, where it handles packed 10-bit
input.

| Mode | Input | Output |
| --- | --- | --- |
| VA to HIP, at the decode position | One VA surface as linear DMA-BUF, NV12 or P010 | One-entry `hm::batch` surface, RGBA or RGB10A2 |
| HIP to HIP, inside the graph | `hm::batch` surface | `hm::batch` surface in another format or size |
| HIP to VA, at encoders and displays | One-entry `hm::batch` surface | One VA surface from `VaOutputPool`, NV12 or P010 |

What is shared and what is new:

- On NVIDIA the element keeps calling its existing backend class, unchanged.
  That class and its header stay NVIDIA-only.
- The AMD backend is new. Its HIP to HIP path calls the layer's surface
  transform, the counterpart of `NvBufSurfTransform`.
- Both VA modes are new element code: pad templates, caps handling and pools
  are NVMM-or-raw today.

All modes on AMD:

- Keep the property surface the graph sets: `flip-method`, the source and
  destination crops, `interpolation-method`, `output-buffers`. The design
  names which interpolation values the AMD transform implements; the baseline's
  4K branch asks for `algo2`.
- Take matrix, range and chroma siting from caps and write them to output
  caps. A conversion whose colorimetry is unknown fails negotiation.
- Accept, on the sink, every format and size the main graph produces, because
  inactive preview branches still forward caps queries.

HIP to VA takes a batch of exactly one frame and outputs an unbatched VA
surface. That is where batching ends on AMD. NVIDIA unbatches in two places,
`hstreambatchdemux` in the stitched-archive branch and the SDK's
`nvstreamdemux` on the main path when the tiler is off; both only ever see one
frame, because the stitcher has already reduced the batch. No product path
splits a multi-frame batch by source, and two cameras without stitching stay
refused.

The archive watermark draws on the encoder input, as on NVIDIA. On AMD that is
the VA surface, through the import facility in section 4.

## 7. The batcher

A first-party aggregator registered as `hstreamlosslessmux` in the AMD build.
NVIDIA's element of that name is the SDK's mux with patches and does not
change. The statements below marked shared are what both must do; the rest are
choices for the AMD element where the SDK does something else, and nothing
first-party relies on the SDK's way.

Pads and stream:

- Shared: request sink pads `sink_%u`. The number is the source id and need
  not be contiguous. `batch-size` is a property.
- Shared: its own stream on the source pad: stream-start, caps and segment
  before the first batch, and a plain EOS after every input has ended.
- Shared: stopping and starting again repeats that sequence, with `frame_num`
  restarting at zero.
- AMD-only: the segment it sends is its inputs' segment, because sinks
  synchronise against it.

Batching:

- Shared: no deadline. Each still-active input contributes one buffer to every
  batch.
- Shared: an input stops contributing only after its queued buffers and its
  EOS have drained. Empty and unequal inputs end without dropping another
  input's tail.
- Shared: cancellation wakes the task before pads deactivate.
- The exact stereo rendezvous is the source side's, not the batcher's.

Flushing. NVIDIA's mux is never flushed: seek replaces it, and the application
sends flush-stop to the downstream peers itself. So these are AMD-only:

- Flush-start from any input is forwarded once and drops pending buffers.
- Flush-stop is forwarded once, after the last flushing input's, and it is the
  event received, not a new one: the play tracker reads
  `hstream-preserve-playtracker` from it.
- Flush-stop resets each pad's `frame_num` and its ended state.
- A new segment precedes the next batch, because GStreamer drops the sticky
  segment on flush-stop.

Output:

- Shared: zero-copy. A batch references its inputs' device memory.
- AMD-only: source caps carry the memory feature, the format, frame rate and
  colorimetry the inputs agree on, the lowest-numbered input's size, and
  `batch-size`. Inputs that disagree on format or colorimetry fail
  negotiation, naming both. The SDK's mux strips colorimetry and accepts
  disagreeing inputs.
- Shared: sizes may differ between inputs, and consumers read each entry's
  size from the surface.
- AMD-only: the batch's PTS, DTS and duration are those of the
  lowest-numbered contributing input. The SDK's mux uses its own counter.

The surface descriptor carries `batchSize`, the configured size, which the
stitcher requires to be even, and `numFilled`. Per-frame fields, all shared:

| Field | Value |
| --- | --- |
| `pad_index`, `source_id` | The sink pad's number |
| `batch_id` | The entry's position in the surface |
| `frame_num` | Per-pad count from zero |
| `buf_pts` | The input buffer's PTS |
| `ntp_timestamp` | System time at batching. The NVIDIA application sets `attach-sys-ts` by default and telemetry stores the value |
| `source_frame_width`, `source_frame_height` | The input's size |
| `num_surfaces_per_frame` | 1. The stitcher rejects anything else |

The batch carries `num_frames_in_batch` and `max_frames_in_batch`.

Events, serialized with data, each with its trigger: pad-added when a sink pad
is requested, stream-start and stream-segment when that input's own arrive,
stream-EOS when it ends, stream-reset on its flush-stop, pad-deleted when the
pad is released. Queries: batch size and number of streams.

Live inputs need a deadline, which this element does not have. A deadline mode
is added with live inputs, not before.

## 8. The AMD sink side

Today's AMD sinks are separate pipelines behind an `appsrc`, in
`VaProgramSink`: bounded VA output surfaces, cancellable backpressure, HEVC and
AAC into MP4, mux EOS, and the GL preview. They are qualified and stay.

- Each output branch of the streaming graph ends in the converter's HIP to VA
  mode and an `appsink`. `VaProgramSink` takes the VA buffers from there.
- Audio keeps its own path, `AudioPlaylist` into the sink, on the video
  chapter clock.
- The streaming application keeps the `HSTREAM_AMD_FRAME` record. Both gate
  tests match it.
- A graceful stop drains the graph to each `appsink`, then finishes each sink,
  then commits outputs.

Moving encoders into the graph is not needed for parity and is not planned.

## 9. Inference and tracking elements

`hminfer` stands where `nvinfer` does.

- Reads the same inference YAML through `ProgramDetectorSettings`.
- Writes one object per detection: `unique_component_id` from the
  configuration, `class_id`, `confidence`, `obj_label`, `rect_params`,
  `detector_bbox_info.org_bbox_coords`, and `object_id` set to
  `UNTRACKED_OBJECT_ID`. Sets `bInferDone` on the frame.
- With tiling enabled, submits the two tiles as one batch-two tensor, merges
  them with the shared `detection::MergeTileProposals`, and writes ordinary
  detections. The region objects and the merge probe in `TiledInference.cpp`
  exist because `nvinfer` is closed, and stay NVIDIA-only.
- Honors `interval`.
- Orders serialized events with buffers. Seek recovery relies on the first
  output after a flush belonging to an input after it.

`hmtracker` stands where `nvtracker` does.

- Assigns `object_id` and writes `tracker_confidence` and
  `tracker_bbox_info`.
- Resets a stream's history on the pad-deleted and pad-added events the
  application sends at seek. Object ids keep increasing across a reset.

The shape test lists every member shared code reads or writes. A member
missing on AMD is a compile error there; adding it also adds it to the table,
so NVIDIA is checked for the same member and type.

## 10. Which plugin an element came from

A host with both SDKs must not run NVIDIA elements in an AMD pipeline
unnoticed.

- The AMD application passes an explicit plugin path, through the helper
  milestone 1 added, and an explicit list of plugin files.
- It checks each element's plugin by canonical file path and by plugin name
  against a deny list. On ripper DeepStream is on the system plugin path
  through a symlink, and the system `libgstnvcodec.so` is NVIDIA's.
- The check runs at construction and on `deep-element-added`, because preview
  routes and seek add elements later.
- Elements registered statically have no plugin file and are allowed by
  factory name from a fixed list. Elements with no factory at all, such as the
  one `SelectedPreviewStream.cpp` creates, are allowed by type.

## Suites

| Suite | Covers | Backends |
| --- | --- | --- |
| Shape test | Types, members, enumerators, constants | Both |
| Batch behaviour | Sections 1 and 2 | Both for shared cases; AMD for the rest |
| Lifecycles | Section 3 | Both for videoprep; AMD for the edge elements |
| Import facility | Section 4 | AMD |
| Source contract | Section 5 | AMD |
| Converter conformance | Section 6 | AMD for the VA modes; both for surface to surface |
| Batcher conformance | Section 7 | Both for shared cases; AMD for the rest. It pushes surfaces it allocates through the layer, so it needs no converter and links no tagged file |
| Sink contract | Section 8 | AMD |

The existing suites cannot serve as they are:
`uri_multiple_mux_inputs_test` links the tagged source bin,
`hstream_lossless_nvstreammux_inputs_test` uploads through `nvvideoconvert`,
and `HStreamBatchDemuxTest` checks only P010 caps. They stay as NVIDIA tests.
