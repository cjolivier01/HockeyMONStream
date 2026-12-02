#pragma once

namespace hm::gpu {
// The input caps describe coded dimensions. A camera source announces a
// transposition here before its first buffer with the new display geometry.
inline constexpr char kDisplayTransposed[] = "hstream-display-transposed";
} // namespace hm::gpu
