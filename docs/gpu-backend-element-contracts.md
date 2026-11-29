# Contracts for the AMD base library and elements

**Status: proposed.** This is the testable detail behind
`docs/gpu-backend-parity-design.md`. Nothing here is implemented.

Each contract is stated from what first-party code relies on today, not from
the SDK's full behaviour. On NVIDIA the SDK provides it and does not change.
On AMD it comes from one of two places:

- **The pin**: NVIDIA's published sources at tag `v9.2.0`, compiled as they
  are. Batch metadata, its `GstMeta` glue, the stream events and queries, the
  mux and the demux.
- **Written here**: the surface functions and the buffer pool, which NVIDIA
  does not publish, and the AMD elements.

Each statement is a case in a suite; the suites are listed at the end.
Statements are marked one of two ways:

- **Shared**: holds on both backends. The case runs against the SDK's binaries
  on NVIDIA and against the AMD build. For the pin that also checks that
  NVIDIA's binaries do what its sources say. Where a file and line follow a
  statement, that is where the published source does it.
- **AMD-only**: a guarantee the AMD side gives where NVIDIA does something
  else, or where the element exists only on AMD.

## 1. Batch metadata

`NvDsBatchMeta` is attached to a `GstBuffer` as a `GstMeta`. Both backends run
the same code for everything in this section: `nvdsmeta` and `gst-nvdsmeta`.

Ownership and copying:

- Shared: a buffer owns its batch metadata. It is destroyed exactly once, when
  the buffer's last reference goes or the meta is removed.
- Shared: `gst_buffer_copy`, `gst_buffer_copy_into` with
  `GST_BUFFER_COPY_META`, and `gst_buffer_make_writable` on a shared buffer
  each produce an independent deep copy: frames, objects, classifier, display
  and user metadata. Changing the copy does not change the source. This also
  holds when videoprep copies metadata onto a new output buffer without the
  source's memory. The meta's API carries no `memory` tag, so a metadata-only
  copy carries it.
- Shared: user metadata is copied through its copy function, which receives
  the user-metadata record. An entry without a copy function is not carried to
  the copy. The release function runs once for the source entry and once for
  each copy.
- Shared: text owned by display metadata is freed when the display metadata is
  released (`nvdsmeta_pool.c`, `release_display_meta`).
- Shared: a copy remains valid after its source buffer is destroyed, and the
  source after the copy is destroyed. The suite destroys one and then walks the
  other, in both orders, after a copy, after `make_writable`, behind a `tee`
  and behind the mux.

What `tee` shares:

- Shared: `tee` does not copy. Its branches receive references to one buffer
  and therefore one metadata object.
- Shared: three first-party writers change that shared object without making
  the buffer writable: `hmplayeranalytics` and the field-mask shell in
  passthrough, and videoprep's in-place path. The field mask also removes
  objects there.

What is serialized, and what is not:

- Shared: each batch has one recursive lock. The API's own operations take it
  themselves: acquiring an entry from a pool, adding it, removing it, and
  copying or releasing an entry (`nvdsmeta_pool.c`, `nvdsmeta_copy.c`). Of the
  38 such calls in portable code, 35 hold no lock of their own and depend on
  this.
- Shared: a deep copy holds the source batch's lock for each list it copies.
- Shared: a caller may also hold the lock across a sequence, as the stitcher
  does. It is recursive.
- Shared: nothing else is serialized. Walking a list, reading a payload and
  replacing one are the caller's, and first-party readers do them without the
  lock: `FindFrameResult` and `ShareFrameResult` walk `frame_user_meta_list`
  (`FrameMeta.cpp:148`, `:194`). A reader that walks a list while another
  thread adds to it is a race on both backends.
- What keeps the graph correct is therefore order, not the lock. An element
  that writes metadata a branch reads sits upstream of that branch's tee, as
  the application places analytics before play tracking and cropping
  (`deepstream_app.cpp:1787`); or it writes entries that branch does not
  read. The AMD graph keeps the NVIDIA graph's order.
