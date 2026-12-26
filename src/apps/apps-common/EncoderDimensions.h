#pragma once

#include <gst/gst.h>

#include "hstream/src/apps/apps-common/EncoderDimensionFit.h"

namespace hm {

// Query the selected GPU/codec, without relying on nvv4l2enc's unbounded pad templates.
std::optional<EncoderDimensionLimits> query_encoder_dimensions(GstElement* encoder, bool hevc, guint gpu_id);

// nvvideoconvert's compute-hw for an archive's converter, which changes the format and, past the encoder's
// limits, the size: 1 is the GPU (CUDA), 2 is VIC. x86-64 and ARM64/SBSA have the GPU alone. On the Jetson
// VIC converts every archive, packed 10-bit and 8-bit, in NVMM and without CPU readback: the SDK's GPU
// converter does not take RGB10A2/BGR10A2 surface arrays, and on Jetson Linux 39.2.2 it faults the GPU when
// it is asked for the baseline's algo2 filter together with a change of both size and format. See
// docs/stitched-archive-resolution.md.
constexpr int archive_converter_compute_hw(bool jetson) {
  return jetson ? 2 : 1;
}

// Whether this build is the Jetson's: aarch64 with surface arrays and VIC, not ARM64/SBSA.
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
inline constexpr bool kArchiveConverterOnJetson = true;
#else
inline constexpr bool kArchiveConverterOnJetson = false;
#endif

// Resize only inside this branch's converter, when the actual upstream CAPS arrive. `main10` is the archive's
// depth; both depths take the same converter.
bool install_encoder_dimension_limit(
    GstElement* converter,
    GstElement* caps_filter,
    const EncoderDimensionLimits& limits,
    bool main10 = false);

} // namespace hm
