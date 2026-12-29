// One archive's settings from the application's parse of its sink (ArchiveSettings.h).
// docs/gpu-backend-one-application-plan.md, unit 26.
#include "src/apps/hstream-cli/amd_sides/ArchiveSettings.h"

#include <algorithm>
#include <cstdint>

#include "hstream/src/libs/common/VideoBitrate.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"

namespace hm::application::amd {
namespace {
constexpr char kBuilder[] = "create_sink_bin";

// The 4K copy's bound is the format's own, as in NVIDIA's sink: not a setting.
constexpr guint kUhdWidth = 3840;
constexpr guint kUhdHeight = 2160;

// The route as a sentence begins with it.
std::string The(ArchiveRoute route) {
  switch (route) {
    case ArchiveRoute::kProgram:
      return "The Program archive";
    case ArchiveRoute::kProgram4K:
      return "The 4K Program copy";
    case ArchiveRoute::kProgramMobile:
      return "The mobile Program copy";
    case ArchiveRoute::kStitched:
      break;
  }
  return "The stitched archive";
}

std::string Size(int64_t width, int64_t height) {
  return std::to_string(width) + "x" + std::to_string(height);
}
} // namespace

const char* ArchiveRouteName(ArchiveRoute route) {
  switch (route) {
    case ArchiveRoute::kProgram:
      return "program";
    case ArchiveRoute::kProgram4K:
      return "program-4k";
    case ArchiveRoute::kProgramMobile:
      return "program-mobile";
    case ArchiveRoute::kStitched:
      break;
  }
  return "stitched";
}

std::optional<ArchiveRoute> ArchiveRouteOf(NvDsSinkType type) {
  switch (type) {
    case NV_DS_SINK_ENCODE_FILE:
      return ArchiveRoute::kProgram;
    case NV_DS_SINK_ENCODE_PROGRAM_4K_FILE:
      return ArchiveRoute::kProgram4K;
    case NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE:
      return ArchiveRoute::kProgramMobile;
    case NV_DS_SINK_ENCODE_STITCHED_FILE:
      return ArchiveRoute::kStitched;
    default:
      return std::nullopt;
  }
}

absl::StatusOr<ArchiveSettings> ResolveArchiveSettings(
    const NvDsSinkSubBinConfig& sink,
    const ArchiveSource& source,
    const ArchiveEncoders& encoders,
    unsigned default_keyframe_interval) {
  const auto route = ArchiveRouteOf(sink.type);
  if (!route)
    return absl::InvalidArgumentError(
        "A sink of type " + std::to_string(static_cast<int>(sink.type)) + " is no archive");
  const NvDsSinkEncoderConfig& encoder = sink.encoder_config;
  const std::string the = The(*route);
  const bool mobile = *route == ArchiveRoute::kProgramMobile;

  if (encoder.preview_bin || encoder.preview_endpoint)
    return Unsupported(kBuilder, "an archive sink that is given a browser's preview target");
  // The mobile copy is H.264 from the device's encoder whatever its sink names: NVIDIA's builder makes it
  // so, for a sink some older settings name otherwise.
  if (!mobile) {
    if (encoder.enc_type != NV_DS_ENCODER_TYPE_HW)
      return Unsupported(kBuilder, "an archive from a software encoder (enc-type)");
    if (encoder.codec == NV_DS_ENCODER_MPEG4)
      return Unsupported(kBuilder, "an MPEG-4 archive (codec)");
    if (encoder.codec != NV_DS_ENCODER_H264 && encoder.codec != NV_DS_ENCODER_H265)
      return Unsupported(
          kBuilder, ("an archive of codec " + std::to_string(static_cast<int>(encoder.codec)) + " (codec)").c_str());
    if (*route == ArchiveRoute::kStitched && encoder.codec != NV_DS_ENCODER_H265)
      return Unsupported(kBuilder, "a stitched archive that is not HEVC (codec)");
  }
  const bool hevc = !mobile && encoder.codec == NV_DS_ENCODER_H265;

  if (source.width < 2 || source.height < 2 || source.rate_n <= 0 || source.rate_d <= 0)
    return absl::InvalidArgumentError(
        the + " needs the size of its picture and the pair clock's rate, not " + Size(source.width, source.height) +
        " at " + std::to_string(source.rate_n) + "/" + std::to_string(source.rate_d));

  // The picture before the encoder's own bounds.
  int64_t width = source.width, height = source.height;
  if (encoder.width || encoder.height) {
    switch (*route) {
      case ArchiveRoute::kProgram:
        break;
      case ArchiveRoute::kProgram4K:
        return Unsupported(
            kBuilder, "a size of its own for the 4K Program copy, which is Program inside 3840x2160 (width, height)");
      case ArchiveRoute::kProgramMobile:
        return Unsupported(
            kBuilder,
            "a size of its own for the mobile Program copy, which is Program inside its ceiling (width, height)");
      case ArchiveRoute::kStitched:
        return Unsupported(
            kBuilder,
            "a size of its own for the stitched archive, which is the panorama as its encoder takes it (width, height)");
    }
    // A sink's size scales the Program archive. Either of the two stands in for Program's, and the two
    // together keep Program's shape: another shape would show another field of view.
    if (encoder.width)
      width = encoder.width;
    if (encoder.height)
      height = encoder.height;
    if (width * source.height != height * source.width)
      return Unsupported(
          kBuilder,
          ("a Program archive of another shape than Program's (" + Size(width, height) + " of a " +
           Size(source.width, source.height) + " Program; width, height)")
              .c_str());
  }
  if (*route == ArchiveRoute::kProgram && ((width | height) & 1))
    return absl::InvalidArgumentError(the + " needs an even width and height, not " + Size(width, height));

  const auto& device = hevc ? encoders.hevc : encoders.h264;
  if (!device)
    return absl::UnavailableError(
        std::string("The AMD device has no ") + (hevc ? "HEVC" : "H.264") + " encoder: " + the +
        " cannot be made on it");
  hm::EncoderDimensionLimits bounds = device->sizes;
  if (*route == ArchiveRoute::kProgram4K) {
    bounds.max_width = std::min(bounds.max_width, kUhdWidth);
    bounds.max_height = std::min(bounds.max_height, kUhdHeight);
  }
  if (mobile) {
    // The mobile copy's ceiling is configured, so none is no ceiling to fall back to.
    if (!encoder.max_output_width || !encoder.max_output_height)
      return absl::InvalidArgumentError(the + " needs its output ceiling (max-output-width, max-output-height)");
    // Its interval is resolved from seconds against the cameras' rate, and its bitrate is its own: the
    // parser's default interval and no bitrate are a sink nothing resolved.
    if (!encoder.iframeinterval_set)
      return absl::InvalidArgumentError(the + " needs its resolved keyframe interval (iframeinterval)");
    if (encoder.iframeinterval < 1 || encoder.iframeinterval > static_cast<guint>(G_MAXINT) || encoder.bitrate < 1)
      return absl::InvalidArgumentError(
          the + " needs a positive bitrate and keyframe interval, not " + std::to_string(encoder.bitrate) + " and " +
          std::to_string(encoder.iframeinterval));
    bounds.max_width = std::min(bounds.max_width, encoder.max_output_width);
    bounds.max_height = std::min(bounds.max_height, encoder.max_output_height);
  }
  const auto fitted = width <= G_MAXINT && height <= G_MAXINT
      ? hm::fit_encoder_dimensions(static_cast<guint>(width), static_cast<guint>(height), bounds)
      : std::nullopt;
  if (!fitted)
    return absl::InvalidArgumentError(
        the + "'s picture, " + Size(width, height) + ", does not fit what its encoder takes (" +
        Size(bounds.min_width, bounds.min_height) + " to " + Size(bounds.max_width, bounds.max_height) + ")");

  ArchiveSettings settings;
  settings.route = *route;
  settings.sink_id = static_cast<int>(sink.sink_id);
  settings.hevc = hevc;
  settings.width = static_cast<int>(fitted->first);
  settings.height = static_cast<int>(fitted->second);
  settings.sync = sink.sync != 0;

  uint64_t bits = 0;
  const hm::BitratePerPixel ratio{encoder.bitrate_per_pixel_numerator, encoder.bitrate_per_pixel_denominator};
  if (ratio.valid()) {
    // No bits where they pass what a number holds, and none where they round to nothing.
    const uint64_t scaled = hm::scale_bitrate(ratio, fitted->first, fitted->second).value_or(0);
    if (!scaled)
      return absl::InvalidArgumentError(
          the + "'s bitrate cannot be made of the cameras' bits a pixel (" + std::to_string(ratio.numerator) + "/" +
          std::to_string(ratio.denominator) + " over " + Size(fitted->first, fitted->second) + ")");
    bits = std::min<uint64_t>(scaled, G_MAXINT);
  } else if (encoder.bitrate > 0) {
    bits = static_cast<uint64_t>(encoder.bitrate);
  } else {
    return Unsupported(
        kBuilder, "an archive at its encoder's own bitrate: its sink names none and the cameras state none (bitrate)");
  }
  uint64_t kilobits = bits / 1000 + (bits % 1000 != 0);
  if (device->maximum_bitrate_kbps)
    kilobits = std::min<uint64_t>(kilobits, device->maximum_bitrate_kbps);
  settings.bitrate_kbps = static_cast<unsigned>(kilobits);

  settings.keyframe_interval = encoder.iframeinterval_set ? encoder.iframeinterval : default_keyframe_interval;
  if (settings.keyframe_interval < 1 || settings.keyframe_interval > static_cast<unsigned>(G_MAXINT))
    return absl::InvalidArgumentError(
        the + " needs a positive count of frames for its keyframe interval, not " +
        std::to_string(settings.keyframe_interval) + " (iframeinterval)");

  if (encoder.interpolation_method_set) {
    const gint method = encoder.interpolation_method;
    if (method < static_cast<gint>(program::ArchiveInterpolation::kNearest) ||
        method > static_cast<gint>(program::ArchiveInterpolation::kDefault))
      return absl::InvalidArgumentError(
          the + " names no scaling filter: " + std::to_string(method) + " (interpolation-method)");
    settings.interpolation = static_cast<program::ArchiveInterpolation>(method);
  }

  if (!encoder.output_file_path || !*encoder.output_file_path)
    return absl::InvalidArgumentError(the + " has no file (output-file)");
  settings.path = encoder.output_file_path;
  return settings;
}

absl::StatusOr<unsigned> DefaultKeyframeInterval(const YAML::Node& document) {
  const char* key = "runtime.amd.output.keyframe_interval";
  try {
    // What is no number, a map and a key that is not there among it, throws.
    const auto frames = document["runtime"]["amd"]["output"]["keyframe_interval"].as<int64_t>();
    if (frames >= 1 && frames <= G_MAXINT)
      return static_cast<unsigned>(frames);
  } catch (const YAML::Exception&) {
  }
  return absl::InvalidArgumentError(std::string(key) + " must be a positive count of frames");
}

std::string ArchiveRecord(const ArchiveSettings& settings) {
  return "HSTREAM_AMD_ARCHIVE sink=" + std::to_string(settings.sink_id) + " width=" + std::to_string(settings.width) +
      " height=" + std::to_string(settings.height) + " bitrate-kbps=" + std::to_string(settings.bitrate_kbps);
}

} // namespace hm::application::amd
