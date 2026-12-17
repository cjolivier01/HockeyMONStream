#include "AmdCalibrationAssets.h"
#include "PipelineAssetOptions.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <unistd.h>

#include "hstream/src/libs/assets/AssetManager.h"

namespace {

namespace fs = std::filesystem;

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

} // namespace

int main(int argc, char** argv) {
  bool ok = true;
  if (!expect(argc == 2, "expected the bundled streaming application YAML"))
    return 1;
  const auto calibration_assets = hm::assets::AssetManager::Discover(
      {fs::absolute(argv[1])}, hm::pipeline_internal::defer_inference_asset_discovery);
  std::set<std::string> matcher_assets;
  bool has_rink = false;
  if (calibration_assets.ok()) {
    for (const auto& asset : *calibration_assets) {
      if (asset.on_demand)
        matcher_assets.insert(asset.name);
      else if (asset.name == "ice-rink-mask2former-swin-s")
        has_rink = true;
    }
  }
  ok &= expect(
      has_rink && matcher_assets.count("efficient-loftr-outdoor") && matcher_assets.count("superpoint-lightglue") &&
          matcher_assets.count("superpoint-lightglue-cuda"),
      "bundled streaming calibration must discover the rink model and each named matcher");
  const fs::path root =
      fs::weakly_canonical(fs::temp_directory_path()) / ("hstream-pipeline-assets-test-" + std::to_string(::getpid()));
  fs::create_directories(root / "configs");
  fs::create_directories(root / "pretrained");
  {
    std::ofstream asset(root / "pretrained" / "model.bin");
    asset << "asset\n";
  }
  const auto hash = hm::assets::AssetManager::Sha256(root / "pretrained" / "model.bin");
  ok &= expect(hash.ok(), "fixture hash must compute");

  {
    std::ofstream child(root / "configs" / "default-detector.yaml");
    child << "pretrained-assets:\n"
             "  - name: default detector\n"
             "    url: https://example.invalid/default.bin\n"
             "    sha256: "
          << (hash.ok() ? *hash : std::string(64, '0'))
          << "\n"
             "    path: ../pretrained/model.bin\n";
  }
  {
    std::ofstream child(root / "configs" / "override-detector.yaml");
    child << "pretrained-assets:\n"
             "  - name: override detector\n"
             "    url: https://example.invalid/override.bin\n"
             "    sha256: "
          << (hash.ok() ? *hash : std::string(64, '0'))
          << "\n"
             "    path: ../pretrained/model.bin\n";
  }
  {
    std::ofstream parent(root / "configs" / "app.yaml");
    parent << "pretrained-assets:\n"
              "  - name: calibration model\n"
              "    on-demand: true\n"
              "    url: https://example.invalid/calibration.bin\n"
              "    sha256: "
           << (hash.ok() ? *hash : std::string(64, '0'))
           << "\n"
              "    path: ../pretrained/model.bin\n"
              "primary-gie:\n"
              "  enable: 1\n"
              "  config-file: default-detector.yaml\n";
  }

  const std::vector<std::map<std::string, std::string>> options = {
      {{"pipeline.primary-gie.config-file", "override-detector.yaml"}}};
  const auto discovered = hm::assets::AssetManager::Discover(
      {root / "configs" / "app.yaml"},
      [&options](YAML::Node config) {
        hm::pipeline_internal::apply_pipeline_options_for_asset_discovery(config, options);
      });
  std::set<std::string> names;
  if (discovered.ok()) {
    for (const auto& asset : *discovered)
      names.insert(asset.name);
  }
  ok &= expect(
      discovered.ok() && names.count("calibration model") == 1 && names.count("override detector") == 1 &&
          names.count("default detector") == 0,
      "asset discovery must follow runtime primary-gie config-file overrides while retaining direct app assets");

  const auto initial_assets = hm::assets::AssetManager::Discover(
      {root / "configs" / "app.yaml"},
      hm::pipeline_internal::defer_inference_asset_discovery);
  ok &= expect(
      initial_assets.ok() && initial_assets->size() == 1 && initial_assets->front().name == "calibration model",
      "initial discovery must defer the default detector until saved game/user overrides are resolved");
  fs::remove(root / "configs" / "default-detector.yaml");
  const auto matcher = hm::assets::AssetManager::EnsureNamedAtPath(
      {root / "configs" / "app.yaml"},
      hm::pipeline_internal::defer_inference_asset_discovery,
      "calibration model",
      root / "pretrained" / "model.bin");
  ok &= expect(
      matcher.ok() && matcher->on_demand && matcher->target == root / "pretrained" / "model.bin",
      "named matcher verification must succeed when the unused detector config is unavailable");
  auto nested = YAML::Load(
      "pipeline:\n  primary-gie:\n    config-file: default.yaml\n"
      "  secondary-gie0:\n    config-file: secondary.yaml\n  hmstitcher:\n    config-file: calibration.yaml\n");
  hm::pipeline_internal::defer_inference_asset_discovery(nested);
  ok &= expect(
      !nested["pipeline"]["primary-gie"]["config-file"] &&
          !nested["pipeline"]["secondary-gie0"]["config-file"] &&
          nested["pipeline"]["hmstitcher"]["config-file"].as<std::string>() == "calibration.yaml",
      "deferred discovery must cover nested primary/secondary detectors and preserve calibration children");

  YAML::Node inference = YAML::Load("property:\n  onnx-file: model.onnx\n");
  hm::pipeline_internal::apply_pipeline_options_for_asset_discovery(inference, options);
  ok &= expect(
      !inference["pipeline"].IsDefined(),
      "asset discovery options must not create synthetic pipeline children inside inference configs");

  // A geometry-only save keeps the original matcher in its config. It can run
  // on a machine that has the PTO and cameras but neither ONNX model.
  const auto offline_app = root / "configs" / "offline.yaml";
  // This regular file blocks creation of the model directory before any download.
  std::ofstream(root / "pretrained" / "offline") << "unavailable";
  auto app_config = YAML::LoadFile((root / "configs" / "app.yaml").string());
  auto rink_asset = app_config["pretrained-assets"][0];
  rink_asset["name"] = "ice-rink-mask2former-swin-s";
  rink_asset["on-demand"] = false;
  rink_asset["path"] = "../pretrained/offline/rink.onnx";
  std::ofstream(offline_app) << app_config;
  const auto missing_matcher = root / "missing-dedode.onnx";
  ::setenv("HM_DEDODE_LIGHTGLUE_ONNX_MODEL", missing_matcher.c_str(), 1);
  const auto reframe = YAML::Load(R"(
game:
  videos: {left: [left.mp4], right: [right.mp4]}
  stitching: {frame_offsets: {left: 0, right: 2}}
stitching: {control_point_matcher: dedode-lightglue, control_point_execution_provider: cpu}
hstream_ui: {stitching_calibration: {status: pending, reframe: {version: 1}}}
)");
  const auto prepare = [&](const YAML::Node& saved, bool make_mask) -> absl::Status {
    const auto cameras = hm::program::ReuseAmdCalibrationCameras(saved, false);
    if (!cameras.ok())
      return cameras.status();
    return hm::program::PrepareAmdCalibrationAssets(offline_app, saved, saved, *cameras, make_mask, {});
  };
  ok &= expect(prepare(reframe, false).ok(), "A saved view with an omitted mask required calibration assets");
  ok &= expect(!prepare(reframe, true).ok(), "A saved view ignored assets needed for a requested mask");
  auto unresolved = YAML::Clone(reframe);
  unresolved["game"]["stitching"].remove("frame_offsets");
  ok &= expect(!prepare(unresolved, false).ok(), "An unresolved legacy view skipped orientation asset preparation");
  rink_asset["path"] = "../pretrained/model.bin";
  std::ofstream(offline_app) << app_config;
  ok &= expect(
      prepare(reframe, true).ok() && prepare(unresolved, false).ok(),
      "A saved view attempted to open the unavailable matcher after preparing its required assets");
  auto solve = YAML::Clone(reframe);
  solve["hstream_ui"]["stitching_calibration"].remove("reframe");
  const auto fresh = prepare(solve, true);
  ok &= expect(
      !fresh.ok() && fresh.message().find(missing_matcher.string()) != std::string::npos,
      "A fresh solve skipped verification of its selected matcher");
  solve["stitching"]["manual_control_points"] = std::string(64, 'a');
  ok &= expect(prepare(solve, true).ok(), "A solve using immutable edited matches looked up the automatic matcher");

  fs::remove_all(root);
  return ok ? 0 : 1;
}
