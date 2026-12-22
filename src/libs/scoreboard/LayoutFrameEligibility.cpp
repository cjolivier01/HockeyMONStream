#include "hstream/src/libs/scoreboard/LayoutFrameEligibility.h"

#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/scoreboard/CameraConfig.h"
#include "hstream/src/libs/scoreboard/CameraRegion.h"
#include "hstream/src/libs/scoreboard/LayoutFrameSource.h"
#include "hstream/src/libs/scoreboard/ScoreboardMapFrame.h"
#include "hstream/src/libs/stitching/CalibrationImageLimits.h"
#include "hstream/src/libs/stitching/ScoreboardSelector.h"

#include <glib.h>
#include <algorithm>
#include <climits>
#include <limits>
#include <string>

namespace hm::scoreboard {
namespace {
using Selector = stitching::ScoreboardSelector;
using Polygon = std::array<std::array<float, 2>, 4>;
using Cancel = std::function<bool()>;

absl::StatusOr<Polygon> ReadPolygon(const YAML::Node& node) {
  Polygon points;
  if (!node.IsSequence() || node.size() != points.size())
    return absl::FailedPreconditionError("Select the four scoreboard corners first");
  for (size_t i = 0; i < points.size(); ++i) {
    if (!node[i].IsSequence() || node[i].size() != 2)
      return absl::InvalidArgumentError("Each scoreboard corner requires two coordinates");
    points[i] = {node[i][0].as<float>(), node[i][1].as<float>()};
  }
  return points;
}

bool IsLive(const std::string& name) {
  return name.rfind("rtsp://", 0) == 0 || name.rfind("rtsps://", 0) == 0;
}

absl::Status CheckLive(const std::string& name) {
  GUri* uri = IsLive(name) ? g_uri_parse(name.c_str(), G_URI_FLAGS_NONE, nullptr) : nullptr;
  const bool valid = uri && g_uri_get_host(uri) && *g_uri_get_host(uri);
  if (uri)
    g_uri_unref(uri);
  return valid ? absl::OkStatus() : absl::InvalidArgumentError("Choose a valid RTSP scoreboard source");
}

absl::Status CheckRegion(const Polygon& points, int w, int h, int alignment, int64_t pixel_limit) {
  CameraRegion region;
  HM_ASSIGN_OR_RETURN(region, MakeCameraRegion(points, w, h, alignment));
  if (int64_t(region.width) * region.height > pixel_limit ||
      std::max(region.width, region.height) >= std::numeric_limits<int16_t>::max())
    return absl::ResourceExhaustedError("The selected scoreboard region is too large to preview");
  return absl::OkStatus();
}

absl::Status CheckCamera(
    const std::filesystem::path& game,
    const YAML::Node& camera,
    int64_t pixel_limit,
    int64_t timeout,
    const Cancel& cancelled) {
  const auto dimensions = camera["source_dimensions"];
  if (!dimensions.IsSequence() || dimensions.size() != 2)
    return absl::FailedPreconditionError("Select the camera scoreboard corners first");
  const int w = dimensions[0].as<int>(), h = dimensions[1].as<int>();
  if (w < 2 || h < 2 || int64_t(w) * h > pixel_limit)
    return absl::InvalidArgumentError("Scoreboard camera dimensions exceed the preview limit");
  Polygon points;
  HM_ASSIGN_OR_RETURN(points, ReadPolygon(camera["polygon"]));
  HM_RETURN_IF_ERROR(CheckRegion(points, w, h, 2, pixel_limit));

  int64_t time = 0;
  const auto uri = camera["uri"];
  if (uri.IsDefined() && uri.IsNull()) {
    HM_ASSIGN_OR_RETURN(time, ParseCameraStartOffset(camera["preview_time"].as<std::string>()));
  }
  LayoutCameraSource source;
  HM_ASSIGN_OR_RETURN(source, SelectLayoutCameraSource(game, camera, time, w, h, timeout, cancelled));
  return source.live ? CheckLive(source.source) : absl::OkStatus();
}

} // namespace

absl::Status CheckLayoutFrameEligibility(
    const std::filesystem::path& game,
    const YAML::Node& board,
    const Cancel& cancelled) {
  try {
    std::error_code error;
    if (game.empty() || !std::filesystem::is_directory(game, error))
      return absl::FailedPreconditionError("Choose a game to manage scoreboard layouts");
    if (cancelled && cancelled())
      return absl::CancelledError("Scoreboard frame check cancelled");
    const auto camera = board["camera"];
    const int64_t max_pixels = camera["preview_max_source_pixels"].as<int64_t>();
    const int max_dimension = camera["preview_max_dimension"].as<int>();
    const int64_t ms = camera["operation_timeout_ms"].as<int64_t>();
    if (max_dimension < 2 || max_dimension > 8192 || max_pixels < 4 || max_pixels > INT_MAX / 4 || ms < 1 ||
        ms > INT64_MAX / 1000000)
      return absl::InvalidArgumentError("Invalid scoreboard preview bounds");
    if (camera["enabled"].as<bool>())
      return CheckCamera(game, camera, max_pixels, ms * 1000000, cancelled);

    if (!std::filesystem::is_regular_file(game_storage::StateDirectory(game) / "config.yaml", error))
      return absl::FailedPreconditionError("Choose the game cameras and run stitching calibration for a camera pair");
    Selector::CanvasInspection canvas;
    HM_ASSIGN_OR_RETURN(canvas, Selector::InspectCanvas(game, cancelled));
    if (uint64_t(canvas.width) * canvas.height > stitching::kMaximumCalibrationImagePixels ||
        unsigned(canvas.width) > stitching::kMaximumCalibrationImageDimension ||
        unsigned(canvas.height) > stitching::kMaximumCalibrationImageDimension)
      return absl::ResourceExhaustedError("Panorama exceeds the calibration image dimensions");

    int width = canvas.width ? canvas.width : stitching::kMaximumCalibrationImageDimension;
    int height = canvas.height ? canvas.height : stitching::kMaximumCalibrationImageDimension;
    if (canvas.generation.snapshot_identity.empty() && canvas.generation.hugin_generation.empty()) {
      if (canvas.single_source.empty())
        return absl::FailedPreconditionError("Choose the game's camera recording or live source");
      if (IsLive(canvas.single_source)) {
        HM_RETURN_IF_ERROR(CheckLive(canvas.single_source));
      } else {
        const auto path = game / canvas.single_source;
        if (!std::filesystem::is_regular_file(path, error) || std::filesystem::file_size(path, error) == 0 || error)
          return absl::FailedPreconditionError("Choose or restore the game's original recording");
        // Ordinary local MP4s carry their presentation size in the header.
        // Other supported containers and live sources establish it at capture.
        if (path.extension() == ".mp4" || path.extension() == ".MP4" || path.extension() == ".m4v") {
          auto header = media::ReadMp4VideoTrack(path, ms * 1000000, cancelled);
          if (header.ok()) {
            if (int64_t(header->width) * header->height > max_pixels)
              return absl::FailedPreconditionError(
                  "Choose a game recording within the scoreboard camera preview limit");
            width = header->displayWidth();
            height = header->displayHeight();
          } else if (absl::IsCancelled(header.status())) {
            return header.status();
          }
        }
      }
    }
    auto selection = SelectedLayoutPolygon(canvas.configured_selection, board, width, height);
    if (!selection.ok())
      return absl::FailedPreconditionError("Select the four scoreboard corners for this game");
    const auto region = CheckRegion(*selection, width, height, 1, max_pixels);
    if (!region.ok())
      return absl::FailedPreconditionError("Select four scoreboard corners within the game's preview bounds");
    if (!canvas.generation.hugin_generation.empty() && canvas.generation.snapshot_identity.empty()) {
      if (canvas.panorama_tiff) {
        const auto tiff = CheckLayoutPanoramaTiff(canvas);
        return tiff.ok()
            ? tiff
            : absl::FailedPreconditionError("Restore the calibrated panorama or run stitching calibration again");
      }
      if (!canvas.has_source_sizes)
        return absl::FailedPreconditionError("Run stitching calibration to record the source camera dimensions");
      return CheckMappedLayoutSources(game, canvas.config);
    }
    return absl::OkStatus();
  } catch (const YAML::Exception& e) {
    return absl::InvalidArgumentError(e.what());
  } catch (const std::filesystem::filesystem_error& e) {
    return absl::UnavailableError(e.what());
  }
}
} // namespace hm::scoreboard