- The suite tests concurrent adds, removes and copies through the API. It does
  not test an unlocked walk against a writer, which is safe on neither
  backend.

Object parents:

- Shared: within one buffer, an object's `parent` set by the detector stays
  valid until the object or its parent is removed.
- Shared: removing an object does not clear the `parent` of objects that point
  to it (`nvds_remove_meta_from_parent`). `TiledInference.cpp` reads the
  parent's rectangle, clears the pointer, and only then removes the parents.
- Shared: after a deep copy, `parent` points to the copy of the parent in the
  same batch, or is null when the parent was not copied. It never points into
  the source batch (`nvdsmeta_copy.c:127-141`).

Pools:

- Shared: acquiring returns an entry that is not yet attached. Attaching it
  transfers ownership to the batch. An entry that is never attached is
  reclaimed with the batch.
- Shared: metadata pools grow on demand (`increase_pool_size`). Acquisition
  does not fail for lack of entries.

Registry:

- Shared: `nvds_get_user_meta_type(name)` returns one value per name for the
  whole process, whichever plugin asks first. On AMD this is why the base
  library is one shared library.

Application payloads:

- Shared: the field-mask and play-tracker payloads travel as user metadata in
  the SDK's custom payload record. That code sits behind
  `HAS_NVDS_CUSTOMUSERMETA`, which `ApplicationPayload.h` derives from the SDK
  version. DeepStream 9.1 and 9.2 both define it, and the pin is 9.2, so the
  field-mask payload, the camera arena and the telemetry mask checkpoint are
  compiled on every backend.
- Shared: the stitched-output-generation payload is its own metadata type with
  a heap copy (`StitchedOutputGenerationPayload.h:46-66`).

Input metadata on a batched frame:

- Shared: when an input buffer has `GstMeta` to carry, the mux gives its frame
  one user-metadata entry of the buffer-as-frame-user-metadata type. Its
  payload is a new `GstBuffer` that holds copies of the input buffer's
  `GstMeta` and no memory. Copying the entry builds another such buffer and
  copies each `GstMeta` again; it takes no reference to the first
  (`gstnvdsmeta.c:354-385`). Releasing the entry drops its buffer.
- Shared: `DecodedFrameSequenceMeta.cpp:224` reads the sequence metadata from
  there, and the stitcher checks it against `frame_num` and `source_id`
  (`stitcher.cpp:553-559`). The reader is unchanged.
- AMD-only: the converter at the decode position carries its input buffer's
  metadata to its output, so the sequence metadata reaches the mux. The case
  releases the original input buffers before the stitcher reads.

## 2. Surfaces and pools

This section is written here on AMD: `NvBufSurfaceCreate`, `Destroy` and
`Copy`, `NvBufSurfTransform` and its session call, and
`gst_nvds_buffer_pool_new` with its allocator. Where a shared statement is
about SDK behaviour, it was checked in DeepStream 9.2's `libnvbufsurface.so`
and `libnvdsbufferpool.so`.

Descriptor:

- Shared: `gst_buffer_map` on a buffer with `memory:NVMM` caps returns an
  `NvBufSurface` descriptor.
- Shared: the descriptor pointer taken during a map remains valid after unmap
  for as long as the memory lives. `getNvBufSurface()` and the stitcher's
  descriptor-keyed map depend on it.
- Shared: a batch is N entries that may differ in width and height.
  Mixed-resolution stereo pairs depend on this.
- Shared: a consumer takes pitch, plane offsets and plane sizes from each
  entry, not from its format.
- Shared: an entry's colour format carries matrix and range where the SDK's
  enumerators do. The converter sets it and consumers read it there.
- AMD-only: pitch is a multiple of four bytes, and each entry is its own
  device allocation.

Memory types on AMD:

| Type | Meaning |
| --- | --- |
| `NVBUF_MEM_DEFAULT`, `NVBUF_MEM_CUDA_DEVICE` | HIP device memory. `dataPtr` is a device pointer |
| `NVBUF_MEM_CUDA_PINNED` | Page-locked host memory |
| `NVBUF_MEM_SYSTEM` | Host memory |
| Every other type | `NvBufSurfaceCreate` fails. Unified memory, surface arrays and handles have no AMD meaning |

