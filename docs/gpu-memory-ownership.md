# GPU allocation and scratch ownership

Owned device storage uses `cudaMallocAsync` / `cudaFreeAsync`, or the corresponding
HIP APIs. Allocations, consumers and frees on a known stream stay ordered on that
stream. Player analytics, rotation scratch, scoreboard image pools and overlay
uploads use their processing stream directly.

Some public APIs have no stream parameter and promise ready storage on return.
`gpu::AllocateDeviceReady` uses the async allocator on the explicit legacy stream
and waits for that allocation. `gpu::FreeDeviceReady` selects the allocation's
GPU, waits for its consumers, enqueues the free, waits for retirement, and restores
the caller's GPU. These are explicit lifetime boundaries, not per-frame scratch
allocation policy. Cupano and jetson-utils retain the same contract for their
streamless image and buffer interfaces. Passing a stream to `CudaMat` keeps its
existing stream-ordered contract; that stream must outlive the matrix. Streamless host uploads explicitly finish before
nonblocking consumers may read them; pageable copies alone do not guarantee that.

Pinned host storage and CUDA arrays keep their own allocation APIs. Imported VA
DMA-BUF mappings are not allocator-owned memory: HIP requires `hipFree` to unmap
the pointer returned by `hipExternalMemoryGetMappedBuffer` before destroying the
external-memory handle. Third-party SDK internals retain their own allocators.

Run the source audit across the related checkouts:

```sh
python3 scripts/check_gpu_allocations.py . ../hm-cupano ../jetson-utils
```

The scratch audit found and repaired these lifetime problems:

- Compact gathered stitching retained unused full-resolution remap images. Those
  images are released after the optional tap table succeeds and restored only
  when a fallback needs them.
- Post-stitch rotation retained its image after rotation was disabled. The zero
  angle path now retires that image on the processing stream.
- The old KMCUDA wrapper's deleter was disabled. It now releases owned pointers
  on their GPU and preserves borrowed pointers. Its managed transpose scratch is
  replaced with per-device storage; the small CPU norm check explicitly downloads
  its sample instead of using managed memory.
- Jetson-utils NVMM linearization never recorded its allocation size, causing
  repeated allocation, and never released the final scratch at destruction.
- Jetson-utils ring-buffer allocation failures retained earlier allocations and
  stale size/memory-kind state. Partial failure now cleans up before a retry.
- Jetson-utils colormap initialization retained allocations after host allocation
  or upload failure. Failed initialization now rolls back both allocations.

Pyramids, loaded model bindings, glyph atlases and enabled preview mask caches are
bounded storage retained for reuse and released with their owners. Borrowed
stitching output remains valid only until the next process call or destruction.
`device_ownership_test`, `ring_buffer_test`, the nonblocking gathered-fallback
checks and the portable GPU suite cover ownership, retry and stream ordering.
