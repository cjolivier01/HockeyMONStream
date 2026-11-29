# Contracts for the AMD batch layer and elements

**Status: proposed.** This is the testable detail behind
`docs/gpu-backend-parity-design.md`. Nothing here is implemented.

Each contract is stated from what first-party code relies on today, not from
the SDK's full behaviour. The NVIDIA side is the SDK and does not change. The
AMD side is written here and must satisfy every statement. Each statement is a
case in a suite; the suites are listed at the end.

Two kinds of case appear below:

- **Shared**: must hold on both backends. Written once against `hm::batch` and
  run against real DeepStream on NVIDIA and against the AMD implementation.
  These pin what first-party code depends on, so a difference fails on the
  backend that differs.
- **AMD-only**: a guarantee the AMD layer gives where the SDK's behaviour is
  closed, unspecified or not relied on. Each such case first runs once against
  DeepStream to record what the SDK does; where the two differ, the difference
  is written next to the case.

## 1. Batch metadata

`hm::batch::Meta` is attached to a `GstBuffer` as a `GstMeta`. On NVIDIA that
is `NvDsBatchMeta` through `NvDsMeta`.

Ownership and copying, all shared cases:

- A buffer owns its batch metadata. The metadata is destroyed exactly once,
  when the buffer's last reference goes or the meta is removed.
- `gst_buffer_copy`, `gst_buffer_copy_into` with `GST_BUFFER_COPY_META`, and
  `gst_buffer_make_writable` on a shared buffer each produce an independent
  deep copy: frames, objects, classifier, display and user metadata. Changing
  the copy does not change the source. This also holds when videoprep copies
  metadata onto a new output buffer without the source's memory.
- `tee` does not copy. Its branches receive references to one buffer and
  therefore one metadata object. A branch that writes calls
  `gst_buffer_make_writable` first, which is where the copy happens. A branch
  that only reads never copies.
- User metadata is copied through its copy function, which receives the
  user-metadata record. An entry without a copy function is not carried to the
  copy. The release function runs once for the source entry and once for each
  copy.
- Text owned by display metadata is freed by the layer when the display
  metadata is released.
- The copy must remain valid after the source buffer is destroyed, and the
  source after the copy is destroyed. The suite destroys one and then walks the
  other, in both orders, after a copy, after `make_writable`, behind a `tee`
  and behind the batcher.

Object parents:

- Shared: within one buffer, an object's `parent` set by the detector stays
  valid until the object or its parent is removed. `TiledInference.cpp` reads
  the parent's rectangle, clears the pointer, and only then removes the
  parents.
- AMD-only: after a deep copy, `parent` points to the copy of the parent in
  the same batch, or is null when the parent was not copied. It never points
  into the source batch.
- AMD-only: removing an object that is another object's parent clears the
  children's `parent`.

Locking:

- Shared: each batch has one recursive lock, taken with `acquire_lock` and
  `release_lock`. The add and remove functions do not take it; callers hold it
  across a sequence, as `MetaLock` does today.
- AMD-only: a deep copy holds the source's lock while it copies.

Pools:

- Shared: `acquire_*` returns an entry that is not yet attached. Attaching it
  transfers ownership to the batch. An acquired entry that is never attached is
  returned by the matching release function, or with the batch.
- AMD-only: metadata pools grow on demand. Acquisition fails only when
  allocation fails, and then returns null. No first-party caller depends on a
  fixed pool capacity.

Registry, shared:

- `get_user_meta_type(name)` returns one value per name for the whole process,
  whichever plugin asks first. Every plugin and the application see the same
  value. On AMD this is why `hm::batch` is one shared library.

Fields the batcher fills, events and queries are in section 5.

## 2. Surfaces, pools and shutdown

`gst_buffer_map` on `hm::batch` memory returns an `hm::batch::Surface`
descriptor, as NVMM returns `NvBufSurface`.

Descriptor, shared unless noted:

- The descriptor pointer taken during a map remains valid after unmap for as
  long as the memory lives. `getNvBufSurface()` and the stitcher's
  descriptor-keyed map depend on it.
- A batch is N entries that may differ in width and height. Mixed-resolution
  stereo pairs depend on this.
- AMD-only: pitch is a multiple of four bytes. Colorimetry comes from caps.
- `wrap` attaches a caller-built descriptor to a buffer without taking
  ownership of the device memory, as `PreviewGpuSurface.cpp` does.
- `mem_copy` copies device memory, not only the descriptor.

Pools:

- Every pool is a `GstBufferPool` with a maximum. Nothing on the video path
  allocates device memory per frame.
- Bounds come from the properties that already carry them on NVIDIA and are
  resolved from the baseline: the converter's `output-buffers`, videoprep's
  `output-pool-extra-buffers` and `pre-converter-output-buffers`. The
  low-memory profile selects the compact values on both backends. AMD adds no
  default of its own.