Create, destroy, copy:

- Shared: `NvBufSurfaceCreate` fills the entry fields above for every entry of
  the batch. The suite records what the SDK leaves in `numFilled`, and AMD
  matches it.
- Shared: `NvBufSurfaceCopy` copies pixels entry by entry between two surfaces
  of equal layout. Its three callers in portable code use it that way.
- AMD-only: `NvBufSurfaceCopy` and `NvBufSurfTransform` return after the HIP
  work has completed, or take the stream the session names and leave it to the
  caller, as the session parameters say. Which, per caller, is recorded with
  the case.

Two kinds of memory carry a descriptor, and they are not interchangeable:

- **Allocator memory** comes from the pool's allocator and owns its device
  memory.
- **A borrowed wrapper** is ordinary memory holding a descriptor that points
  at device memory someone else owns, as `PreviewGpuSurface.cpp:215` builds
  with `gst_buffer_new_wrapped_full`, and as the mux builds for every batch.
  Its destroy notification keeps the owner alive.
- Shared: copying allocator memory copies the descriptor, not the pixels, and
  the copy does not keep the device memory alive. The SDK's allocator provides
  map, unmap and share only, and the AMD one does the same. AMD counts these
  copies, and steady-state playback must show none.
- A hazard, not a dependency: copying a borrowed wrapper also copies only the
  descriptor. No first-party consumer copies one.

Pools. Every pool is a `GstBufferPool` with a maximum, and nothing on the video
path allocates device memory per frame. Each pool and what bounds it:

| Pool | Bounded by | Today |
| --- | --- | --- |
| VA surfaces out of each reader's `vapostproc` | The reader's `appsink` allocation reply, from `VaVideoReaderConfig` | Unbounded: the reply carries `GstVideoMeta` and no pool entry. AMD keys exist at `configs/baseline.yaml:181-182`. The bound must cover source taps and a flush |
| Converter output | `output-buffers` | Default 4 compiled into the element; moves to the baseline |
| Converter in front of videoprep | `pre-converter-output-buffers` | From the memory profile |
| videoprep output | `num-output-buffers` plus `output-pool-extra-buffers` | The first lives in the tagged structural YAML and needs a first-party home; the second is in the baseline |
| VA output surfaces at sinks | `VaOutputPool`'s configured size | In the baseline under `runtime.amd` |

Sharing and retention:

- Shared: a consumer that puts a pooled buffer's memory into a second buffer
  attaches `GstParentBufferMeta`, as `WritableHeader` does. Without it
  GStreamer's pool discards the buffer on release instead of reusing it. The
  AMD pool counts discards, and steady-state playback must show none.
- A planned change, not today's behaviour: videoprep's metadata copy onto a new
  output buffer carries a `GstParentBufferMeta` across
  (`CustomAlgorithmBase.cpp:1030`, `:1142`, `:1219`), so a Program buffer pins
  the stitched buffer it came from, and with pools of one the stitcher waits
  on the sinks. No reader uses the inherited entry:
  `SelectedPreviewStream.cpp:287` skips it and resolves through the one it
  attaches itself. Stopping the copy changes buffer lifetime and backpressure
  in an element NVIDIA ships. It is its own PR in milestone 6, under the
  plugin gate with both NVIDIA memory profiles.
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
  this today.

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
on the video path imports any other way. `AmdVideoStages`, `RinkMapHip` and
`CameraImages` import with `VaHipFrame` today and move to it. The converter,
the HIP to VA conversion, the archive watermark and the preview sink are new
importers and start on it.

- One import per pooled VA surface, stored on the surface's `GstMemory` as
  qdata, created on first use and destroyed with the memory. gst-va exports a
  surface once at allocation and recycles its memory until the pool stops, so
  the memory is a stable identity.
- Creation is serialised. One surface has several users, possibly on
  different threads: a tap's converter and the stitch converter read the same
  surface, and the watermark and the rink map write one the conversion just
  wrote.
