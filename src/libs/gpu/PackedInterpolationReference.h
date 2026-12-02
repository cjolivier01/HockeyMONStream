#pragma once

#include <algorithm>
#include <cmath>

namespace hm::gpu::testing {
// Independent double-precision reference. Sum the basis weights assigned
// to the input pixel, including taps replicated at the two image edges.
inline double InterpolationWeight(bool lanczos, int source, int size, int output, int target) {
  const double at = (output + .5) * size / target - .5;
  const int radius = lanczos ? 3 : 2, first = static_cast<int>(std::floor(at)) + 1 - radius;
  double total = 0., contribution = 0.;
  for (int i = first; i < first + 2 * radius; ++i) {
    double w = 1;
    if (lanczos) {
      const double u = std::acos(-1.) * (at - i);
      w = u == 0 ? 1. : (std::sin(u) / u) * (std::sin(u / 3) / (u / 3));
    } else {
      for (int j = first; j < first + 2 * radius; ++j)
        if (i != j)
          w *= (at - j) / (i - j);
    }
    total += w;
    if (std::clamp(i, 0, size - 1) == source)
      contribution += w;
  }
  return contribution / total;
}
} // namespace hm::gpu::testing
