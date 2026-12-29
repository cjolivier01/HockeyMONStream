#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "absl/status/statusor.h"
#include "hstream/src/apps/apps-common/EncoderDimensionFit.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/libs/program/ArchiveInterpolation.h"
#include "yaml-cpp/yaml.h"

// What one archive of an AMD launch is made with, read from the application's parse of its sink. The
// application's parsers fill NvDsSinkSubBinConfig on both backends, from the document the configurator
// resolved: the file's path, the codec, the bitrate or the cameras' bits a pixel, the filter and the mobile
// copy's ceiling and keyframe interval are the configurator's by then. What is decided here is what the
// output's own encoder and picture decide: the size, the bitrate in the encoder's unit, and what AMD's
// outputs do not do.
//
// The sink's own `type` (which archive), `sink_id` and `sync` are taken. Of NvDsSinkEncoderConfig's members:
//
//   Taken: `codec`, `output_file_path`, `bitrate`, `bitrate_per_pixel_numerator` and `_denominator`,
//   `interpolation_method` where `interpolation_method_set`, `max_output_width` and `max_output_height` (the
//   mobile copy), `iframeinterval` where `iframeinterval_set`, and `width` and `height` of the Program archive.
//
//   Not read: `profile` and `container`. An HEVC archive here is Main 10 (ten bits, P010), an H.264 one
//   High (eight bits, NV12), and the output writes MP4 into the file as it is named. A launch whose layers
//   name another one for an archive's sink does not get here: the start-up refuses it by name
//   (ProgramArchivesNotWritten). What reaches this is the structural file's own value of each, or one that
//   is what the outputs write, and the launcher passes the structural file's over in the same way.
//
//   Refused by name where it is set: a software encoder (`enc_type`), a codec that is neither H.264 nor
//   HEVC, a stitched archive that is not HEVC, a browser's preview target (`preview_bin`,
//   `preview_endpoint`), a size of its own (`width`, `height`) for the 4K copy, the mobile copy or the
//   stitched archive, a Program archive of another shape than Program's, and an archive without a bitrate.
//
//   Passed over: its own `type` (the sink's names the archive) and `sync` (the bin's builder writes the
//   sink's into it, as NVIDIA's does, and nothing reads it), `gpu_id` (one device, runtime.amd.gpu_id),
//   `compute_hw`, `copy_meta`, `output_io_mode`, `sw_preset`, and the network sinks' members (the ports, the
//   watch settings, the STUN server, `udp_buffer_size`).
//
// docs/gpu-backend-one-application-plan.md, unit 26.
namespace hm::application::amd {

// Which of the four archives a sink is: Program at its own size, Program fitted inside 3840x2160, Program
// fitted inside the mobile ceiling as H.264, or the whole stitched panorama.
enum class ArchiveRoute { kProgram, kProgram4K, kProgramMobile, kStitched };

// The route's name where a run's records and its publication name it: `program`, `program-4k`,
// `program-mobile`, `stitched`.
const char* ArchiveRouteName(ArchiveRoute route);

// The route of a sink's type. Nothing for a type that is no archive.
std::optional<ArchiveRoute> ArchiveRouteOf(NvDsSinkType type);

// What an archive is made from: the picture its branch is handed, which is Program's for the three Program
// archives and the whole panorama for the stitched one, and the pair clock's rate.
struct ArchiveSource {
  int width = 0, height = 0;
  int rate_n = 0, rate_d = 0;
};

// What the selected device's encoder of one codec takes: its sizes, and its highest bitrate in its own
// unit, kilobits a second (0 where it states none).
struct ArchiveEncoder {
  hm::EncoderDimensionLimits sizes;
  unsigned maximum_bitrate_kbps = 0;
};

// The selected device's two encoders. One it has not is nothing, and an archive of that codec is then
// unavailable.
struct ArchiveEncoders {
  std::optional<ArchiveEncoder> hevc, h264;
};

struct ArchiveSettings {
  ArchiveRoute route = ArchiveRoute::kProgram;
  // The configuration's `sink-id`, which the records name the archive by.
  int sink_id = 0;
  // HEVC Main 10 in MP4, or H.264 in MP4.
  bool hevc = true;
  // The encoded picture: even, in its source's shape, never larger than its source, inside what the
  // encoder takes and inside the route's own bound.
  int width = 0, height = 0;
  unsigned bitrate_kbps = 0;
  // Frames from one keyframe to the next.
  unsigned keyframe_interval = 0;
  // The filter of the fit, where the encoded picture is smaller than its source.
  program::ArchiveInterpolation interpolation = program::ArchiveInterpolation::kDefault;
  // The file, as the configurator named it.
  std::filesystem::path path;
  // The sink's `sync`: whether its branch keeps the pipeline's clock.
  bool sync = false;
};

// The settings of one enabled archive sink. `default_keyframe_interval` is the interval of an archive whose
// sink sets none: the document's runtime.amd.output.keyframe_interval (DefaultKeyframeInterval).
//
// The size. The Program archive has Program's size, or the sink's `width` and `height` where it names them
// in Program's shape. The 4K copy is Program inside 3840x2160 and the mobile copy Program inside
// `max_output_width` by `max_output_height`. The stitched archive is the panorama. Each is then fitted
// inside what the encoder takes, in its own shape, never enlarged (hm::fit_encoder_dimensions).
//
// The bitrate. Where the sink carries the cameras' bits a pixel, that ratio over the encoded picture's
// pixels, rounded to the nearest bit and held at the integer range as NVIDIA's sink holds it; else the
// sink's `bitrate`. Bits a second become whole kilobits, rounded up, and are held at the encoder's highest.
//
// What it refuses is listed above; each refusal names create_sink_bin. A sink that is no archive, the
// mobile copy without its ceiling, its resolved interval or a positive bitrate, a source or a rate that is
// no picture's, a size that is odd or that the encoder's sizes do not hold, a filter that is none, and a
// sink without a file are invalid arguments. A codec whose encoder the device has not is unavailable.
absl::StatusOr<ArchiveSettings> ResolveArchiveSettings(
    const NvDsSinkSubBinConfig& sink,
    const ArchiveSource& source,
    const ArchiveEncoders& encoders,
    unsigned default_keyframe_interval);

// The document's runtime.amd.output.keyframe_interval: the interval of an archive whose sink sets none,
// which is the AMD launcher's.
absl::StatusOr<unsigned> DefaultKeyframeInterval(const YAML::Node& document);

// The AMD launcher's record of an archive, as one line without its end:
// `HSTREAM_AMD_ARCHIVE sink=N width=W height=H bitrate-kbps=K`.
std::string ArchiveRecord(const ArchiveSettings& settings);

} // namespace hm::application::amd
