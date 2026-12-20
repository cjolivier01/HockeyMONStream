#pragma once

#include <array>
#include <filesystem>
#include <vector>
#include "hstream/src/libs/media/FrameFlip.h"
#include "hstream/src/libs/recording/TelemetryReplay.h"

#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/detection/TileInferenceConfig.h"
#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"

namespace hm::program {
enum class LaunchStages { kProgram, kStitching, kPrepareCalibration, kProgramOrCalibration, kCleanStitching };
struct SavedProgramCalibrationInputs {
  bool has_sources;
  bool has_alignment;
  bool has_mask;
};

// Complete saved playlists and synchronization offsets for reopening calibrated cameras.
absl::StatusOr<bool> HasSavedProgramCalibrationSources(const YAML::Node& saved);

// Advisory file metadata for stage selection. The calibration reservation repeats this check
// under the publication locks, and the playback loader verifies the actual generation.
absl::StatusOr<SavedProgramCalibrationInputs> InspectSavedProgramCalibrationInputs(
    const std::filesystem::path& game,
    const YAML::Node& saved);

struct ProgramLaunchConfig {
  LaunchStages stages{LaunchStages::kProgram};
  // camera_file and inference_file are the two referenced files the launch
  // read, where it found them. The three texts are those files and the
  // structural file as the launch parsed them.
  std::filesystem::path game, application_file, camera_file, inference_file;
  std::string application_text, camera_text, inference_text;
  hm::config::ProgramConfiguration configuration;
  YAML::Node saved_game, camera, inference;
  AmdProgramSettings amd;
  stitching::ResolvedBlendSettings blend;
  // stitching.use_cuda_pano_n: hm-cupano's N-camera stitcher in place of its two-camera one.
  bool use_cuda_pano_n;
  std::optional<detection::TileInferenceSettings> tiling;
  std::array<std::vector<std::filesystem::path>, 2> chapters;
  std::array<double, 2> frame_offsets{};
  std::pair<float, float> tracker_edge_angles;
  std::array<media::FrameFlip, 2> flips{};
  std::shared_ptr<recording::TelemetryReplay> telemetry_replay;
};

// Checks whether the saved maps were generated at the canvas scale this launch needs.
absl::StatusOr<bool> SavedProgramCanvasMatchesLaunch(const ProgramLaunchConfig& launch);

// Checks the reader's ordered inputs against the saved calibration cameras.
absl::Status ValidateSavedCalibrationSources(const ProgramLaunchConfig& launch, const YAML::Node& saved_game);

// Resolve saved Program playback configuration before GPU/model preparation.
// Game root follows the existing baseline/user/environment contract. Native
// app YAML is explicit; user/game/launch overrides preserve the CLI's precedence.
// Camera configuration is returned in memory; no runtime YAML is published.
// Playback and benchmarks read saved camera lists and synchronization.
// kPrepareCalibration loads the settings used to discover these sources on a fresh game.
// kProgramOrCalibration selects preparation for fresh or pending games before resolving analytics.
absl::StatusOr<ProgramLaunchConfig> LoadProgramLaunchConfig(
    const std::string& game_id,
    const std::filesystem::path& application_file,
    const std::vector<std::string>& option_groups,
    const std::filesystem::path& settings_overlay = {},
    LaunchStages stages = LaunchStages::kProgram);
} // namespace hm::program
