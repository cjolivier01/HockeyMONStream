#pragma once

#include "hstream/src/libs/media/DisplayTransform.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>
#include "absl/status/statusor.h"

namespace hm::media {
struct VideoStill {
  int source_width, source_height, width, height;
  int64_t time_ns;
  std::vector<uint8_t> rgba;
};
struct VideoStillRegion {
  int left, top, width, height;
};
// Resolves a crop against the actual coded stream on the same connection as its frame.
using VideoStillCrop = std::function<absl::StatusOr<VideoStillRegion>(int, int, DisplayTransform)>;

struct VideoStillSize {
  int width, height;
  std::optional<int64_t> duration_ns;
};
// Inspect a local recording off the UI thread, returning its displayed size
// after the same stream, codec, pixel-budget and display checks as a cropped still.
absl::StatusOr<VideoStillSize> ProbeVideoStill(
    const std::string& file,
    int64_t maximum_source_pixels,
    int64_t timeout_ns,
    const std::function<bool()>& cancelled);

// One explicitly requested UI still, never a playback path. Software decoding
// keeps this independent of the Program GPU; only the bounded proxy is returned.
// The caller runs this off the UI/HTTP thread and owns cancellation/publication.
absl::StatusOr<VideoStill> ReadVideoStill(
    const std::string& source,
    bool live,
    int64_t time_ns,
    int maximum_dimension,
    int64_t maximum_source_pixels,
    int64_t timeout_ns,
    const std::function<bool()>& cancelled,
    // Crop original decoded samples before RGB conversion. A requested region
    // is returned at native coordinates so a later perspective warp can sample it.
    std::optional<VideoStillRegion> region = std::nullopt,
    const VideoStillCrop& select_crop = {});
} // namespace hm::media
