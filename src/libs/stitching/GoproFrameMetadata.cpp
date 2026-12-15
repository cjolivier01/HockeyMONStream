#include "hstream/src/libs/stitching/GoproFrameMetadata.h"

#include <exception>
#include <string>
#include <utility>

#include "hstream/src/libs/common/StepTiming.h"
#include "hstream/src/libs/stitching/GoproFrameDocument.h"

namespace hm::stitching::frame_exif {

GoproRangeMetadata::GoproRangeMetadata(Metadata metadata, double first_seconds, double last_seconds)
    : metadata_(std::move(metadata)), first_seconds_(first_seconds), last_seconds_(last_seconds) {}

std::optional<Tags> GoproRangeMetadata::ForFrame(double seconds) const {
  if (!Covers(seconds))
    return std::nullopt;
  return frame_exif::ForFrame(metadata_, seconds);
}

absl::StatusOr<std::optional<GoproRangeMetadata>> ReadGoproRangeMetadata(
    const std::filesystem::path& video,
    double first_seconds,
    double last_seconds) {
  const std::string name = video.filename().string();
  hm::ScopedStepTimer timer("calibration", "frame-exif-native", name);
  const auto failed = [&](absl::Status status) {
    timer.set_detail(name + " failed: " + std::string(status.message()));
    return status;
  };
  auto document = ReadGoproFrameDocument(video, first_seconds, last_seconds);
  if (!document.ok()) {
    // Nothing was read for a range that is not one or a file that cannot be opened: there is no step to time.
    if (absl::IsInvalidArgument(document.status()) || absl::IsNotFound(document.status())) {
      timer.Cancel();
      return document.status();
    }
    return failed(document.status());
  }
  if (!document->declined.empty()) {
    timer.set_detail(name + " left to ExifTool: " + document->declined);
    return std::optional<GoproRangeMetadata>();
  }
  try {
    // The one mapping from telemetry to EXIF, the same that reads ExifTool's own output.
    auto metadata = Parse(document->json, std::nullopt);
    if (!metadata.ok())
      return failed(metadata.status());
    return std::optional<GoproRangeMetadata>(GoproRangeMetadata(std::move(*metadata), first_seconds, last_seconds));
  } catch (const std::exception& error) {
    // Out of memory, for one. Calibration runs this beside other work and expects a status.
    return failed(absl::InternalError("Cannot read camera metadata from " + video.string() + ": " + error.what()));
  }
}

} // namespace hm::stitching::frame_exif
