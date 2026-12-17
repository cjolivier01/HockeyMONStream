#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/media/FrameFlip.h"
#include "yaml-cpp/yaml.h"

namespace hm::program {

struct CalibrationSources {
  std::array<std::vector<std::filesystem::path>, 2> chapters;
  std::array<double, 2> frame_offsets;
  std::array<media::FrameFlip, 2> flips;
  // The private camera configuration committed with these synchronized sources.
  std::string camera_fingerprint;
};

// Called after the caller has claimed the game and reserved its generation.
// The resolved configuration includes launch overlays. reserved_game is the
// private game snapshot used to prepare those inputs, after any cleanup. An
// intervening edit to the camera inputs must survive the worker's publication.
absl::StatusOr<CalibrationSources> PrepareCalibrationSources(
    const std::filesystem::path& game,
    const config::ProgramConfiguration& configuration,
    const YAML::Node& reserved_game,
    const std::string& generation,
    bool force,
    const std::function<bool()>& cancelled);

struct CalibrationReferencePositions {
  uint64_t alignment_ns;
  std::optional<uint64_t> mask_ns;
};

// The initial pair and the optional separately timed rink mask, on the common
// synchronized recording clock. The playback time limit does not trim either.
absl::StatusOr<CalibrationReferencePositions> PlanCalibrationPositions(
    int64_t stitch_reference_ns,
    uint64_t playback_start_ns,
    const std::string& rink_mask_frame_time,
    uint64_t duration_ns,
    int fps_n,
    int fps_d);

} // namespace hm::program
