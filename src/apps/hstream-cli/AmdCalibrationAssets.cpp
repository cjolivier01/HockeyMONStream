#include "AmdCalibrationAssets.h"

#include "PipelineAssetOptions.h"
#include "StitchingCalibrationMode.h"
#include "hstream/src/libs/assets/AssetManager.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/stitching/CalibrationModels.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"

namespace hm::program {
absl::StatusOr<bool> ReuseAmdCalibrationCameras(const YAML::Node& reserved_game, bool reuse_maps) {
  if (reuse_maps || !stitching::HasStitchingReframeIntent(reserved_game))
    return reuse_maps;
  // Older saved views can lack the oriented playlists or synchronization.
  return HasSavedProgramCalibrationSources(reserved_game);
}

absl::Status PrepareAmdCalibrationAssets(
    const std::filesystem::path& application,
    const YAML::Node& effective,
    const YAML::Node& reserved_game,
    bool reuse_cameras,
    bool make_mask,
    const std::function<bool()>& cancelled) {
  if (reuse_cameras && !make_mask)
    return absl::OkStatus();
  using hm::assets::AssetManager;
  const std::vector<std::filesystem::path> files{application};
  const auto calibration_assets = [](YAML::Node config) {
    pipeline_internal::configure_stitching_calibration_pipeline(pipeline_internal::pipeline_asset_root(config));
    pipeline_internal::defer_inference_asset_discovery(config);
  };
  HM_RETURN_IF_ERROR(AssetManager::EnsureRequired(files, calibration_assets, {}, cancelled));
  if (reuse_cameras || stitching::HasStitchingReframeIntent(reserved_game))
    return absl::OkStatus();
  std::string edited_matches;
  HM_ASSIGN_OR_RETURN(edited_matches, stitching::manual_control_point_fingerprint(reserved_game));
  if (!edited_matches.empty())
    return absl::OkStatus();

  stitching::ControlPointMatcher matcher;
  HM_ASSIGN_OR_RETURN(matcher, stitching::resolve_control_point_matcher(effective));
  onnx::ExecutionProvider provider;
  HM_ASSIGN_OR_RETURN(provider, stitching::read_control_point_execution_provider(effective));
  const auto selected = onnx::InitialExecutionProvider(provider);
  std::string name;
  HM_ASSIGN_OR_RETURN(name, stitching::feature_matcher_asset_to_ensure(matcher, selected));
  if (name.empty())
    return absl::OkStatus();
  std::filesystem::path target;
  HM_ASSIGN_OR_RETURN(target, stitching::feature_matcher_model_target_path(matcher, selected));
  assets::AssetSpec verified;
  HM_ASSIGN_OR_RETURN(
      verified, AssetManager::EnsureNamedAtPath(files, calibration_assets, name, target, {}, cancelled));
  return stitching::bind_feature_matcher_model_path(matcher, verified.target, selected);
}
} // namespace hm::program