- A consumer that shares a pooled buffer's memory in a second buffer attaches
  `GstParentBufferMeta`, as `WritableHeader` does. Without it GStreamer's pool
  discards the buffer on release instead of reusing it, which on AMD is a
  `hipFree`. The AMD pool counts discards, and steady-state playback must show
  none.
- The VA pool that feeds the converter is bounded through the converter's
  allocation reply. gst-va takes `min` and `max` from the reply's first pool
  entry and requires `GstVideoMeta` in it. The decoder's own pool is separate
  and needs the decoded-picture buffer plus four surfaces.
- A tap never holds a producer's only buffer. The graph builder sizes each
  tapped pool for its consumer plus one buffer per attached tap. Where the
  profile fixes a pool at one buffer, the tap's first element copies into the
  preview's own surface before the buffer returns.

Acquisition and cancellation:

- Acquisition from an exhausted pool waits. It does not drop frames and does
  not allocate past the maximum.
- The wait ends when a buffer returns, when the element is flushed, or when
  shutdown begins. In the last two cases the caller gets a flushing result and
  drops its work. `CustomAlgorithmBase::AcquireOutputBuffer` already does this
  and the AMD pools keep the same behaviour.

Shutdown and seek, in this order. A step starts only when the previous one has
finished:

1. Stop admission. Sources stop producing and flush-start travels downstream.
2. Wake everything that waits: pools are set flushing, and blocked pushes and
   acquisitions return.
3. Retire workers. Each element joins its worker threads.
4. Complete GPU work. An element releases its reference to an input buffer
   only after every GPU operation it queued on that buffer has completed. The
   shared videoprep completion fence enforces this for the stitcher, play
   tracker and cropper; the AMD edge elements follow the same rule.
5. Release storage. Buffers return to their pools, pools deactivate, and only
   then is device memory freed.

Cases: Stop and seek while a pool is exhausted; Stop while a sink or tap still
holds a buffer from a pool that is deactivating; seek while the converter
holds an imported VA frame.

### VA imports

`VaHipFrame` imports a VA surface for one use and frees the import afterwards.
Freeing an import is a `hipFree`, which waits for the whole device. Per camera
frame and per sink frame that serialises the GPU, so the streaming graph does
not do it.

The converter keeps one import per pooled VA surface instead:

- The import is stored on the VA surface's `GstMemory` as qdata, created on
  first use and destroyed with the memory. It holds no buffer reference.
- Every use waits for the producer before reading, and for a write completes
  the HIP stream before the buffer leaves the element.
- `hipFree` then happens when a VA pool shrinks or stops, not per frame.

This is a new object, not today's class. Its case sends many frames through a
pool of K surfaces and requires K imports, no free in steady state, and
correct content for every frame, which is what a stale mapping would break. If
a driver cannot keep an import across uses, that driver falls back to one
import per use and the cost is recorded for it.

## 3. The AMD source side

On NVIDIA, chapter switching, initial positioning and the exact stereo
rendezvous live in the source bin. AMD already has first-party equivalents and
keeps them: `VaStereoVideo` owns both playlists and yields exact pairs with a
sequence number. It feeds one `appsrc` per camera.

What the source side guarantees to the graph:

- Before the first buffer on each camera branch: stream-start, caps, segment.
- Pair k is pushed to every branch before pair k+1 is pushed to any. Every
  buffer of pair k carries the same PTS and the same sequence number in
  `DecodedFrameSequenceMeta`, with each camera's own source timestamp and
  chapter identity.
- A branch never receives a buffer whose counterpart does not exist. When one
  recording ends, both branches end.
- EOS reaches every branch after the last pair, and nowhere before.
- Cancellation makes a blocked push return promptly with a flushing result.

Seek is defined by what holds afterwards, not by how sources are replaced.
After a seek to time t returns successfully:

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
- The first new pair is the first pair at or after t in the stereo frame
  plan, in a new segment whose PTS starts at zero. `frame_num` restarts at
  zero.

A failed seek leaves the graph stopped with an error. It never resumes on old
sources.

Source taps for the Source preview channels sit on the VA side, before the
converter, as NVIDIA's sit on decoder surfaces. They never pin a HIP pool.

## 4. The converter

`dsxvideoconvert` in three modes. Its sources carry an NVIDIA copyright under
Apache-2.0. It is a product path on Jetson, where it handles packed 10-bit
input.

| Mode | Input | Output |
| --- | --- | --- |
| VA to HIP, at the decode position | One VA surface as linear DMA-BUF, NV12 or P010 | One-entry `hm::batch` surface, RGBA or RGB10A2 |
| HIP to HIP, inside the graph | `hm::batch` surface | `hm::batch` surface in another format or size |
| HIP to VA, at encoders and displays | One-entry `hm::batch` surface | One VA surface from `VaOutputPool`, NV12 or P010 |

What is shared and what is new:

