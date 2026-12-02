#include "hstream/src/apps/apps-common/EncoderDimensionFit.h"

#include <algorithm>

namespace hm {

std::optional<std::pair<guint, guint>> fit_encoder_dimensions(
    guint width,
    guint height,
    const EncoderDimensionLimits& limits) {
  if (width < 2 || height < 2 || limits.max_width < 2 || limits.max_height < 2)
    return std::nullopt;
  const double scale = std::min({1.0, double(limits.max_width) / width, double(limits.max_height) / height});
  auto dimensions = [&](double factor) {
    return std::make_pair(static_cast<guint>(width * factor) & ~1U, static_cast<guint>(height * factor) & ~1U);
  };
  auto fitted = dimensions(scale);
  auto within_budget = [&](const auto& size) {
    return !limits.max_macroblocks ||
        guint64((size.first + 15) / 16) * ((size.second + 15) / 16) <= limits.max_macroblocks;
  };
  if (!within_budget(fitted)) {
    double low = 0;
    double high = scale;
    for (int i = 0; i < 48; ++i) {
      const double mid = (low + high) / 2;
      if (within_budget(dimensions(mid)))
        low = mid;
      else
        high = mid;
    }
    fitted = dimensions(low);
  }
  if (fitted.first < std::max(2U, limits.min_width) || fitted.second < std::max(2U, limits.min_height))
    return std::nullopt;
  return fitted;
}

} // namespace hm
