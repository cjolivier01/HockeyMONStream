#pragma once

#include "hstream/src/libs/gpu/VectorTypes.h"

#include <cstddef>

namespace hm::scoreboard {

// Video surfaces may carry zero alpha even when their RGB pixels are valid.
// Make the extracted scoreboard opaque before warping it, so the warp's
// transparent border remains available to the final overlay.
cudaError_t make_scoreboard_opaque(uchar4* pixels, size_t pitch, int width, int height, cudaStream_t stream);

// Bilinear warping against a transparent black border premultiplies edge RGB.
// Convert it back to straight alpha for cudaOverlayPitch's source-over blend.
cudaError_t unpremultiply_scoreboard(uchar4* pixels, size_t pitch, int width, int height, cudaStream_t stream);

} // namespace hm::scoreboard
