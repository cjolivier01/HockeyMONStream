#pragma once

// AMD only. Two things the video path must not do in steady state, counted for
// this process so that a graph can assert that neither moves while it plays.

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

#ifdef __cplusplus
}
#endif
