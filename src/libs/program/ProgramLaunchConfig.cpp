#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/program/ProgramTrackerEdgeAngles.h"
#include "hstream/src/libs/stitching/CameraSourceStart.h"

#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/ProgramBlendSettings.h"
#include "hstream/src/libs/program/RuntimeSettingsOverlay.h"
#include "hstream/src/libs/stitching/AutoInputLens.h"
#include "hstream/src/libs/stitching/CalibrationBackendConfig.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/VideoDiscovery.h"
#include "hstream/src/libs/tracking/ProgramCameraMapping.h"

namespace hm::program {
namespace {
int Rank(const hm::config::LeafRanks& ranks, const std::string& key) {
  const auto found = ranks.find(key);
  return found == ranks.end() ? 0 : found->second;
}
absl::StatusOr<std::filesystem::path> Reference(
    const hm::config::ProgramConfiguration& config,
    const hm::config::ReferenceRoots& roots,
    const std::string& key) {
  const auto value = get_node(config.values, key);
  if (!value || !value->IsScalar())
    return absl::InvalidArgumentError("Missing configuration reference: " + key);
  return hm::config::ResolveReference(value->as<std::string>(), Rank(config.ranks, key), roots, key);
}
// A configuration file's text, read once: what the launch parses is what a
// recording of the run archives.
std::string ReadText(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  if (!input.is_open() || input.bad())
    throw std::runtime_error("Cannot read " + path.string());
  return text;
}
absl::Status LoadProgramAnalytics(
    ProgramLaunchConfig& result,
    const hm::config::ReferenceRoots& roots,
    const YAML::Node& baseline) {
  namespace fs = std::filesystem;
  const auto camera_file = Reference(result.configuration, roots, "pipeline.ds-playtracker.config-file");
  if (!camera_file.ok())
    return camera_file.status();
  result.camera_file = fs::canonical(*camera_file);
  result.camera_text = ReadText(result.camera_file);
  auto camera = tracking::ResolveProgramCameraConfig(
      result.configuration.values,
      result.configuration.ranks,
      Rank(result.configuration.ranks, "pipeline.ds-playtracker.config-file"),
      YAML::Load(result.camera_text));
  if (!camera.ok())
    return camera.status();
  result.camera = (*camera)["play-tracker"];
  auto angle = ResolveProgramTrackerEdgeAngles(result.configuration, baseline);
  if (!angle.ok())
    return angle.status();
  result.tracker_edge_angles = *angle;
  const float representative = 0.5f * (angle->first + angle->second);
  for (auto box : result.camera["live-boxes"])
    box["arena-angle-from-vertical"] = std::to_string(representative);
  const auto reuse = recording::ReadReplaySelection(result.configuration.values);
  if (!reuse.ok())
    return reuse.status();
  if (reuse->mode == recording::ReplayMode::kOff) {
    const auto inference_file = Reference(result.configuration, roots, "pipeline.primary-gie.config-file");
    if (!inference_file.ok())
      return inference_file.status();
    result.inference_file = fs::canonical(*inference_file);
    result.inference_text = ReadText(result.inference_file);
    result.inference = YAML::Load(result.inference_text);
    const auto tiling =
        detection::ReadTileInferenceSettings(result.configuration.values["pipeline"]["primary-gie"]["tiled-inference"]);
    if (!tiling.ok())
      return tiling.status();
    result.tiling = *tiling;
    if (result.tiling && Rank(result.configuration.ranks, "pipeline.primary-gie.batch-size") >= 1 &&
        result.configuration.values["pipeline"]["primary-gie"]["batch-size"].as<int>() != 2)
      return absl::InvalidArgumentError("Two-tile inference requires primary-gie.batch-size=2");
    if (result.inference["person-roles"])
      result.camera["person-roles"] = YAML::Clone(result.inference["person-roles"]);
    if (!result.inference.IsMap() || !result.inference["property"].IsMap())
      return absl::InvalidArgumentError("Program requires an inference YAML property map");
  } else {
    // Replay supplies the archived detector vocabulary after source and
    // calibration validation. None of the current detector assets are used.
    result.inference = YAML::Node(YAML::NodeType::Map);
  }
  return absl::OkStatus();
}
} // namespace
absl::StatusOr<ProgramLaunchConfig> LoadProgramLaunchConfig(
    const std::string& game_id,
    const std::filesystem::path& application_file,
    const std::vector<std::string>& option_groups,
    const std::filesystem::path& settings_overlay,
    LaunchStages stages) {
  namespace fs = std::filesystem;
  if (game_id.empty() || application_file.empty())
    return absl::InvalidArgumentError("Program requires a game and an explicit application YAML");
  if (!settings_overlay.empty() && application_file.extension() != ".yaml" && application_file.extension() != ".yml")
    return absl::InvalidArgumentError("Runtime settings overlays require a YAML application config");
  auto baseline = baseline_config::load();
  if (!baseline.ok())
    return baseline.status();
  auto user_snapshot = stages == LaunchStages::kProgram || stages == LaunchStages::kProgramOrCalibration
      ? user_config::load_snapshot_or_create()
      : user_config::load_snapshot();
  if (!user_snapshot.ok())
    return user_snapshot.status();
  const YAML::Node& user = user_snapshot->values;
  try {
    const auto lower = hm::config::MergeNodes(YAML::Clone(baseline->values), YAML::Clone(user), false);
    auto root = user_config::game_root(lower);
    if (!root.ok())
      return root.status();
    ProgramLaunchConfig result;
    result.game = fs::absolute(*root / game_id);
    auto game = stitching::load_game_config_file(hm::game_storage::StateDirectory(result.game) / "config.yaml");
    if (!game.ok())
      return game.status();
    if (stages == LaunchStages::kProgramOrCalibration) {
      const bool pending = *game &&
          (get_node_value(**game, "hstream_ui.stitching_calibration.status", std::string()) == "pending" ||
           get_node_value(**game, "hstream_ui.stitching_calibration.rink_mask_status", std::string()) == "pending");
      stages = !*game || pending || !get_node(**game, "game.videos.left") || !get_node(**game, "game.videos.right")
          ? LaunchStages::kPrepareCalibration
          : LaunchStages::kProgram;
    }
    result.stages = stages;
    if (!*game && stages != LaunchStages::kPrepareCalibration)
      return absl::FailedPreconditionError("Program requires saved game configuration and calibration");
    result.saved_game = *game ? YAML::Clone(**game) : YAML::Node(YAML::NodeType::Map);
    result.application_file = fs::absolute(application_file);
    result.application_text = ReadText(result.application_file);
    const auto native = YAML::Load(result.application_text);
    YAML::Node overlay;
    if (!settings_overlay.empty()) {
      const auto loaded = ReadRuntimeSettingsOverlay(settings_overlay);
      if (!loaded.ok())
        return loaded.status();
      overlay = *loaded;
    }
    YAML::Node game_settings = result.saved_game;
    if (stages == LaunchStages::kPrepareCalibration) {
      game_settings.reset(YAML::Clone(result.saved_game));
      stitching::RestoreCalibrationBackendChoices(game_settings);
    }
    auto merged = hm::config::ResolveProgramConfiguration(
        baseline->values,
        user,
        game_settings,
        native,
        option_groups,
        settings_overlay.empty() ? nullptr : &overlay,
        stages == LaunchStages::kPrepareCalibration ? stitching::PreserveLegacyInputLensSelection : nullptr);
    if (!merged.ok())
      return merged.status();
    result.configuration = std::move(*merged);
    const auto blend = ResolveProgramBlendSettings(
        {baseline->values, user, game_settings}, result.configuration.values, result.configuration.ranks);
    if (!blend.ok())
      return blend.status();
    result.blend = blend->settings;
    const auto pano_n = ResolveProgramUseCudaPanoN(
        {baseline->values, user, game_settings}, result.configuration.values, result.configuration.ranks);
    if (!pano_n.ok())
      return pano_n.status();
    result.use_cuda_pano_n = pano_n->enabled;
    const auto canvas_renderer = ResolveCalibrationCanvasRenderer(result.configuration);
    if (!canvas_renderer.ok())
      return canvas_renderer.status();
    auto settings = ResolveAmdProgramSettings(result.configuration.values);
    if (!settings.ok())
      return settings.status();
    result.amd = *settings;
    if (stages == LaunchStages::kPrepareCalibration) {
      const auto count = ResolveCalibrationFrameCount(result.configuration);
      if (!count.ok())
        return count.status();
      const auto width = ResolveCalibrationMaxWidth(result.configuration);
      if (!width.ok())
        return width.status();
      result.configuration.values["stitching"]["calibration_frame_count"] = *count;
      result.configuration.values["stitching"]["max_output_width"] = *width;
      return result;
    }
    const fs::path user_directory = user_snapshot->path.parent_path();
    const hm::config::ReferenceRoots roots{
        result.application_file.parent_path(), baseline->root, result.game, user_directory, fs::current_path()};
    if (stages == LaunchStages::kProgram) {
      const auto status = LoadProgramAnalytics(result, roots, baseline->values);
      if (!status.ok())
        return status;
    }
    std::map<std::string, std::vector<std::string>> chapter_names;
    for (size_t index = 0; index < 2; ++index) {
      const std::string name = index ? "right" : "left";
      const auto sources = get_node(result.configuration.values, "game.videos." + name);
      if (!sources || !sources->IsSequence() || !sources->size())
        return absl::FailedPreconditionError("Program requires saved camera chapters: " + name);
      for (const auto& value : *sources) {
        if (!value.IsScalar() || value.as<std::string>().empty())
          return absl::InvalidArgumentError("Camera chapter must be a nonempty local path");
        const fs::path path(value.as<std::string>());
        result.chapters[index].push_back(path.is_absolute() ? path : result.game / path);
        chapter_names[name].push_back(path.string());
      }
      auto offset = get_node(result.configuration.values, "game.stitching.frame_offsets." + name);
      if (!offset || offset->IsNull())
        offset = get_node(result.configuration.values, "stitching.frame_offsets." + name);
      if (!offset || !offset->IsScalar())
        return absl::FailedPreconditionError("Program requires saved camera synchronization: " + name);
      result.frame_offsets[index] = offset->as<double>();
      if (!std::isfinite(result.frame_offsets[index]) || result.frame_offsets[index] < 0)
        return absl::InvalidArgumentError("Camera synchronization must be a finite nonnegative frame offset");
    }
    const auto flips = stitching::ReadCameraFrameFlips(
        get_node(result.configuration.values, "stitching.input_cameras").value_or(YAML::Node()));
    if (!flips.ok())
      return flips.status();
    const auto saved_flips =
        stitching::ReadCameraFrameFlips(get_node(result.saved_game, "stitching.input_cameras").value_or(YAML::Node()));
    if (!saved_flips.ok())
      return saved_flips.status();
    if (*flips != *saved_flips)
      return absl::FailedPreconditionError("Camera flips must match the saved Program calibration");
    for (size_t index = 0; index < result.chapters.size(); ++index) {
      const auto flip = stitching::SourceFrameFlip(*flips, result.game, chapter_names.at(index ? "right" : "left"));
      if (!flip.ok())
        return flip.status();
      result.flips[index] = *flip;
    }
    const auto chapters_status = stitching::ValidateCameraChapters(chapter_names);
    if (!chapters_status.ok())
      std::cerr << "Warning: " << chapters_status.message() << " Continuing with the selected inputs.\n";
    const auto requested_starts = hm::stitching::ReadCameraSourceStarts(
        get_node(result.configuration.values, "stitching.input_start_times").value_or(YAML::Node()));
    const auto saved_starts = hm::stitching::ReadCameraSourceStarts(
        get_node(result.configuration.values, "game.stitching.input_start_times").value_or(YAML::Node()));
    if (!requested_starts.ok())
      return requested_starts.status();
    if (!saved_starts.ok())
      return saved_starts.status();
    const auto starts_status = hm::stitching::ValidateCameraSourceStarts(
        *requested_starts, result.game, {result.chapters[0].front().string(), result.chapters[1].front().string()});
    if (!starts_status.ok())
      return starts_status;
    if (*requested_starts != *saved_starts)
      return absl::FailedPreconditionError(
          "Camera source starts changed; synchronize and calibrate before Program playback");
    return result;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Program startup configuration: ") + error.what());
  }
}
} // namespace hm::program
