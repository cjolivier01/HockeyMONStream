#pragma once

#include <cmath>
#include <cstdint>

#include "hstream/src/libs/gpu/Runtime.h"

namespace hm::gpu {
// Four-point Lagrange and six-tap Lanczos-3, both centred on the pixel.
// Extend the edge samples when the kernel straddles the boundary.
template <bool Lanczos>
struct PackedInterpolationAxis {
  static constexpr int taps = Lanczos ? 6 : 4;
  int first;
  float weight[taps];

  __device__ PackedInterpolationAxis(int at, int source, int destination) {
    const double centre = (static_cast<double>(at) + .5) * source / destination - .5;
    const int base = static_cast<int>(floor(centre));
    const float t = static_cast<float>(centre - base);
    first = base - (taps / 2 - 1);
    if constexpr (Lanczos) {
      if (t == 0.f || t == 1.f) {
        for (int i = 0; i < taps; ++i)
          weight[i] = i == taps / 2 - 1 + int(t) ? 1.f : 0.f;
        return;
      }
      constexpr float pi_over_three = 1.0471975511965977462f;
      float sum = 0;
      for (int i = 0; i < taps; ++i) {
        const float r = i - (taps / 2 - 1) - t;
        // In sinc(r)*sinc(r/3), sin(pi*r) alternates in sign at these
        // integer offsets. Its magnitude cancels when the weights normalize.
        weight[i] = (i % 2 ? 1.f : -1.f) * sinf(pi_over_three * r) / (r * r);
        sum += weight[i];
      }
      for (auto& value : weight)
        value /= sum;
    } else {
      weight[0] = -t * (t - 1) * (t - 2) / 6;
      weight[1] = (t + 1) * (t - 1) * (t - 2) / 2;
      weight[2] = -(t + 1) * t * (t - 2) / 2;
      weight[3] = (t + 1) * t * (t - 1) / 6;
    }
  }
};

// Return channels in their input code units. The caller chooses its own
// output encoding after reconstruction. The supplied pointer starts at the
// source crop and pitch still describes its backing allocation.
template <bool Lanczos>
__device__ float4 InterpolatePacked(
    const void* source,
    size_t pitch,
    int width,
    int height,
    int x,
    int y,
    int target_width,
    int target_height,
    bool ten) {
  const PackedInterpolationAxis<Lanczos> across(x, width, target_width), down(y, height, target_height);
  const unsigned bits = ten ? 10 : 8, mask = (1u << bits) - 1;
  float4 result{};
  for (int j = 0; j < down.taps; ++j) {
    const auto offset = static_cast<size_t>(max(0, min(down.first + j, height - 1))) * pitch;
    const auto* row = reinterpret_cast<const uint32_t*>(static_cast<const unsigned char*>(source) + offset);
    float4 line{};
    for (int i = 0; i < across.taps; ++i) {
      const uint32_t p = row[max(0, min(across.first + i, width - 1))];
      const float w = across.weight[i];
      line.x += w * (p & mask);
      line.y += w * ((p >> bits) & mask);
      line.z += w * ((p >> (bits * 2)) & mask);
      line.w += w * (p >> (bits * 3));
    }
    const float w = down.weight[j];
    result.x += w * line.x;
    result.y += w * line.y;
    result.z += w * line.z;
    result.w += w * line.w;
  }
  return result;
}
} // namespace hm::gpu
