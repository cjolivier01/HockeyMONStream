#pragma once

#include <gst/gst.h>

#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
#include <string>
#endif

#include "hstream/src/apps/apps-common/EncoderDimensionFit.h"

namespace hm {

// Query the selected GPU/codec, without relying on nvv4l2enc's unbounded pad templates.
std::optional<EncoderDimensionLimits> query_encoder_dimensions(GstElement* encoder, bool hevc, guint gpu_id);

// nvvideoconvert's compute-hw for an archive's converter, which changes the format and, past the encoder's
// limits, the size: 1 is the GPU (CUDA), 2 is VIC. x86-64 and ARM64/SBSA have the GPU alone. On the Jetson
// VIC converts every archive, packed 10-bit and 8-bit, in NVMM and without CPU readback: the SDK's GPU
// converter does not take RGB10A2/BGR10A2 surface arrays, and on Jetson Linux 39.2.2 it faulted the GPU every
// time it was asked for the baseline's algo2 filter, or for cubic, with a change of both size and format in
// one request. See docs/stitched-archive-resolution.md.
constexpr int archive_converter_compute_hw(bool jetson) {
  return jetson ? 2 : 1;
}

// Whether this build is the Jetson's: aarch64 with surface arrays and VIC, not ARM64/SBSA.
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
inline constexpr bool kArchiveConverterOnJetson = true;
#else
inline constexpr bool kArchiveConverterOnJetson = false;
#endif

// nvv4l2h264enc's and nvv4l2h265enc's output-io-mode for an archive's hardware encoder: how the frames the
// converter made reach it. 2 is mmap, 5 is dmabuf-import. The sink bin asked for mmap wherever a sink's
// configuration named no mode, and YAML has no key for one; x86-64 and ARM64/SBSA keep that. The Jetson's
// encoders import: there, on Jetson Linux 39.2.2, a frame handed to an encoder in mmap mode came out of the
// stream spread over the height these encoders code, the next multiple of 32 rows for nvv4l2h265enc and of
// 16 for nvv4l2h264enc, and cut at its own height, so a 2160-row HEVC picture showed its first 2144 rows
// over 2160, one row repeated every 136, and never its last 16. An imported frame, or one handed over in
// the element's default mode, came out row for row. See docs/stitched-archive-resolution.md.
constexpr int archive_encoder_io_mode(bool jetson) {
  return jetson ? 5 : 2;
}
// This build's. The sink bin asks for it wherever a sink's configuration names no mode or names mmap (a
// key-file can name one, YAML cannot), so on the Jetson every hardware file encoder imports.
inline constexpr int kArchiveEncoderIoMode = archive_encoder_io_mode(kArchiveConverterOnJetson);

// What the Jetson's VIC takes of an archive's conversion, as measured on Jetson Linux 39.2.2 with VIC alone,
// the same for every filter and for packed 10-bit as for 8-bit: a source of at most 16384 on a side
// (16384x16384 is converted; 16385 on either side is refused), reduced by at most 16 to 1 on each axis by
// itself (exactly 16 is converted, as 6400x3200 to 400x200; 16002 wide to 1000, or 3258 high to 202, is
// refused). The SDK refuses the rest, and in the application that is no error on the bus but a run that makes
// no frame: the application has to refuse such a conversion itself.
constexpr guint kVicLargestSourceSide = 16384;
constexpr guint kVicLargestReduction = 16;
constexpr bool vic_converts(guint source_width, guint source_height, guint width, guint height) {
  return source_width <= kVicLargestSourceSide && source_height <= kVicLargestSourceSide &&
      guint64{source_width} <= guint64{width} * kVicLargestReduction &&
      guint64{source_height} <= guint64{height} * kVicLargestReduction;
}

// Only the Jetson's build checks a conversion against these, and it alone has the rest of the check: no bound
// of the GPU converter was measured, and x86-64 and ARM64/SBSA compile what they compiled before it.
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)

// Why VIC does not take a conversion, as a sentence for the error that refuses it.
inline std::string vic_refusal(guint source_width, guint source_height, guint width, guint height) {
  const std::string source = std::to_string(source_width) + "x" + std::to_string(source_height);
  if (source_width > kVicLargestSourceSide || source_height > kVicLargestSourceSide)
    return source + " is larger than the " + std::to_string(kVicLargestSourceSide) +
        " on a side that the Jetson's converter (VIC) takes";
  return source + " to " + std::to_string(width) + "x" + std::to_string(height) + " is a reduction of more than " +
      std::to_string(kVicLargestReduction) + " to 1 on an axis, which the Jetson's converter (VIC) does not make";
}

// A derived Program copy is the Program fitted inside a ceiling: 3840x2160 for the 4K copy, the configured one
// for the mobile copy. Why VIC would not make it, or nothing: it makes it, or a size is not known yet.
inline std::optional<std::string> derived_copy_refusal(
    guint program_width,
    guint program_height,
    guint ceiling_width,
    guint ceiling_height) {
  const auto fitted = fit_encoder_dimensions(program_width, program_height, {2, 2, ceiling_width, ceiling_height});
  if (!fitted || vic_converts(program_width, program_height, fitted->first, fitted->second))
    return std::nullopt;
  return vic_refusal(program_width, program_height, fitted->first, fitted->second);
}

#endif

// Resize only inside this branch's converter, when the actual upstream CAPS arrive. `main10` is the archive's
// depth; both depths take the same converter. On the Jetson a conversion VIC does not take is refused at
// those CAPS, as an error on the bus that names it.
bool install_encoder_dimension_limit(
    GstElement* converter,
    GstElement* caps_filter,
    const EncoderDimensionLimits& limits,
    bool main10 = false);

} // namespace hm