- The import holds no buffer reference and no stream, and forms no ownership
  cycle with the memory it hangs on. It is destroyed on the VA pool's
  schedule, on any thread, possibly after the element that created it is
  gone.
- It keeps what `VaHipFrame` does today: destruction on the device it was
  created on, export descriptors it owns, validation of every object and
  plane, and completion on every failure path.
- Every use waits for the producer before reading, and keeps the surface until
  its own GPU work has completed. A write requires an exclusively owned
  buffer, as today, and completes the HIP stream before the buffer leaves the
  element.

This is a new object. Whether a HIP import stays valid while the same surface
is reused is not shown by any existing test, because every one frees the
import first. Its cases:

- Many frames through a pool of K surfaces: K imports, no free in steady
  state, and correct content for every frame.
- Two readers that both use a surface first, at once.
- A pool stop and restart, which every chapter change causes.
- A frame held past the stop and released on another thread, after its creator
  is gone.
- The write direction, through an encoder.
- With the rink map, the watermark and a tap enabled.
- On a busy GPU. Caching removes the export and import calls that sit between
  the VA write and the HIP read today and leaves `vaSyncSurface` as the only
  producer wait.

A stale mapping raises no error, so a checking mode re-exports the surface on
each use and compares every exported object and layout field with the cached
ones. A driver that fails these cases falls back to one import per use, which
is today's tested path, and the cost is recorded for it.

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

Seek is defined by what holds afterwards. After a seek to time t returns
successfully:

- Paced-playback mappings were cancelled before anything was flushed, and
  messages queued on the bus by the retiring sources were discarded.
- Flush-start reached every element downstream of the sources before any
  source surface was released.
- No buffer decoded before the seek reaches the mux.
- Flush-stop with running time reset, carrying
  `hstream-preserve-playtracker`, reached every element downstream of the mux
  before the first new buffer.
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

How, on both backends: the mux and the elements in front of it are replaced,
and the application sends flush-stop and the tracker's pad-deleted and
pad-added events to the downstream peers itself, as the NVIDIA application
does (`PipelineApp.cpp:10199-10217`). The SDK's mux is never flushed today,
and this keeps it that way. On AMD the readers inside `VaStereoVideo` seek in
place; what is replaced is the `appsrc`, converter and mux chain.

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

`dsxvideoconvert` as an element in two modes on AMD, and one library
conversion. Its sources carry an NVIDIA copyright under Apache-2.0. It is a
product path on Jetson, where it handles packed 10-bit input.

| | Input | Output |
| --- | --- | --- |
| Element, at the decode position | One VA surface as linear DMA-BUF, NV12 or P010 | One-entry surface on HIP, RGBA or RGB10A2 |
| Element, inside the graph | Surface on HIP | Surface on HIP in another format or size, through `NvBufSurfTransform` |
| Library call, at sinks | One-entry surface on HIP | A VA surface the caller supplies, NV12 or P010 |

What is shared and what is new:

- On NVIDIA the element keeps calling its existing backend class, unchanged.
- The decode-position mode is new element code: pad templates, caps handling
  and pools are NVMM-or-raw today.
- The in-graph mode calls `NvBufSurfTransform`, which is written here on AMD.
- The library conversion writes into a surface it is given. It creates no VA
  display and no pool. Section 8 says who calls it and why it is not an
  element.

Both element modes on AMD:

- Keep the property surface the graph sets: `flip-method`, the source and
  destination crops, `interpolation-method`, `output-buffers`. The design
  lists which interpolation names each milestone delivers.
- Take matrix, range and chroma siting from input caps. On output they write
  the surface's colour format and the caps values that are right for the
  output format: an RGB output does not inherit a YUV matrix. A conversion
  whose input colorimetry is unknown fails negotiation.
- Carry the input buffer's metadata to the output.
- Accept, on the sink, every format and size the main graph produces, because
  inactive preview branches still forward caps queries.

