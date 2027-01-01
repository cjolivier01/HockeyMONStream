# Contracts for the AMD base library and elements

On December 3, 2026 the saved stereo fixture exercised VA decode, mux,
stitching, saved rink filtering, tracking, camera framing and the Program
crop on AMD. The fitted archive passed with 8-bit output and with native
BGR10A2 converted to HEVC Main 10. The recorded Program reference ran the
real detector through 4K HEVC/AAC publication and telemetry on the 8 GiB GPU.
All 3,596 Program rectangles matched the direct AMD camera on the same tracks. On the isolated
32-frame detector corpus, the person-only CrowdHuman model passed at strict
FP32 and missed the gate at FP16. On December 16 the shipped hockey-roles
FP32 model passed on both AMD GPUs against the NVIDIA reference using its
standard-profile batch size and native math settings. Both AMD cards missed
the low-memory FP16 reference in full-frame and two-tile mode. The corpus
yielded person and official detections. Goalie coverage remains open.
Sections 1–10 describe the required behaviour. The suite and milestone notes
identify which cases have run.
[Milestone status](gpu-backend-parity-design.md#current-status)

Each contract is stated from what first-party code relies on today, not from
the SDK's full behaviour. On NVIDIA the SDK provides it and does not change.
On AMD it comes from one of two places:

- **The pin**: NVIDIA's published sources at one commit, the one their tag
  `v9.2.0` names in the checkout the pin was made from, compiled as they
  are. Batch metadata, its `GstMeta` glue, the stream events and queries,
  the mux and the demux.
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

What is serialized, and what is not. The batch has one recursive lock, and
the SDK's functions take it for less than their names suggest:

- Shared: acquiring an entry from a pool is serialized. The whole operation is
  inside the lock (`nvdsmeta_pool.c:464-495`), so threads may acquire at once.
- Shared: adding to a parent is not. The function reads the parent's list head
  before the lock, links the entry inside it, and stores the new head and the
  count after it (`nvdsmeta.c:183-198`, `nvdsmeta_pool.c:521-535`). Objects
  are prepended, so every add changes the head, and two threads that add to
  one frame at once can lose an entry.
- Shared: removing is not either. The release function runs before the lock is
  taken, and the head is stored after it is released
  (`nvdsmeta_pool.c:538-565`).
- Shared: a deep copy locks while it copies one entry's fields. It walks the
  source lists, and calls user copy functions, without the lock
  (`nvdsmeta_copy.c`).
- Shared: a caller that needs a sequence to be atomic holds the lock across
  it, as the stitcher does. It is recursive. Every thread that can conflict
  has to do the same for that to help.
- Shared: walking a list, reading a payload and replacing one are the
  caller's, and first-party readers do them without the lock:
  `FindFrameResult` and `ShareFrameResult` walk `frame_user_meta_list`
  (`FrameMeta.cpp:148`, `:194`).
- What keeps the graph correct is therefore order, not the lock. Of the 38
  add, remove and acquire calls in portable code, 35 hold no lock; they are
  correct because no other thread touches the same parent at that moment. An
  element that writes metadata a branch reads sits upstream of that branch's
  tee, as the application places analytics before play tracking and cropping
  (`deepstream_app.cpp:1787`); or it writes entries that branch does not
  read. The AMD graph keeps the NVIDIA graph's order.
- The suite tests what holds: concurrent acquisition, and concurrent adds by
  threads that each hold the lock across the call. It does not test bare
  concurrent adds, removes or copies, which are safe on neither backend.

Order within a frame, and object parents:

- Shared: frames are appended to a batch and keep the order they were added
  in. Objects are prepended to a frame, so its object list is in reverse order
  of adding, and a deep copy reverses it again.
- Shared: within one buffer, an object's `parent` set by the detector stays
  valid until the object or its parent is removed.
- Shared: removing an object does not clear the `parent` of objects that point
  to it (`nvds_remove_meta_from_parent`). `TiledInference.cpp` reads the
  parent's rectangle, clears the pointer, and only then removes the parents.
- Shared: a deep copy never leaves `parent` pointing into the source batch. It
  carries a parent only when that parent comes earlier in the same frame's
  object list, which means it was added later; otherwise `parent` is null
  (`nvdsmeta_copy.c:120-142`). A parent added before its child, as a detector
  adds them, is therefore not carried. Code that needs a parent reads it
  before the buffer can be copied, as the tile merge does.

Pools:

- Shared: acquiring returns an entry that is not yet attached. Attaching it
  transfers ownership to the batch. An entry that is never attached is
  reclaimed with the batch.
- Shared: metadata pools grow on demand (`increase_pool_size`). Acquisition
  does not fail for lack of entries, with one exception: a pool created empty
  never grows, and acquiring from it dereferences null. A copy sizes its pools
  from the source's `max_frames_in_batch`, which `nvds_create_batch_meta`
  leaves at zero, so code that creates a batch sets it. `PreviewOverlayMetaTest`
  already does.

Process-wide state:

- Shared: `nvds_get_user_meta_type(name)` returns one value per name for the
  whole process, whichever plugin asks first. It is GLib's quark table.
- Shared: the `GstMeta` that carries batch metadata is registered once, under
  one type name and one quark, and the helpers register their enum types by
  name. A second copy of that code in one process gets no type and a zero
  quark. On AMD this is why the base library is one shared library.

Application payloads:

- Shared: the field-mask and play-tracker payloads travel as user metadata in
  the SDK's custom payload record. That code sits behind
  `HAS_NVDS_CUSTOMUSERMETA`, which `ApplicationPayload.h` derives from the SDK
  version. DeepStream 9.1 and 9.2 both define it, and the pin is 9.2, so the
  portable application-payload library compiles the same source on both.
  `//src/libs/common:application_payload_test` attaches an application
  payload, copies it to another batch and checks the independent lifetimes.
  `//src/apps/hstream-cli:player_frame_scan_mask_test` runs the real scan
  mask validator on both libraries. It copies field-mask, stitched generation
  and play-tracker arena payloads between batches and releases the source.
  The shared AMD `hmfieldmask` exercises the saved mask on a stitched batch. The SDK sample plugin shells remain NVIDIA-only.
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
  sequence metadata to its output, so that it reaches the mux. The case
  releases the original input buffers before the stitcher reads.

## 2. Surfaces and pools

This section is written here on AMD: `NvBufSurfaceCreate`, `Destroy` and
`Copy`, `NvBufSurfTransform` and its session call, and
`gst_nvds_buffer_pool_new` with its allocator. NVIDIA publishes none of it, so
a shared statement here rests on the suite alone: the same test runs against
the SDK's own libraries and prints what they do, and the AMD implementation is
held to that. It was run against DeepStream 9.2 on an RTX 3060 Ti and against
9.1.1 on a Jetson, and the SDK differed between the two: in what its default
memory and its default compute were, and in how it laid a surface out. The
Jetson has had 9.2.0 since December 2, 2026, and the suite has not been run
against that. A statement that holds only for the SDK on x86-64 says so. AMD
follows x86-64.

Descriptor:

- Shared: `gst_buffer_map` on a buffer with `memory:NVMM` caps returns an
  `NvBufSurface` descriptor.
- Shared: the descriptor pointer taken during a map remains valid after unmap
  for as long as the memory lives. `getNvBufSurface()` and the stitcher's
  descriptor-keyed map depend on it.
- Shared: a batch is N entries that may differ in width and height.
  Mixed-resolution stereo pairs depend on this.
- Shared: all planes of an entry lie in one allocation, plane p at `dataPtr`
  plus `planeParams.offset[p]`. The first plane starts the entry, and `pitch`
  equals `planeParams.pitch[0]`. Packed-format users take `dataPtr` and
  `pitch`; the rink map takes the plane fields for the same formats.
- Shared: a consumer takes pitch, plane offsets and plane sizes from each
  entry, not from its format.
- AMD-only: the layout is the one the SDK gives on x86-64. The rows of the
  first plane are padded to 512 bytes. Interleaved chroma has the first
  plane's pitch, and each plane of planar chroma has half of it. Planes follow
  one another with no gap. The suite checks 60 layouts recorded from
  DeepStream 9.2 on an RTX 3060 Ti, six formats at ten sizes. The SDK itself
  lays surfaces out differently on a Jetson, with rows padded to 256 bytes and
  taller planes, which is why the statement above this one is the shared one.
- Shared: each entry is its own device allocation, and `isContiguous` is
  false.
- Shared: a consumer writes the descriptor it maps, though it maps for
  reading: `numFilled`, and the stitcher the logical size of its canvas. So a
  read map returns the memory's own descriptor, and destroying a surface whose
  descriptor a consumer wrote still frees it. The pool does not reset a
  descriptor when a buffer returns; `numFilled` comes back as it was left.
- AMD-only: `NvBufSurfaceDestroy` frees what `NvBufSurfaceCreate` allocated
  for that descriptor, from its own record and on the device it was made on,
  whatever the descriptor's pointers and counts say when it comes back. It
  refuses a descriptor it did not create.
- AMD-only: `NvBufSurfaceCreate` refuses a `size` given outright, which asks
  the SDK for that many bytes whatever the geometry, and a surface whose rows
  or planes do not fit the descriptor's 32-bit fields. A failure part-way
  frees what was allocated, and nothing is thrown through the C function.
- Shared: the functions work from the public fields of descriptors they did
  not create: one built on the stack, the mux's, and the demux's, which points
  into its batch's list.

Memory types:

- Shared: a surface asked for as `NVBUF_MEM_CUDA_DEVICE` is device memory and
  says so. Two consumers require exactly that value, and the mux copies it
  into every batch.
- Shared on x86-64, and AMD: `NVBUF_MEM_DEFAULT` gives the same, and the
  surface reports `NVBUF_MEM_CUDA_DEVICE`. On a Jetson the SDK's default is
  its surface array.
- AMD-only: every other type is refused. `NvBufSurfaceCreate` returns an
  error for it; the pool's configuration fails with a message that names the
  type. No first-party caller
  asks for one: unified memory is only ever accepted on an incoming surface,
  and pinned is requested once, by the tagged sink bin, of the SDK's
  converter. The stitcher and the cropper hand `dataPtr` to a kernel without
  looking at the type, so a host pointer there would be a fault.

Create, destroy, copy, transform:

- Shared: `NvBufSurfaceCreate` fills the fields above for every entry of the
  batch and leaves `numFilled` at zero. Consumers set it.
- Shared: `NvBufSurfaceCopy` copies every entry of the batch, whatever
  `numFilled` says, and leaves the target's `numFilled` alone. It refuses two
  surfaces whose entries differ in allocated bytes, `dataSize`. Two images of
  different dimensions can have the same, since rows are padded.
- Shared: the pool sets each entry's colour format, from the caps' format and
  colorimetry together. No converter writes it on pool memory, and plugins
  test the exact enumerator on pool outputs: the stitcher on its own, the
  cropper for input equal to output. The suite records the SDK's choice for
  37 combinations, and AMD makes the same one for each that it takes: among
  them, packed 10-bit RGB is named 709 whatever the caps say, 8-bit YUV tells
  709 and full range apart and nothing else, and 10-bit YUV tells 709 from
  2020 and ignores range.
- Shared: `NvBufSurfaceCopy` and `NvBufSurfTransform` return after their work
  is complete. The backend class the in-graph converter is modelled on names a
  stream, calls the transform, never waits on that stream and pushes the
  output; NVIDIA's own elements do the same; and deferred completion is a
  different call. So the function waits on the stream named in the session
  before returning. The case names a
  stream that does not synchronise with the default one, on a 7680 by 4320
  target, twenty times. Straight after the call it asks that stream whether
  it is idle, and reads the result through a stream of its own that waits for
  nothing, since a read on the default stream would wait for other streams
  and hide unfinished work. No return comes early on DeepStream 9.2 or 9.1.1,
  for the transform or the copy, or on AMD; on an AMD build with either wait
  removed, 20 of 20 do. An observation cannot prove completion; it catches a
  return that came too early.
- AMD-only: the runtime's own device-to-device copy returns before it has
  run, so `NvBufSurfaceCopy` waits for it, after a failure too.
- Shared: the transform is ordered behind the work queued on the stream its
  session names, and waits for it. The case holds that stream with a callback
  and queues the source's fill behind it. A transform that waits cannot
  return while the stream is held, and reads the source filled once it is let
  go; one that does not returns at once. DeepStream 9.2 and 9.1.1 and the AMD
  build all wait; an AMD build that issues and waits on the default stream
  returns while the stream is held. The case observes order and completion,
  not which stream the kernel ran on: a transform that waited for the
  session's stream and then ran elsewhere would pass, and would serve a
  caller the same. The AMD transform does launch on that stream. A transform
  that waits cannot return early, however busy the GPU is. One that does not
  wait is caught when it gets through its work within the two seconds the
  stream stays held after the calling thread says it is about to call; held
  up longer, on the way in, inside the call or on the device, it would find
  the source filled. The case's own waits are bounded.
- AMD-only: a kernel launch reports through the thread's last error, which
  still holds whatever failed before, so that error is cleared first. Without
  that a transform after a failed allocation reported failure.
- Shared: session parameters belong to the calling thread. A thread reads
  back what it set, through `NvBufSurfTransformGetSessionParams`, after
  another thread has set its own.
- Shared: session parameters that name a GPU which does not exist are refused
  with `Invalid_Params`, and the thread's parameters stay as they were.
- Shared on x86-64, and AMD: `Default` and `GPU` both mean the GPU. On a
  Jetson the SDK's default is VIC.
- AMD-only: `VIC` is refused.
- AMD-only: the transform refuses surfaces on another GPU than its session's,
  and a pitch that cannot hold a row. A descriptor built elsewhere is taken at
  its word, so these fail here and not in the kernel.
- Shared: the transform writes nothing outside the destination rectangle.
  All seven rotations and reflections map the cropped source into that
  rectangle; the common test compares every word under both packed depths.
  The HIP area and nearest tests combine each orientation with unequal scaling
  on the two axes and compare against a forward-rotated CPU result. The HIP
  kernel requires disjoint source and destination storage for a rotation or
  reflection. It rejects aliased entries before writing to any batch slot.
- Shared: a blue-first ten-bit surface, `BGRA_10_10_10_2`, becomes RGBA as
  the SDK converts it. Each colour drops its two low bits, the first and third
  change places, and the two alpha bits are carried as they are. The common
  test compares every ten-bit code in each colour.
- AMD-only: the transform implements what its callers use and refuses the
  rest by returning `Unsupported`: a format change outside RGBA/RGB10A2 and
  blue-first ten-bit into RGBA, another filter, or a flag it does not
  implement, normalisation among them. The milestone that needs one adds it.

Two kinds of memory carry a descriptor, and they are not interchangeable:

- **Allocator memory** comes from the pool's allocator and owns its device
  memory.
- **A borrowed wrapper** is ordinary memory holding a descriptor that points
  at device memory someone else owns, as `PreviewGpuSurface.cpp:215` builds
  with `gst_buffer_new_wrapped_full`, and as the mux builds for every batch.
  Its destroy notification keeps the owner alive.
- Shared: copying allocator memory copies the descriptor, not the pixels, and
  the copy does not keep the device memory alive. The SDK's allocator provides
  map, unmap and share only, so GStreamer's own copy does that. The AMD
  allocator has a copy callback that does the same and counts, and
  steady-state playback must show none.
- AMD-only: only the whole of an allocator memory can be shared. GStreamer
  adds a memory's offset to the pointer a map returns, so a share of part of
  it would map to the middle of the descriptor.
- A hazard, not a dependency: copying a borrowed wrapper also copies only the
  descriptor. No first-party consumer copies one. The same happens without a
  copy being asked for: a write map of a read-only wrapper, or of memory two
  buffers share, makes GStreamer swap in a copy of the descriptor and drop the
  owner's keep-alive. No first-party code does that today.

Pools. Every pool is a `GstBufferPool` with a maximum, and nothing on the video
path allocates device memory per frame. Each pool and what bounds it:

| Pool | Bounded by | Today |
| --- | --- | --- |
| VA surfaces out of each reader's `vapostproc` | The reader's `appsink` allocation reply, from `VaVideoReaderConfig` | `maximum_output_surfaces` caps each negotiated pool. The shared graph setting is `runtime.amd.graph_reader_pool_frames`, eight per camera. Legacy pull pipelines use the driver's allocation policy |
| Converter output, in the graph | `output-buffers` | Default 4 compiled into the element; moves to the baseline |
| Converter output, at the decode position | `pre-converter-output-buffers`, as NVIDIA bounds its source-position converter | From the memory profile, where it is 1. The mux takes up to three buffers from a camera before it blocks, so the converter's pool is the bound in front of it, not the mux's queue |
| videoprep output | `num-output-buffers` plus `output-pool-extra-buffers` | The first lives in the structural YAML, which carried the tag until unit 7 of [the plan](gpu-backend-one-application-plan.md#unit-7-the-structural-files), and was to get a first-party home at milestone 5; the second is in the baseline, with a default of four compiled into the element. The play tracker runs in place and has no output pool |
| VA output surfaces at sinks | `VaOutputPool`'s configured size | In the baseline under `runtime.amd` |

The videoprep algorithm base builds an output pool from the negotiated caps,
GPU id, batch size and buffer bounds. The shared
`//src/gst-plugins/gst-videoprep/algorithm-base:custom_library_factory_test`
loads a real algorithm DSO, runs the caps hooks, acquires one NVMM descriptor
from its native RGBA pool and returns the buffer before unloading the library.
It checks property and EOS dispatch, and rejects missing modules and symbols.
The GPU suite runs it against the pinned AMD pool and the installed NVIDIA SDK.
It also runs `runtime_output_failure_test` with the shared asynchronous worker.
An allocation wait wakes for a returned buffer, flush or shutdown. A failed
runtime size posts its original error before another input arrives and a flush
after that fatal error cannot restart generation.

The GPU suite also runs `cropper_prep_test` on both backend batch APIs.
A nonmatching frame between two tracked frames must retain its position in
the box list. The diagnostic crop/resize must honor the source and destination
rectangles and both device row pitches.

Sharing and retention:

- Shared: a consumer that puts a pooled buffer's memory into a second buffer
  attaches `GstParentBufferMeta`, as `WritableHeader` does. Without it, a
  pooled buffer that comes back while the second still holds the memory is
  freed, and the next acquisition allocates device memory again. With it, or
  when the second buffer is released first, the pool keeps the buffer. The
  suite shows all three on a pool of one, on both backends. The AMD pool
  counts the buffers it frees this way, and steady-state playback must show
  none.
- Videoprep copies frame and batch metadata onto independent hardware,
  software and inserted outputs. GStreamer's metadata-only deep-copy flags
  skip input memory owners without copying any pixel memory. An in-place
  frame keeps its parent references. The shared `independent_output_test`
  retains both the inserted and ordinary hardware outputs while it reacquires
  the upstream pool's sole allocation. With an in-place output, the same
  acquisition waits for the downstream reference. These cases
  passed on both AMD cards, desktop CUDA and Jetson.
- A tap must never hold a producer's only buffer. A tap holds up to two: one
  in its leaky queue and one in the element behind it. The graph builder
  sizes a tapped pool for its consumer plus two per tap, and where the
  profile fixes a pool at one buffer, the tap's first element copies into the
  preview's own surface. The streaming runner's preview taps meet none of
  that. Each is behind a queue of one that is not leaky, except a Program
  preview that is the only Program output, which has no queue; none copies
  into a surface of its own; and the Stitched tap holds a pool of one, the
  stitcher's where the run writes no stitched archive and the Program path's
  own converter where it does. What keeps that from stopping the run is the
  bridge: a Stitched or source preview takes the pair and releases it rather
  than wait for a surface, so of the previews only Program's can hold the run
  up, though a side preview that is converting still paces the run by how
  long that takes. An archive's bridge waits as Program's does.
  `docs/amd-gpu.md` describes what they do.

Acquisition:

- AMD: the VA reader hardware test holds all two or eight postprocessor outputs,
  observes the next read wait, returns one, and checks it recycles the same
  DMA-BUF memory. An interrupted pull can seek with an old frame still held
  once a preroll slot is available. Permanent cancellation releases a waiting
  read even when every frame is still held at shutdown. A change of chapter
  can start another negotiated pool while a consumer still owns an old frame.

- Shared: acquisition from an exhausted pool waits. It does not drop frames
  and does not allocate past the maximum.
- Shared: the wait ends when a buffer returns, when the element is flushed, or
  when shutdown begins. In the last two cases the caller gets a flushing
  result and drops its work. `CustomAlgorithmBase::AcquireOutputBuffer` does
  this today.
- Shared: a caller that asks not to wait gets `GST_FLOW_EOS` from an exhausted
  pool. videoprep reads that as "exhausted" (`CustomAlgorithmBase.cpp:672-691`).
- AMD-only: a pool that fails to start because one of its first buffers
  could not be allocated frees the ones it did allocate. GStreamer's pool
  leaves them queued, and stop only runs for a pool that started. The case
  has the library refuse the second surface, checks that the refusal
  happened, and counts the surfaces left, so it does not depend on how much
  device memory is free.
- Shared: the pool's configuration is caps, a minimum that may be below the
  maximum, and `memtype`, `gpu-id` and `batch-size`. The converter also sets
  `bl-output`, `contiguous-alloc` and `clear-chroma`, which the AMD pool
  accepts and ignores.

## 3. Lifecycles

Stop, seek and abort are three different things. Two ordering constraints hold
in all of them:

- Whatever waits is woken before the thread that would join it.
- An element releases its last reference to a buffer only after every GPU
  operation it queued on that buffer has completed. The shared videoprep
  completion fence enforces this for the stitcher, play tracker and cropper;
  the AMD edge elements follow the same rule.
- An element releases an input it refuses. `GstBaseTransform` hands
  `submit_input_buffer` the buffer for good, and an algorithm that turns one
  down, as every videoprep algorithm does once it has failed, has not kept
  it: the shared videoprep element releases it. A refused input that is kept
  holds its source's pool buffers, and a source that waits for its own pool
  cannot be stopped.

The `videoprep_element_test` gate loads a compatible worker DSO by path in
the real element. A missing library or an incompatible algorithm fails the
transition to READY. The same element can then start a valid worker. It
preserves the input GPU memory and timestamp across in-place processing, and
a READY restart creates a fresh worker. The stopped algorithm remains
available for the CLI's post-NULL telemetry commit until a new run starts
or the element is destroyed. Its destructor runs before the DSO is closed.
A second case has no source element: the test thread gives the element's sink
pad its stream's events and an input that fails the worker, then one more
input, and requires the element to have released that one when the call
returns. A source would answer the failed push with EOS, which waits in a sink
that never prerolled while it holds the pad's stream lock.

**Graceful stop** drains. Sources stop admitting new pairs and send EOS.
Everything already admitted flows through; nothing is flushed and nothing is
dropped. Paused output clocks are resumed first. Each sink finishes, and
outputs are committed only after that. Teardown follows.

**Seek** quiesces and keeps. Flush-start drops work in flight and wakes every
waiter. Work of the old generation completes before its buffers are released.
In the elements that stay, which is everything downstream of the mux, workers
stay alive, pools stay allocated, and compiled models and stitch allocations
are kept. The chain in front of the mux is replaced, converter included, and
takes its worker and pool with it. Flush-stop resets what section 5 lists.
videoprep already behaves this way: it drops stale work by generation and
keeps its worker.

**Abort** cancels. Waiters are woken, workers are joined, GPU work completes,
references are dropped and pools deactivate. Deactivation does not wait for a
buffer someone else still holds: that buffer stays valid and its device memory
is freed when it comes back, as `VaOutputPool` and GStreamer's pool already
do. The allocator outlives the last buffer.

Cases: a seek and an abort while a pool is exhausted; an abort while a sink or
tap still holds a buffer; a seek while the converter is using an imported VA
frame; a graceful stop while paused, which must lose no admitted frame.

## 4. VA imports

`VaHipFrame` is one use of a VA surface from HIP. Until milestone 4 it imported
the surface for that use and freed the import afterwards. Freeing an import is
a `hipFree`, which waits for the whole device. Per frame that serialises the
GPU: in the measurements below at 3840x2160, with HIP busy beside it, one such
free took 19 ms on the RX 9060 XT and 100 ms on the Radeon 780M on average,
against a quarter of a millisecond on an idle GPU.

The streaming graph imports through one library facility instead, and nothing
on the video path imports any other way. The facility is `VaHipFrame::Import`
itself. `AmdVideoStages`, `RinkMapHip` and `CameraImages` call it as they did;
what changed is who owns the import behind a use. The converter, the HIP to VA
conversion, the archive watermark and the preview sink are new importers and
start on it.

`runtime.amd.va_import` names how a process imports. The process sets it before
its first import: there is no mode until then, and an import without one is
refused. A process has one mode, so that no surface has imports of two kinds,
and another mode is refused while any use or any kept import is alive.

- `kept`, which the baseline ships: the rules below.
- `kept-checked`: the same, and every use after the one that imports asks the
  driver again what the surface is. See below.
- `per-use`: an import for each use, freed after it. That is the path every
  test ran before the facility, and the fallback.

The rules of a kept import:

- One import per pooled VA surface, stored on the surface's `GstMemory` as
  qdata, created on first use and destroyed with the memory. gst-va exports a
  surface once at allocation and recycles its memory until the pool stops, so
  the memory is a stable identity. GStreamer stops a pool when the last buffer
  out of it has come back, so a frame held past a stop keeps the pool's
  surfaces, and with them their imports, until it is released. A stream can
  also change its pool as it runs. With gst-va 1.24.2 the import suite's
  ten-bit stream, stopped and started again, comes from a new pool from its
  second keyframe on; its eight-bit stream keeps its pool, and with gst-va
  1.28.2 both do. The pool it leaves loses its imports as its surfaces come
  back, and the new pool's are made as they are first used.
- Creation is serialised. One surface has several users, possibly on
  different threads: a tap's converter and the stitch converter read the same
  surface, and the watermark and the rink map write one the conversion just
  wrote.
- The import holds no buffer reference and no stream, and forms no ownership
  cycle with the memory it hangs on. It is destroyed on the VA pool's
  schedule, on any thread, possibly after the element that created it is
  gone.
- It keeps what `VaHipFrame` did before: destruction on the device it was
  created on, export descriptors it owns, validation of every object and
  plane, and completion on every failure path. What depends on the export
  alone is validated once, before anything is imported into HIP. What depends
  on a buffer's metadata is validated at every use, by the same arithmetic. A
  use on another HIP device than the import's is refused.
- It is exported once, for reading and writing, whatever its first use is. A
  surface has readers and writers and one import, and gst-va itself exports a
  surface for both at allocation.
- Every use waits for the producer before reading, with `vaSyncSurface`, and
  keeps the surface until its own GPU work has completed. A write requires an
  exclusively owned buffer, as before, and completes the HIP stream before the
  buffer leaves the element.

Whether a HIP import stays valid while its surface is reused had been shown by
no test, because every one freed the import first. It was measured before the
facility was written, on a Radeon 780M with ROCm 10.2.0, Mesa 26.0.8, kernel
7.0 and gst-va 1.28.2, and on an RX 9060 XT with ROCm 6.4.1, Mesa 25.0, kernel
6.8 and gst-va 1.24.2. One stream in which every block of luma changes with
every frame was decoded as the readers decode. Each frame was read through HIP
in the decoder's own thread, the moment the postprocessor handed it over, and
again after every wait there is. The same on both, at 640x352 and 3840x2160,
idle and with HIP and VA work beside it:

- Through a mapping kept across reuse of its surface, after `vaSyncSurface`:
  no frame read early.
- Through the same mapping with no wait: every frame read early on an idle
  GPU. The wait is not optional.
- A poll of the surface's DMA-BUF waits as `vaSyncSurface` does, and after
  `vaSyncSurface` it never had anything left to wait for. The facility does
  not poll. amdgpu records the fence of every submission that names a buffer
  as a writer of it, so a VA or GL reader of the same surface would make a
  poll wait too.
- The import of one use waits a second time, in the kernel, when HIP maps the
  buffer. A kept import does not, which leaves `vaSyncSurface` as the only
  producer wait. A driver whose `vaSyncSurface` did not wait could read early.
  The first case below reads each frame as early as a use can and compares it
  exactly, which is how every read without a wait was found on an idle GPU. A
  pass says the frames were whole when they were read under those conditions,
  not that a wait took place: with the GPU busy, reads without a wait were not
  always early.

The measurements exported each surface for reading. The facility exports for
reading and writing, and the suite is what runs that.

The cases are in `//src/libs/gpu/vaapi:va_import_test` unless another test is
named. Each runs under all three modes, and every other hardware test that
imports runs its whole body under each too.

- Many frames through a pool of K surfaces: K imports, none freed while the
  pool runs, and every frame equal to the decoder's own download of it into
  host memory, which no import has a part in. `per-use` makes and frees one
  import a frame instead, and the same counts say so.
- Two readers that both use a surface first, at once: one import, the same for
  both. The two are held where each has found no import and neither has made
  one, through a hook the facility has for this test.
- A pool stop and restart, which every chapter change causes: every import is
  freed at the stop, and the stream is read again through new ones. The
  reader, playlist and stereo tests change chapters and seek under each mode.
- A frame held past the stop, read again on another thread after the stream
  that imported it and the pipeline that made it are gone, and released on a
  thread that never used HIP.
- The write direction: frames written through HIP into pooled output surfaces,
  each surface written several times, and read back exactly through a CPU
  mapping of its DMA-BUF. Each write is queued behind work its stream has yet
  to do, so a use that ended without waiting would leave nothing written; a
  surface whose first use reads is written by its second. Through an encoder
  it is `va_hip_frame_test`, `va_program_output_test` and
  `va_program_sink_test`.
- Several users of one surface, on three threads and three streams: a writer,
  a second writer over part of it, and a reader. With the rink map it is
  `rink_map_gpu_test`, whose overlay draws on the frame its fixture wrote
  before a reader and an encoder take it. The watermark and a tap are not AMD
  importers yet, and the case with all three enabled is owed when they are.
- On a busy GPU: the first case again with HIP and VA work beside it, both
  seen to run throughout.
- What is refused: a decoder's own surface where the driver exports it tiled,
  as the 780M's does, by the modifier its export gives, while the RX 9060 XT's
  exports it linear and it is taken; and each thing an export or a buffer can
  say that the facility cannot use, by an export altered on its way in. The
  suite asks the driver itself what each surface exports and holds the
  facility's record to it.

A stale mapping raises no error, so `kept-checked` exports the surface again
at each use after the first and compares every field of the export with the
kept one: the format, the size, the numbers of objects, layers and planes, the
layer's format, each object's identity, size and modifier, and each plane's
object, offset and pitch. An object's identity is the device and inode of its
descriptor: one DMA-BUF has one inode, and two surfaces have two. A difference
refuses the use and names the field. The suite alters each field of an export
in turn and sees each refused.

The baseline does not ship that mode. Cost is not the reason: in the
measurements an export, with a look at its descriptors, took 3 to 21
microseconds on average and 40 at most. The reason is what it cannot detect,
which is what it would be relied on for:

- A use that read before its producer had finished. The comparison is of
  storage, not of content.
- A driver that brings exported storage up to date only when it is asked to
  export. The mode's own export would hide exactly that, so the content cases
  have to pass without it, and do.
- Anything that changes between the check and the end of the use.

And gst-va cannot give a memory another surface, and neither driver ever
exported a surface differently. The mode is for qualifying a driver and for
looking into wrong video.

`VaImportCountsNow()` counts the imports made, the imports freed and the uses
checked, with the uses and the kept imports alive. Playback through kept
imports makes one for each surface of a pool and frees none until the pool
stops.

A driver that fails these cases runs `per-use`, which is the path tested before
the facility, and what that costs it is recorded when it is found.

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
  `AmdVideoStages.cpp` does today. `VaVideoFrame` now retains the physical
  URI and source PTS before the playlist rebases its time. The source input
  header pins the original VA buffer, shares its exact memories and preserves
  the decoder's video layout. The pair PTS, duration and decoded sequence are
  on that header. The corrected orthogonal display matrix is per buffer.
  The fixed DMA caps include `hstream-display-transposed` so the converter
  can negotiate displayed dimensions before receiving the corresponding
  buffer. `VaStereoSourcePump` feeds one appsrc pair per graph generation.
  It prepares both headers before enqueueing either and waits until the
  first left buffer reaches the mux sink before the right appsrc can send
  its initial caps. The decode converter still owes per-buffer orientation.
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
does on its source-only seek path (the flush-stop in `SeekLink` of
`deepstream_seek.cpp`, the tracker's events in `seek_runtime_sources` of
`PipelineApp.cpp`).
The SDK's mux is never flushed today, and this keeps it that way. In the AMD
launcher the readers inside `VaStereoVideo` seek in place; what is replaced
is the `appsrc`, converter and mux chain. In the one application the stereo
source element is replaced whole, through the steps of the sources' seam
that replace NVIDIA's bin (`amd_sides/SeekSteps.h`). The old element's
reader goes to the new element, whose thread seeks it to the place asked
(`amd_sides/LentReader.h`); where the old element left none, or one of other
cameras, or one of whose chapters' files has changed since it was made, the
new element's thread makes its own. The new source is held
until the application has
published the replacement, so that its first pair is the picture the seek
completes on. A launch's first element can be given a reader too: one that
a step of model preparation opened ahead of the pipeline and placed where
that element begins (`amd_sides/ReaderAhead.h`). Its thread does not place
such a reader again, because a placing leaves a reader in a state that
depends on its time alone and nothing has read the reader since; what the
source side guarantees to the graph is as above, and the first pair is the
first pair at or after the start. NVIDIA also has a fallback that rebuilds
the whole graph (`PipelineApp.cpp:10257`); AMD's equivalent is to stop with an
error, as the next paragraph says, until a feature needs more.

A failed seek leaves the graph stopped with an error. It never resumes on old
sources. `VaStereoVideo::Read` accepts a seek predicate. The VA reader checks
it around each bounded pull and while advancing to the next chapter.
Interruption discards a partial pair and requires a fresh seek. Permanent
cancellation still retires the reader. The pump's interrupt wakes a
backpressured publisher and reaches the predicate of an active stereo read.
The graph owner still has to join that thread, flush and replace the source
chain, and reset downstream state before acknowledging the seek.

Source taps for the Source preview channels were to sit on the VA side,
before the converter, as NVIDIA's sit on decoder surfaces, pinning no HIP
pool. The streaming runner's tee sits after the converter and the mux
instead, so each branch holds a batch buffer whose memories are the
converter's.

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
- The HIP decode-position mode reads the per-buffer camera matrix from section
  5. It samples 4:2:0 in coded coordinates, writes RGB directly in display
  order and consumes the matrix. Its caps use the displayed dimensions and
  pixel aspect ratio. The hardware element test checks all eight matrices in
  consecutive chapters with explicit nonsquare pixel aspect ratios.
- The in-graph mode calls `NvBufSurfTransform`, which is written here on AMD.
- The library conversion writes into a surface it is given, and scales as it
  converts, so the 4K and mobile branches need no intermediate frame. It
  creates no VA display and no pool. Section 8 says who calls it and why it is
  not an element.

Both element modes on AMD:

- Keep the property surface the graph sets: `flip-method`, the source and
  destination crops, `interpolation-method`, `output-buffers`. The design
  lists which interpolation names each milestone delivers.
- Take matrix, range and chroma siting from input caps. On output they set the
  caps values that are right for the output format: an RGB output does not
  inherit a YUV matrix. The output surface's colour format is the pool's
  choice from those caps, as in section 2, and the element does not write
  another over it. A conversion whose input colorimetry is unknown fails
  negotiation.
- Carry the batch and sequence metadata of the input buffer to the output.
  A HIP-to-HIP resample also carries the packed RGB colour metadata.
  The mux copies whatever `GstMeta` its
  input carries into the frame's metadata, and every later copy copies it
  again, so a `GstParentBufferMeta` let through here would pin a VA surface
  for as long as any copy of the batch's metadata lives.
- Accept, on the sink, every format and size the main graph produces, because
  inactive preview branches still forward caps queries.

Cases: output colorimetry per mode; dimensions under each orientation;
metadata carried; a buffer held across a renegotiation.

The archive watermark draws on the encoder input, as on NVIDIA. On AMD that is
the VA surface, through the import facility in section 4. The stitched archive
bridge draws the shared glyph commands into its private NV12 or P010 surface
after conversion, on the same stream and before the encoder fence. Both GPUs
check NV12 UV ordering and padding. On AMD, the camera-to-archive test decodes
the marked HEVC file and checks the red glyph region. The Program archive
bridge takes the mark already drawn on the full-sized Program by the cropper.
Its 4K and mobile copies resize that mark with the rest of the image wherever
they are smaller than Program; under the shipped AMD sizes they carry it
unresized.

The AMD stitched archive bin accepts the uncropped panorama at a dedicated tee
branch. A bounded queue precedes the zero-copy demux. The device's hardware
HEVC sink caps for linear NV12 or P010 supply the width and height bounds to
the shared encoder-fitting calculation. Conversion writes directly to the VA
surface at that size. The saved-calibration test holds the panorama pool to
one slot and checks both cameras, the six-frame archive timeline, and BT.2020
transfer and primaries after decoding.

The HIP graph converter and the archive sink share four-point Lagrange
cubic and normalized Lanczos-3 reconstruction. Source coordinates are
pixel centers. The CPU oracle sums taps from clamped neighbors independently
on each axis. Native DeepStream GPU checks on x86 and Jetson compare the
eight-bit color codes at image boundaries and at interior impulses. The
direct-to-VA test checks both luma and chroma in the actual pool buffers.
AMD maps Algo4 to nearest; the SDK’s Algo4 and default sampled a 64-to-96
pixel impulse differently on both NVIDIA hosts.

## 7. Batching

`hstreamlosslessmux` is the SDK's mux source with this repository's patches,
on both backends: from the installed SDK on NVIDIA and from the pin on AMD,
through one build recipe. `hstreambatchdemux` likewise. So a statement here is
not a requirement on a new element. It is what first-party code relies on, and
the repository's mux tests check it on both backends.

The mux has modes. The statements below are for the settings the application
gives it: `batch-size` 2, one surface per frame, `sync-inputs` off,
`frame-num-reset-on-eos` and `frame-num-reset-on-stream-reset` off,
`attach-sys-ts` on, and adaptive batching, which is the mux's default and the
application does not change. The tests also run it with `sync-inputs` on,
where the batch's timestamp is taken another way.

Pads and stream:

- Shared: request sink pads `sink_%u`. The number is the source id and need
  not be contiguous. `batch-size` is a property.
- Shared: its own stream on the source pad: stream-start, caps and segment
  before the first batch, and a plain EOS after every input has ended.
- Shared: stopping and starting again repeats that sequence. `frame_num`
  restarts at zero only when `frame-num-reset-on-eos` is set. The tests set
  it; the application sets it to false and gets a `frame_num` of zero at a
  seek from a new mux instead.
- Shared: the first input to negotiate gives the mux its source caps: format,
  size, frame rate and `batch-size`, without colorimetry. Later inputs are not
  compared. That frame rate is the step of the mux's own timestamps.
- Shared: an input buffer is one memory whose read map is the descriptor, with
  `numFilled` of at least one, no batch metadata of its own, and a valid PTS,
  which becomes `buf_pts`. The mux raises a fatal error on an input with
  nothing filled.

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
- Shared: the mux's caps do not carry colorimetry. A surface's colour format
  identifies its storage. AMD packed camera frames also carry the negotiated
  RGB transfer and primaries in the per-frame metadata. A post-demux VA
  encoder uses that value and checks any explicit branch colour caps against it.

The surface descriptor carries `numFilled` and `batchSize`. With adaptive
batching `batchSize` is the number of inputs that had not ended when the
batch's descriptor was allocated, times the surfaces per frame, whatever
`batch-size` says (`nvstreammux_batch.cpp:307-328`). It is fixed then, so an
input that ends while the batch is filled does not change it. The stitcher
requires it to be even. `max_frames_in_batch` in the metadata is the larger of
`batch-size` and the number of inputs the mux has, ended ones included.

The batch buffer's own timestamp is the mux's, not an input's. With
`sync-inputs` off it is a counter that steps by the frame duration, truncated,
from an offset that is set as inputs become active. It carries no duration.
Whatever needs a frame's time takes `buf_pts` from the frame's metadata, which
the stitcher keeps. Per-frame fields, all shared:

| Field | Value |
| --- | --- |
| `pad_index`, `source_id` | The sink pad's number |
| `batch_id` | The entry's position in the surface |
| `frame_num` | Per-pad count from zero |
| `buf_pts` | The input buffer's PTS |
| `ntp_timestamp` | System time when the input buffer reached the mux, not when the batch left it (`gstnvstreammux.cpp:354`). The NVIDIA application sets `attach-sys-ts` by default and telemetry stores the value |
| `source_frame_width`, `source_frame_height` | The input's size |
| `num_surfaces_per_frame` | 1. The stitcher rejects anything else |

The batch carries `num_frames_in_batch` and `max_frames_in_batch`.

Events first-party code consumes, and who sends each:

| Event | Sent by | Consumer |
| --- | --- | --- |
| Pad-added, after that input's stream-start and before its first buffer | The mux | The stitcher and the videoprep base |
| Stream-start, when that input's own arrives | The mux | The stitcher |
| Stream-EOS, when an input ends | The mux | The stitcher and the videoprep base |
| Pad-deleted, when a pad is released | The mux | The videoprep base |
| Stream-reset | The mux, re-emitting one it receives. The NVIDIA source bin sends it on a reconnect; recorded playback never produces one | The stitcher |
| Flush-stop, and the tracker's pad-deleted and pad-added at seek | The application, on both backends | The play tracker, which reads `hstream-preserve-playtracker`; the tracker |

Queries: batch size and number of streams.

Live inputs need the SDK's deadline, which the lossless patch turns off. It
comes back as a mode of the same element when live inputs arrive, not before.

## 8. The AMD sink side

Today's AMD sinks are separate pipelines behind an `appsrc`, in
`VaProgramSink`: bounded VA output surfaces, cancellable backpressure, HEVC and
AAC into MP4, mux EOS, and the GL preview. They are qualified and stay. What
connects the streaming graph to one is a bridge, and this is its contract.

The end of a branch:

- Each output branch of the graph ends in a first-party sink element that
  hands one buffer to the bridge and keeps nothing. It is not `appsink`.
  `appsink` keeps a reference to the last sample it handed out until the next
  one arrives, and the low-memory profile gives the stitcher and the cropper a
  pool of exactly one buffer: the cropper would wait for a buffer the sink
  releases only when the cropper's next frame arrives. Nor does a flush wake a
  pull on `appsink`.
- The handoff is one slot. The streaming thread waits in the sink until the
  bridge has taken the buffer, which is the branch's backpressure.
- A flush or a change to READY ends the streaming thread's wait and withdraws
  its buffer. A change to PAUSED does not: it parks the thread with its
  buffer, through the base class's preroll wait, and the same buffer is
  offered again in PLAYING. The bridge's wait ends on any of these and on its
  own wake, which leaves the streaming thread alone: a frame is often waiting
  in the slot while the bridge works on the one before it, and a pause or a
  mute must not lose it.
- Events arrive in order with buffers. The bridge sees flush-stop there, and
  that is the boundary between seek generations.
- The sink does not synchronise to the clock. Pacing is the VA sink's.

Threads and ownership:

- A bridge owns one `VaProgramSink` and one thread. Every sink operation
  except `Cancel` happens on that thread: `Acquire`, `Push`, `PushAudio`,
  `SetPaused`, `SetAudioMuted`, `SetWindow`, `SetPreviewVisible`,
  `PreviewReady`, `ResetTimeline`, `Finish` and destruction. The sink
  requires exactly that (`VaProgramSink.h:41-44`). Those that are not a
  frame's submission run between submissions, which is the same wait as a
  seek's below.
- No streaming thread calls the VA sink.

The VA pool:

- The sink's pool stays the only owner of VA output surfaces. For each frame
  the bridge calls `Acquire`, runs the HIP to VA conversion of section 6 into
  that surface, and calls `Push`.
- That is why HIP to VA is a library call and not an element: an element would
  need the sink's pool and would call it from a streaming thread.
- The pool's bound therefore covers everything from the conversion onward, as
  it does today. Upstream of the handoff the bound is the graph's HIP pools.
- The acquired surface is exclusively owned, so `Push` gets the writable
  buffer it requires. The HIP input is only read.

Time:

- A frame's time is its `buf_pts`, from the frame metadata the stitcher keeps,
  and its duration comes from the pair clock's rate. The batch buffer's own
  PTS is the mux's counter and has no duration, and `Push` retires the sink on
  a missing duration or a time that does not increase.

Audio against video:

- The bridge supplies audio through the end of each video frame before it
  takes the next video buffer, as the CLI does today
  (`AmdPipelineApp.cpp:702-727`). The sink's compressed queues are sized for
  that interleaving and keep their sizes. "Through the end" is the sample
  nearest that end for every output but a paced preview with audio, which is
  given every sample that begins before the frame ends
  (`media/AudioCoverage.h`): the paced mapping presents a picture only once
  it has the audio up to the picture's end.
- At a graceful stop it supplies audio up to the end of the last video frame,
  then calls `Finish`.
- Today one loop reads audio once and pushes it to every output; beside a
  paced preview with audio it then reads the one sample more that the preview
  takes at once and an archive with the next pair. With a bridge
  for each sink, either each bridge has its reader or one bridge serves all
  sinks. Milestone 7 chooses.

Pause, seek and abort:

- A pause is acknowledged only when the bridge is between submissions. The
  streaming runner first waits until every output has taken every pair it
  submitted, and until the Program path has finished each where no output
  takes its picture. It then pauses each bridge and the scoreboard camera's
  clock, and acknowledges last.
- Only preview and discard outputs can seek; seeking is refused while
  encoding, as today.
- At a seek the application interrupts each bridge and waits for its
  acknowledgement before it lets the new generation in. Today's CLI needs
  none of this, because it services commands between frame submissions. The
  streaming runner does it. It first lets the outputs take every pair it
  submitted. Then come `BeginSeek` on every bridge and the graph's flush under
  the same sequence number. A run with recorded audio whose new place has a
  pair then calls `SetAudioOrigin`, before that pair is pushed, with the
  pair's time plus the audio camera's synchronisation offset.
- The interruption has to reach the bridge wherever it is. Waiting for a
  buffer, it is woken through the handoff. `Acquire` and `PushAudio` wait on
  the sink's own pool and queues and see no flush in the graph.
  `VaProgramSink::InterruptTimeline` wakes both immediately on preview and
  discard. Submissions return `Aborted` until the owning thread resets the
  timeline. `va_program_sink_test` covers a full pool, a stalled audio queue
  and a fresh timeline after each interruption. `Cancel` remains permanent.
- Once woken, the bridge drops what it holds, calls `ResetTimeline` on its own
  thread, which clears the wake, and acknowledges.
- A buffer's generation is the one that was current when the bridge took it,
  recorded before any work on it. The bridge checks it again before `Push`
  and drops the buffer if a seek has begun since. A buffer never acquires a
  newer generation by waiting.
- `Cancel` is for abort only.

Graceful stop:

- The graph is PLAYING first. In PAUSED the last frame would be held as
  preroll with EOS behind it.
- An output is finished when its bridge returns from `Finish`, not when the
  bus reports EOS, which a sink can post before the last buffer has been
  converted.
- The graph goes to NULL only after every bridge has returned. Outputs are
  committed after that.

Other statements:

- Audio keeps its own path, `AudioPlaylist` into the bridge, on the video
  chapter clock.
- The streaming application keeps the `HSTREAM_AMD_FRAME` record. Both gate
  tests match it.

Cases beyond those above: a producer pool of one buffer, where the second
frame must arrive; and a seek while the bridge waits, in each of its three
waits.

An encoder inside the AMD graph is not needed through cutover. The browser
preview at milestone 11 is the first that is.

## 9. Inference and tracking elements

The opt-in AMD `hminfer` occupies the primary detector position. The
[32-frame comparison](panorama-detector-qualification.md) exercises its raw
objects in isolation against NVIDIA's primary GIE. The shipped hockey-roles
FP32 configuration passed in full-frame and two-tile mode. The CrowdHuman
FP16 configuration missed the numerical gate in both modes. Both AMD cards
also missed the low-memory NVIDIA hockey-roles FP16 reference in both modes.

- Reads the same inference YAML through `ProgramDetectorSettings`.
- Writes one object per detection through the SDK's metadata functions:
  `unique_component_id` from the configuration, `class_id`, `confidence`,
  `obj_label`, `rect_params`, `detector_bbox_info.org_bbox_coords`, and
  `object_id` set to `UNTRACKED_OBJECT_ID`. Sets `bInferDone` on the frame.
- With tiling enabled, submits the two tiles as one batch-two tensor, merges
  them with the shared `detection::MergeTileProposals`, and writes ordinary
  detections. NVIDIA's primary bin uses the region objects and merge probe in
  `TiledInference.cpp`. Two-tile mode requires `interval=0`.
- Full-frame inference honors `interval`. A frame it skips gets no detections, and the tracker's
  behaviour on such a frame is part of `hmtracker`'s contract below.
- Attaches the detection snapshot to every frame, an empty one where it found
  or ran nothing. Telemetry fails a frame that has none.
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

What the application's two bins hand on. The NVIDIA application reads an
object's border behind its detector's and its tracker's bin: the Program
cropper draws a player's box in the colour the player's object carries. An
object that leaves the SDK's detector element carries a border of width 3,
red and opaque, and no background, where the model's configuration names no
colour; an object the SDK's tracker element adds itself, on a frame the
detector passed by, leaves it with the border its class's detected objects
have (the two plugins' sources in NVIDIA's public repository at the pinned
commit: `src/gst-plugins/gst-nvinfer/gstnvinfer_meta_utils.cpp`,
`src/gst-plugins/gst-nvtracker/nvtracker_proc.cpp`).

- `hminfer` and `hmtracker` give an object no border.
- In the one application the AMD side's detector bin and tracker bin give
  every object of the detector's component that border as the buffer leaves
  the element (`GiveDetectionBorders`, `amd_sides/ProgramBins.h`), under the
  batch's lock, in the metadata every reference of the buffer shares. So
  what each of the two bins hands on carries it on both backends. No launch
  of the one application reaches the tracker's own objects yet: its
  start-up refuses a detector that passes frames by, so only
  `amd_program_bins_test` holds the border on them.
- The AMD launcher's graph has the two elements without the bins: there an
  object has no border until the play tracker colours it, which the launcher
  asks for whenever it draws the players.
- Not read on AMD: a colour the model's configuration names (`border-color`,
  `bg-color`). No shipped configuration names one.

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
  from an NVIDIA SDK directory, or if more than one base library is mapped.
  The SDK's libraries define the same symbol names as the base library, and a
  base library of another pin holds a second copy of the state, so either in
  the process is an error even when nothing has gone wrong yet.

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
| Sink bridge | Section 8, with a producer pool of one and a seek in each of the bridge's waits | AMD |
| Saved stereo graph | `saved_stitcher_graph_test` checks mixed camera input, retained output and the fitted HEVC branch. `va_stereo_seek_reference` measures the frozen 8K input with and without seeks. | AMD |
| Primary detector | The [raw object reports](panorama-detector-qualification.md) bind each input to its PNG digest and compare full-frame and two-tile inference against the published thresholds. | TensorRT and MIGraphX |

The batching tests select inputs according to the backend.
`hstream_lossless_nvstreammux_inputs_test` uploads raw frames through
`nvvideoconvert`; on AMD it uses a test-only element that uploads into
surfaces. The production AMD converter consumes device-backed video.
`uri_multiple_mux_inputs_test` links the tagged source bin and stays an NVIDIA
test. `HStreamBatchDemuxTest` checks P010 and RGB10A2 caps and verifies the
stitched dimensions and batch size after camera caps change.

## Carried into the milestones

The notes below record the tests delivered for each milestone and the
acceptance criteria that still need coverage.

Milestone 1b:

- The licence check denies a file whose first 4,000 bytes carry the tag, and
  one that carries the proprietary wording without it. A file the audit holds
  out is on a list the check reads, since it has no tag to find.
- The ROCm test set asserts that it is not empty and names what it skipped.

Milestone 2, merged: the library's limited exports and the
symbol test over its consumers; the counts of descriptor copies and of pool
discards; completion shown without a waiting read, for the transform and the
copy; the stream a transform waits for; session parameters per thread, through
the getter; the surface suite's observations asserted where a first-party
caller depends on them; the manifest naming every definition, patch and the
notice, with the build applying the patches from it, a check of the build
file and a comparison of the copies the build made; the re-pin steps, the
NOTICE audit among them.

The shared metadata suite exercises classifier labels, cross-frame parent
links, parent removal and both destruction orders for each copy operation in
section 1. `hstream_mux_metadata_test` stamps an uploaded input's decoded sequence
at the mux pad, follows the batch into both branches of a tee, and checks
that releasing the source or its metadata-only copy destroys that owner's
nested buffer while the other still carries the sequence.

The surface suite now exercises a blocking acquire on a pool of one through
buffer return, flush and deactivation. The copy and GPU transform cases pass
borrowed entry descriptors and check the selected owner's pixels and its
untouched neighbouring entry.

Milestone 3, when plugins first link the base library:

- `//buildfiles/tests:staged_plugin_test` loads a relocated plugin in a fresh
  GStreamer process. Its initializer registers the batch metadata type. On
  ROCm the test also verifies that the loader mapped exactly one base library
  and that its device and inode match the staged copy.
- The versioned name makes a plugin built against another pin fail to load
  only when that other library is not on the path. If both are found, both
  are mapped and the process has two copies of the state. Section 10's walk of
  mapped objects also confirms that exactly one base library is mapped. It
  cannot be checked after `gst_init`: a plugin's file is opened when one of
  its elements is first created, not when the registry is read.
- The NVIDIA application fails startup with the base library mapped. Until
  plugins link it, nothing can bring it into an NVIDIA process: it does not
  build outside the ROCm configuration.
- AMD launches choose a host- and GStreamer-version-specific registry or use
  the parent process's explicit registry. The CLI checks the required VA and
  reader plugins after `gst_init` and adds the plugins for its selected sinks.
  A missing or blacklisted module fails startup by name. The runtime exec
  test repairs a plugin while preserving its size and mtime and checks both
  the stale blacklist and a fresh registry.
- `.bazelrc` gives every binary a run path into the NVIDIA SDK's directory,
  ROCm ones included. It comes off AMD binaries.

Milestone 3:

- Whether the compile definition for the stream type reaches a kernel that
  includes the transform header, through `gpu_library`'s HIP compile.
- The AMD surface suite checks `default` against nearest pixel centres and
  `algo2` against a CPU area average. It covers fractional and mixed-axis
  scales, crops, packed 8- and 10-bit values, alpha and padding. The archive
  branch's end-to-end check belongs with the output graph.

Milestone 4, done with the import facility: `hmrinkmap`, the scoreboard camera
and the legacy renderer moved together, since a process imports one way; the
checking mode's default and what it cannot detect, in section 4; and
`make test-amd-import` for the manual AMD hardware tests that import.

The in-graph converter resamples and crops homogeneous RGBA and RGB10A2
batches, including RGB8/10 conversion in the resampling kernel. It also takes
the high-bit stitcher's blue-first BGR10A2 batches, as an input alone, and
gives RGBA: the Program path's eight-bit copy of a ten-bit panorama. The
shared surface test compares every channel code, including the SDK’s low-bit
alpha behavior, on NVIDIA and AMD. It clears the destination crop exterior on the transform stream and
keeps explicit, full-range RGB colorimetry in caps. The packed-resample test
loads the real element, checks the SDK-backed path on NVIDIA and the HIP path
on AMD, and includes the SDK's packed-byte bilinear boundary behavior. It
checks the fixed flip property with all seven orientations in both depths,
including geometry of full-frame object boxes. Rotated crops with a nonzero
origin preserve the SDK’s measured metadata behavior.

The decoder mode derives a single packed format and geometry from negotiated
VA input. A real two-input mux test establishes camera zero in 8-bit, then
adds a differently sized 10-bit camera and inspects both batch entries.
Another case holds the old output through a resolution and depth change and
checks that each frame retains its own negotiated RGB color metadata. The
per-buffer affine and caps carry each chapter’s display axes as in section 6.

The one-camera `va_camera_encode_graph_test` runs an eight-frame Main10
BT.2020 file through the VA playlist and camera header, the decode converter,
the lossless mux, the batch demux, the branch handoff and the VA encoder.
The mux stores transfer/primaries on the frame and the demux restores them
to its outgoing buffer. The bridge reads that value and rejects a missing
value or disagreement with explicit branch caps. The descriptor's packed
format remains the SDK's 709-labelled storage enumeration. Every frame
reuses the same one-slot HIP pool across mux and demux. The gate checks that
the pool releases its allocation with zero discards or descriptor copies.
It reopens the resulting HEVC file and checks all eight PTS, luma/chroma
samples, bit depth and BT.2020 signalling. Stereo pool bounds, oriented
inputs, the stitcher and the production Program graph have separate gates.

`VaStereoSourceBin` builds the two camera appsrcs, their converters and the
lossless mux as one detachable bin. The caller supplies each camera’s display
geometry and flips, the device and the queue/pool bounds. Each converter
negotiates packed RGBA from NV12 or RGB10A2 from P010.
The mixed-camera test links the bin’s output pad into a real pipeline.

`VaStereoGraphSource` drives seeks with that bin and the same stereo reader.
It interrupts the old pump, cancels any paced mapping, flushes the retained
downstream pad, retires the old bin and drops its pending messages and EOS.
Other queued messages reach the controller's handler before the replacement
starts. A matching flush-stop resets running time and preserves play-tracker
state. The hardware case holds a batch downstream through forward and backward
seek requests, checks both old pools have retired at flush-stop, and verifies
new source PTS and zero-based pair clocks. Failed positioning or destroying
the driver stops the graph and wakes upstream paced mapping. The same pipeline
can start with a fresh driver. A source retired during asynchronous preroll
cannot be promoted to PLAYING by a pending parent state transition.
Tracker events, telemetry and scoreboard rebinding belong to their consumers.

The real stereo pump/mux gate uses a 384×192 left camera at 25 fps and a
256×128 right camera at 50 fps. The left recording spans two chapters.
The first left buffer reaches the mux before right caps on each new graph.
Each batch has one frame per camera, with the original geometry, chapter
URI and physical PTS, plus the common zero-based sequence and pair clock.
A full run, a forward seek to the chapter boundary and a backward seek
reuse the stereo reader with fresh graph generations. Each packed pool
uses a single stable allocation across the generation, with zero discards
or descriptor copies. The test ends at the mux output.

The two-camera `decode_element_test` holds both demux outputs while it
reacquires each camera’s single-slot VA pool and overwrites its original
DMA-BUF. The demux views still point at the two packed batch entries and
retain their previous pixel values. Milestone 6 repeats this lifetime check
with the Program output.

The branch handoff sink passes the original buffer to one reader from
`render`. Its test runs a pool of one through pause/resume, flush, EOS and
READY, including mux-counter timestamps outside the camera segment. The
`VaProgramBridge` test covers pause and flushing interrupts and muxes
recorded audio into the VA archive.

Additional milestone 4 cases:

- If the AMD backend shares the NVIDIA backend's surface-to-surface code, it
  also needs `NvBufSurfaceMemSet` and the three
  `compute-hw` values.
- The bounded VA reader flushes an exhausted pool before preroll. Section 2
  covers recycled surfaces, cancellation, and the seek deadline when every
  caller retains its frame.
- The reader and stereo suites interrupt a stalled decoder pull and the
  individual polls of a right-camera chapter change. Both cameras restart
  together at the requested position.

Milestone 5:

The shared `StitcherPriv` algorithm builds on HIP. Its existing test now drives
the HIP worker through an allocation failure after a queued input read and
checks that pooled inputs stay protected until the stream completes. A padded
RGBA fixture checks the production post-stitch rotation on CUDA and HIP.
That is the eight-bit canvas. The high-bit canvas is turned by its two
conversion kernels and by the calibration image's, and
`high_bit_stitch_kernel_test` holds them on both backends to the same
rotation about the canvas's middle: quarter and half turns, and turns by a
few degrees with their empty corners.
The AMD `saved_stitcher_graph_test` links the built-in `hmstitcher` factory
to the shared element and both camera bins. With 384×192/25 and 256×128/50
inputs, it checks each camera's independently predicted BT.2020 pixel in the
448×192 GPU panorama, both physical frame identities and the saved Hugin
generation. Equal-color cameras retain BT.2020 transfer and primaries on
the single output frame’s metadata buffer for demux. Forward and backward
flushing seeks keep the same stitcher and one-slot output allocation. Both input depths run under all three
VA import modes. The [8K reference](reference-run.md#stereo-source-memory-during-a-seek)
also checks every stitched frame's saved generation, physical camera clocks,
device allocation and reuse across seeks. Its measurement ends at the stitcher.

- The camera branches start in a fixed order. Which camera's caps reach the
  mux first decides the mux's own caps, and two `appsrc` threads race for it;
  with a mixed-size pair the stitcher would renegotiate differently from run
  to run.
- The harness sets the buffer counts the low-memory profile selects. The AMD
  CLI does not read `gpu_memory_profile` today.
- At a seek, the pools of the chain that is retired are freed before the
  replacement allocates. Peak memory was measured across two retained seeks on the 8 GiB card.

Milestone 6:

- The saved AMD stereo graph drives `hmfieldmask → hmtracker → vpplaytracker
  → playcropper` across forward and backward seeks. Each Program frame
  retains the camera timestamp, carries its applied transform and owns a
  separate RGBA8 allocation. The pre-crop panorama still feeds the archive.
  `scoreboard_camera_test`, `scoreboard_warp_cuda_test` and
  `playcropper_player_overlay_test` exercise the same algorithms on both
  backends, including live and recorded independent scoreboard video.

- The shipped hockey-roles FP32 detector passed on both AMD GPUs in both modes.
  For the person-only CrowdHuman model, the FP16 comparison used the same 32 pinned hockey frames.
  On the RX 9060 XT and Radeon 780M, both modes missed the design's 99%
  matched-box tolerance. Only the full-frame runs had unmatched boxes outside
  the confidence band. The qualification fixture keeps the same input
  buffer through the detector and checks snapshots on skipped frames.
  [Inputs, protocol and results](panorama-detector-qualification.md)
- The AMD `panorama_tracker_test` checks box geometry, confidence, the raw
  snapshot, buffer identity and increasing IDs across a source reset. The
  NVIDIA `nvdcf_panorama_test` runs the same skip and reset sequence against
  the SDK's visual tracker. [Fixture and measured ID behavior](amd-gpu.md#tracking-and-shared-program-policy)
- `hminfer`, `hmfieldmask` and `hmtracker` write metadata in passthrough.
  The saved stereo graph checks the field mask with a second reference to
  the same buffer. It verifies pruned and retained objects, the detector
  snapshot and the arena metadata across seeks. An in-place element that
  is not passthrough copies a shared input buffer: a deep copy of the batch
  metadata for every frame, and a parent reference on pooled input.

Milestone 7:

- The order inside one bridge submission: convert, overlays, one wait on the
  stream, the generation check, then `Push` or drop. `Push` consumes the
  surface even when it fails, so the wait comes before both, and the HIP input
  is released after it.
- The rink map and the watermark draw on the VA surface the conversion just
  wrote. No graph element can stand there, so the bridge calls them.
- The interpolation aliases the parser accepts today, `cubic`, `bicubic`,
  `super`, `lanczos`, `nicest`, their underscore spellings and the numeric
  forms, are accepted wherever the canonical names are.
- The archive comparison needs more of the container than `Mp4VideoTrack`
  exposes today.

Milestone 8:

- Which of the two preview presenters draws Program's boxes.
- The AMD package's own RUNPATH, and the check that everything it needs
  resolves.
