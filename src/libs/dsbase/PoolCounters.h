#pragma once

// AMD only. What the base library counts for this process, so that a graph or a
// test can assert on it: two things the video path must not do in steady
// state, and how many surfaces are allocated.

#ifdef __cplusplus
extern "C" {
#endif

// How many times GStreamer has copied a pooled surface's memory. Such a copy
// copies the descriptor and not the pixels, and the copy does not keep the
// device memory alive, exactly as with the SDK's allocator.
unsigned long hm_dsbase_descriptor_copies(void);

// How many buffers a pool has freed when they came back to it, instead of
// keeping them. GStreamer's pool does that to a buffer whose memory was
// replaced or is still shared with another buffer, and the next acquisition
// then allocates device memory again. Buffers freed because the pool stopped
// are not counted.
unsigned long hm_dsbase_pool_discards(void);

// How many surfaces NvBufSurfaceCreate has made that NvBufSurfaceDestroy has
// not yet freed.
unsigned long hm_dsbase_live_surfaces(void);

// For tests of what happens when device memory runs out, without having to run
// it out: the nth surface NvBufSurfaceCreate is asked for from now on is
// refused, once. Zero withdraws a refusal that has not happened yet.
//
// The count is the process's. A creation on any thread takes a turn, so a
// request left standing refuses whoever comes nth. A creation refused for its
// arguments, its layout or its GPU takes none.
//
// Returns how many creations the request it replaces still had to wait for:
// zero when its refusal has happened, or when there was none.
unsigned long hm_dsbase_refuse_surface(unsigned long nth);

#ifdef __cplusplus
}
#endif