- HIP to HIP calls the layer's surface transform, the AMD counterpart of
  `NvBufSurfTransform`: scale, crop, flip and format change between surfaces.
  The element's surface path becomes single-source through that name.
- Both VA modes are new element code: pad templates, caps handling and pools
  are NVMM-or-raw today.
- The NVIDIA backend class and its header stay NVIDIA-only.

All modes:

- Keep the property surface the graph sets: `flip-method`, the source and
  destination crops, `interpolation-method`, `output-buffers`.
- Take matrix, range and chroma siting from caps and write them to output
  caps. A conversion whose colorimetry is unknown fails negotiation.
- Accept, on the sink, every format and size the main graph produces, because
  inactive preview branches still forward caps queries.
- Answer the allocation query with a pool entry that carries `min`, `max` and
  `GstVideoMeta`.

HIP to VA takes a batch of exactly one frame and outputs an unbatched VA
surface. That is where batching ends on AMD. There is no separate unbatcher:
NVIDIA uses `hstreambatchdemux` only in the stitched-archive branch, after the
stitcher has reduced the batch to one frame. No product path splits a
multi-frame batch by source.

The archive watermark draws on the encoder input, as on NVIDIA. On AMD that is
the VA surface, through a write import as `RinkMapHip.cpp` does.

## 5. The batcher

A first-party aggregator registered as `hstreamlosslessmux` in the AMD build.

Pads and stream:

- Request sink pads `sink_%u`. The number is the source id and need not be
  contiguous.
- Its own stream on the source pad: stream-start, caps and segment before the
  first batch, and a plain EOS after every input has ended.
- Stopping and starting again repeats that sequence, with `frame_num`
  restarting at zero.

Batching:

- No deadline. Each still-active input contributes one buffer to every batch.
- An input stops contributing only after its queued buffers and its EOS have
  drained. Empty and unequal inputs end without dropping another input's tail.
- Cancellation wakes the task before pads deactivate.
- The exact stereo rendezvous is the source side's, not the batcher's.
- Flush-start from any input is forwarded once and drops pending buffers.
  Flush-stop resets the per-pad state.

Output:

- Zero-copy. A batch references its inputs' device memory.
- Source caps carry the memory feature, the format, frame rate and colorimetry
  the inputs agree on, the first input's size, and `batch-size`. Inputs that
  disagree on format or colorimetry fail negotiation, naming both. Sizes may
  differ, and consumers read each entry's size from the surface.
- The batch's PTS, DTS and duration are those of the lowest-numbered
  contributing input.

Per-frame fields:

| Field | Value |
| --- | --- |
| `pad_index`, `source_id` | The sink pad's number |
| `batch_id` | The entry's position in the surface |
| `frame_num` | Per-pad count from zero |
| `buf_pts` | The input buffer's PTS |
| `ntp_timestamp` | The input's, or zero |
| `source_frame_width`, `source_frame_height` | The input's size |
| `num_surfaces_per_frame` | 1. The stitcher rejects anything else |

The batch carries `num_frames_in_batch` and `max_frames_in_batch`.

Input metadata: each input buffer's `GstMeta` is attached to its frame as user
metadata. The stitcher fails without the sequence metadata it finds there.

Events, serialized with data: per-source pad-added, stream-start,
stream-segment, stream-EOS, stream-reset and pad-deleted. Queries: batch size
and number of streams.

Live inputs need a deadline, which this element does not have. A deadline mode
is added with live inputs, not before.

## 6. Inference and tracking elements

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

## 7. Which plugin an element came from

A host with both SDKs must not run NVIDIA elements in an AMD pipeline
unnoticed.

- The AMD application passes an explicit plugin path and an explicit list of
  plugin files.
- It checks each element's plugin by canonical file path and by plugin name
  against a deny list. On ripper DeepStream is on the system plugin path
  through a symlink, and the system `libgstnvcodec.so` is NVIDIA's.
- The check runs at construction and on `deep-element-added`, because preview
  routes and seek add elements later.
- Elements registered statically have no plugin file. They are allowed by
  factory name from a fixed list.

## Suites

| Suite | Covers | Backends |
| --- | --- | --- |
| Shape test | Types, members, enumerators, constants | Both |
| Batch behaviour | Sections 1 and 2 | Both, with AMD-only cases |
| Batcher conformance | Section 5 | Both. It pushes surfaces it allocates through the layer, so it needs no converter and links no tagged file |
| Converter conformance | Section 4 | AMD for the VA modes; both for HIP to HIP against NVMM to NVMM |
| Source contract | Section 3 | AMD |
| Import cache | VA imports | AMD |
| Shutdown | The ordering in section 2 | Both for videoprep; AMD for the edge elements |

The existing suites cannot serve as they are:
`uri_multiple_mux_inputs_test` links the tagged source bin,
`hstream_lossless_nvstreammux_inputs_test` uploads through `nvvideoconvert`,
and `HStreamBatchDemuxTest` checks only P010 caps. They stay as NVIDIA tests.