Cases: output colorimetry per mode; dimensions under each orientation;
metadata carried; a buffer held across a renegotiation.

The archive watermark draws on the encoder input, as on NVIDIA. On AMD that is
the VA surface, through the import facility in section 4.

## 7. Batching

`hstreamlosslessmux` is the SDK's mux source with this repository's patches,
on both backends: from the installed SDK on NVIDIA and from the pin on AMD,
through one build recipe. `hstreambatchdemux` likewise. So a statement here is
not a requirement on a new element. It is what first-party code relies on, and
the repository's mux tests check it on both backends.

Pads and stream:

- Shared: request sink pads `sink_%u`. The number is the source id and need
  not be contiguous. `batch-size` is a property.
- Shared: its own stream on the source pad: stream-start, caps and segment
  before the first batch, and a plain EOS after every input has ended.
- Shared: stopping and starting again repeats that sequence, with `frame_num`
  restarting at zero.

Batching:

- Shared: no deadline. The lossless patch turns the SDK's deadline off. Each
  still-active input contributes one buffer to every batch.
- Shared: an input stops contributing only after its queued buffers and its
  EOS have drained. Empty and unequal inputs end without dropping another
  input's tail.
- Shared: cancellation wakes the task before pads deactivate.
- The exact stereo rendezvous is the source side's, not the mux's.

Output:

- Shared: zero-copy. A batch is a borrowed wrapper whose entries are copies of
  its inputs' entries, pointing at their device memory.
- Shared: sizes may differ between inputs, and consumers read each entry's
  size from the surface.
- Shared: the mux's caps do not carry colorimetry. Consumers read it from each
  entry's colour format.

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

Events first-party code consumes, and who sends each:

| Event | Sent by | Consumer |
| --- | --- | --- |
| Pad-added, when a sink pad is requested | The mux | The stitcher and the videoprep base |
| Stream-start, when that input's own arrives | The mux | The stitcher |
| Stream-EOS, when an input ends | The mux | The stitcher and the videoprep base |
| Pad-deleted, when a pad is released | The mux | The videoprep base |
| Stream-reset | The mux | The stitcher |
| Flush-stop, and the tracker's pad-deleted and pad-added at seek | The application, on both backends | The play tracker, which reads `hstream-preserve-playtracker`; the tracker |

Queries: batch size and number of streams.

Live inputs need the SDK's deadline, which the lossless patch turns off. It
comes back as a mode of the same element when live inputs arrive, not before.

## 8. The AMD sink side

Today's AMD sinks are separate pipelines behind an `appsrc`, in
`VaProgramSink`: bounded VA output surfaces, cancellable backpressure, HEVC and
AAC into MP4, mux EOS, and the GL preview. They are qualified and stay. What
connects the streaming graph to one is a bridge, and this is its contract.

Threads and ownership:

- Each output branch of the graph ends in an `appsink` that receives one-entry
  surfaces on HIP. It keeps no last sample and holds at most one buffer.
- A bridge owns one `VaProgramSink` and one thread. Every sink operation
  except `Cancel` happens on that thread: `Acquire`, `Push`, `PushAudio`,
  `SetPaused`, `ResetTimeline`, `Finish` and destruction. The sink requires
  exactly that (`VaProgramSink.h:41-44`).
- The bridge pulls from the `appsink` on its own thread. No streaming thread
  calls the sink.

The VA pool:

- The sink's pool stays the only owner of VA output surfaces. For each frame
  the bridge calls `Acquire`, runs the HIP to VA conversion of section 6 into
  that surface, and calls `Push`.
- That is why HIP to VA is a library call and not an element: an element would
  need the sink's pool and would call it from a streaming thread.
- The pool's bound therefore covers everything from the conversion onward, as
  it does today. Upstream of the `appsink` the bound is the graph's HIP pools.
- The acquired surface is exclusively owned, so `Push` gets the writable
  buffer it requires. The bridge takes the buffer out of the sample and drops
  the sample before converting; the HIP input is only read.

Audio against video:

- The bridge supplies audio through the end of each video frame before it
  takes the next video buffer, as the CLI does today
  (`AmdPipelineApp.cpp:702-727`). The sink's compressed queues are sized for
  that interleaving and keep their sizes.
- At a graceful stop it supplies audio up to the end of the last video frame,
  then calls `Finish`.

Pause, seek and abort:

- A pause is acknowledged only when the bridge is between submissions.
- At a seek, flush-start puts the `appsink` in flushing, which wakes a pull.
  The bridge calls `ResetTimeline` on its own thread and resumes after
  flush-stop. Only preview and discard outputs can seek; seeking is refused
  while encoding, as today.
- Each buffer belongs to a seek generation, which the bridge takes from the
  flush-stop it last saw. It drops a buffer of an older one.
- `Cancel` is permanent, so it is used for abort only.

Other statements:

- Audio keeps its own path, `AudioPlaylist` into the bridge, on the video
  chapter clock.
- The streaming application keeps the `HSTREAM_AMD_FRAME` record. Both gate
  tests match it.
- A graceful stop drains the graph to each `appsink`, then finishes each sink,
  then commits outputs.

Moving encoders into the graph is not needed for parity and is not planned.

## 9. Inference and tracking elements

`hminfer` stands where `nvinfer` does.

- Reads the same inference YAML through `ProgramDetectorSettings`.
- Writes one object per detection through the SDK's metadata functions:
  `unique_component_id` from the configuration, `class_id`, `confidence`,
  `obj_label`, `rect_params`, `detector_bbox_info.org_bbox_coords`, and
  `object_id` set to `UNTRACKED_OBJECT_ID`. Sets `bInferDone` on the frame.
- With tiling enabled, submits the two tiles as one batch-two tensor, merges
  them with the shared `detection::MergeTileProposals`, and writes ordinary
  detections. The region objects and the merge probe in `TiledInference.cpp`
  exist because `nvinfer` is closed, and stay NVIDIA-only.
- Honors `interval`. A frame it skips gets no detections, and the tracker's
  behaviour on such a frame is part of `hmtracker`'s contract below.
- Orders serialized events with buffers. Seek recovery relies on the first
  output after a flush belonging to an input after it.

`hmtracker` stands where `nvtracker` does.

- Assigns `object_id` and writes `tracker_confidence` and
  `tracker_bbox_info`.
- On a frame the detector skipped, carries each track forward from its
  prediction, as the camera policy expects from NvDCF.
- Resets a stream's history on the pad-deleted and pad-added events the
  application sends at seek. Object ids keep increasing across a reset.

The structures both write are the SDK's own, from the same header on both
backends, so there is no second definition to keep in step.

## 10. Which code an AMD process runs

A host with both SDKs must not run NVIDIA code in an AMD pipeline unnoticed.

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
- The base library has its own SONAME, so nothing an AMD binary needs can be
  satisfied by one of the SDK's libraries.
- After the graph is built, and again when an element is added, the
  application walks the objects mapped into the process and fails if one comes
  from an NVIDIA SDK directory. The SDK's libraries define the same symbol
  names as the base library, so one of them in the process is an error even
  when nothing has gone wrong yet.

## Suites

| Suite | Covers | Backends |
| --- | --- | --- |
| Pin check | The copied files against the manifest | Any host |
| Batch behaviour | Sections 1 and 2 | Both |
| Lifecycles | Section 3 | Both for videoprep; AMD for the edge elements |
| Import facility | Section 4 | AMD |
| Source contract | Section 5 | AMD |
| Converter conformance | Section 6 | AMD for the decode-position mode and the library conversion; both for surface to surface |
| Mux and demux | Section 7: the repository's existing tests | Both |
| Sink bridge | Section 8 | AMD |

Three existing tests need a change to run on AMD.
`hstream_lossless_nvstreammux_inputs_test` uploads through `nvvideoconvert`;
it takes the converter's name from the backend instead.
`uri_multiple_mux_inputs_test` links the tagged source bin and stays an NVIDIA
test. `HStreamBatchDemuxTest` checks only P010 caps and runs as it is.
