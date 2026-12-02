#pragma once

#include <glib.h>

#include <optional>
#include <utility>

namespace hm {

struct EncoderDimensionLimits {
  guint min_width{2};
  guint min_height{2};
  guint max_width{0};
  guint max_height{0};
  // NVENC reports a per-frame budget in 16x16 macroblocks. Zero means no extra budget.
  guint max_macroblocks{0};
};

std::optional<std::pair<guint, guint>> fit_encoder_dimensions(
    guint width,
    guint height,
    const EncoderDimensionLimits& limits);

} // namespace hm
