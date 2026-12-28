#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "hstream/src/libs/stitching/MappingCanvasPlacement.h"
#include "hstream/src/libs/stitching/RinkMap.h"

namespace hm::stitching {

// Immutable startup snapshot. The grid contains calibrated viewing rays, not
// image pixels. Rendering only reads this data and frame metadata.
struct PlaybackRinkMap {
  RinkLayout layout;
  RinkMapFit fit;
  std::string hugin_generation;
  // Exact reviewed evidence retained for experiment provenance.
  std::string source_document;
  size_t columns{257}, rows{129};
  std::vector<cv::Vec3d> rays;

  // Accept only the matching Hugin generation and exact live output size.
  // The returned angle is the frame's post-stitch rotation, including live edits.
  std::optional<double> OutputRotation(const std::string& generation, unsigned width, unsigned height) const;
  // Projection-only sampling, also used by offline mask assistance before a
  // rink plane exists. Coordinates are normalized pixel centres.
  std::optional<cv::Vec3d> ViewingRay(double x, double y, double rotation, unsigned width, unsigned height) const;
  // Normalized box-foot coordinates in the full stitched frame, before Program
  // cropping. Invalid rays, points outside the ice and stale maps yield no dot.
  std::optional<cv::Point2d> Locate(double x, double y, double rotation, unsigned width, unsigned height) const;
  // Inverse of ViewingRay for an ice-plane point. Bounded grid search/refinement;
  // intended for preparing static anchors, not for every player on every frame.
  std::optional<cv::Point2d> Project(cv::Point2d point, double rotation, unsigned width, unsigned height) const;
};

// Shared with the editor; preserves the original revision format.
absl::StatusOr<std::string> RinkMapCalibrationRevision(const std::filesystem::path& directory);

// Bounded startup work, before preview activation. No live video is read back.
// Recomputes saved observation rays and fits using the current NONA project,
// then prepares the output-projection grid with the installed Hugin tool.
absl::StatusOr<std::shared_ptr<const PlaybackRinkMap>> LoadPlaybackRinkMap(
    const std::filesystem::path& directory,
    const std::function<bool()>& cancelled = {});

// The same, for a playback that is about to start and can wait a moment. The
// load asks for the game's admission and the calibration's locks without
// waiting, and answers "unavailable" while somebody else holds one: the
// pipeline's own look at the game's operation record, which holds the shared
// admission for the length of its file calls every 0.4 s while a stage's loop
// runs, or a transaction of the desktop or of another job. This makes the load
// once and asks again at each such lock, every few milliseconds, until the
// refusals have lasted `patience` in all; then it returns that lock's answer.
// While it waits at one lock it keeps those it already has. Any other answer,
// a map that is missing, partial or stale among them, is returned at once.
absl::StatusOr<std::shared_ptr<const PlaybackRinkMap>> LoadPlaybackRinkMapWhenFree(
    const std::filesystem::path& directory,
    std::chrono::milliseconds patience,
    const std::function<bool()>& cancelled = {});

// Runs the same playback checks under an advisory snapshot. A deferred journal
// requires an explicit recovering operation before readiness can be checked.
absl::Status InspectPlaybackRinkMap(
    const std::filesystem::path& directory,
    const std::function<bool()>& cancelled,
    bool& recovery_required);

// Converts a projection-only grid using the same Hugin implementation as NONA.
// Exposed for projection/crop regression checks; source image files are unused.
absl::StatusOr<std::vector<cv::Vec3d>> RinkProjectionRays(
    const std::string& pto,
    const MappingCanvasPlacement& canvas,
    size_t columns,
    size_t rows,
    const std::function<bool()>& cancelled = {});

} // namespace hm::stitching
