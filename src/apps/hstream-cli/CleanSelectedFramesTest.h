#pragma once

#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include <opencv2/imgcodecs.hpp>

#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"

namespace hm::cli_test {
namespace fs = std::filesystem;
namespace st = hm::stitching;

inline bool CheckGuardedReframeCleanup(
    const fs::path& game,
    const std::function<bool(const std::vector<const char*>&)>& run) {
  const auto state = game / "_hockeymon";
  fs::create_directories(state);
  const auto path = state / "config.yaml", seam = state / "seam_file.png", left = state / "left.png";
  const std::string saved =
      "# Keep the pending view edit on refusal\n"
      "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: solve, control_points: 750,"
      " frame_count: 3, stale_from: canvas, artifacts_invalidated: true, reframe: {desired_owner: solve}}}\n";
  for (const char* mode : {"--clean", "--clean-from-control-points"}) {
    std::ofstream(path) << saved;
    std::ofstream(seam) << "generated seam";
    std::ofstream(left) << "synchronized input";
    if (run({mode, "--clean-expected-invalidation-id=stale"}) || !fs::exists(seam) || !fs::exists(left))
      return false;
    std::ifstream after(path);
    if (std::string(std::istreambuf_iterator<char>(after), {}) != saved)
      return false;
    if (!run({mode, "--clean-expected-invalidation-id=solve"}) || fs::exists(seam) ||
        fs::exists(left) != (std::string(mode) == "--clean-from-control-points"))
      return false;
    const auto calibration = YAML::LoadFile(path.string())["hstream_ui"]["stitching_calibration"];
    if (calibration["reframe"] || calibration["invalidation_id"].as<std::string>() != "solve")
      return false;
  }
  return true;
}

inline YAML::Node Selected(const fs::path& game, bool wrapped = false) {
  st::PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = 1;
  for (const auto* key :
       {"source_context",
        "baseline_generation",
        "output_generation",
        "detector_identity",
        "rink_mask_sha256",
        "rink_mask_revision",
        "fieldmask_settings",
        "output_rotation_degrees"})
    plan.context[key] = "fixture";
  plan.context["decode_anchor_ns"] = "5000000000";
  if (wrapped) {
    plan.context["scan_clock"] = "wrapped-elapsed-v1";
    plan.context["scan_reference_ns"] = "-1000000000";
  }
  st::PlayerFrameObservation pair;
  for (size_t i = 0; i < 2; ++i) {
    auto chapter = game / (i ? "right.mp4" : "left.mp4");
    std::ofstream(chapter) << "camera";
    plan.sources.push_back(st::BindPlayerFrameSource(chapter).value());
    pair.pair.cameras[i] = {chapter.string(), 0};
  }
  plan.selected.push_back(pair);
  plan.fingerprint = st::PlayerFrameSelectionFingerprint(plan).value();
  return st::PlayerFrameSelectionPlanYaml(plan);
}

inline bool CheckDeferredSelectionRecovery(
    const fs::path& game,
    const std::function<bool(const std::vector<const char*>&)>& run) {
  auto plan = st::ParsePlayerFrameSelectionPlan(Selected(game)).value();
  plan.context["output_rotation_degrees"] = "0.000000";
  plan.fingerprint = st::PlayerFrameSelectionFingerprint(plan).value();
  auto saved = YAML::Load(
      "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: capture, control_points: 750,"
      " frame_count: 1}}");
  auto selection = st::PlayerFrameSelectionPlanYaml(plan);
  // A legacy YAML round-trip reformatted this field.
  selection["context"]["output_rotation_degrees"] = "0.0";
  saved["stitching"]["calibration_frame_selection"] = selection;
  saved["rink"]["stitched_output_pending_generation"] = "abandoned";
  const auto original = YAML::Dump(saved) + "\n# Keep this document on refusal\n";
  const auto state = game / "_hockeymon";
  const auto config = state / "config.yaml", seam = state / "seam_file.png", input = state / "left.png";
  std::ofstream(config) << original;
  std::ofstream(seam) << "seam";
  std::ofstream(input) << "selected input";
  const auto contents = [](const fs::path& file) {
    std::ifstream value(file);
    return std::string(std::istreambuf_iterator<char>(value), {});
  };
  const auto refuses_without_changes = [&](const std::vector<const char*>& flags) {
    return !run(flags) && contents(config) == original && contents(seam) == "seam" &&
        contents(input) == "selected input";
  };
  // Without the retained bundle, the legacy formatting cannot be verified or repaired.
  for (const auto* mode : {"--clean", "--clean-from-control-points"}) {
    if (!refuses_without_changes({mode, "--clean-expected-invalidation-id=capture"}))
      return false;
  }
  const auto image = game / "selected.png";
  if (!cv::imwrite(image.string(), cv::Mat(4, 8, CV_8UC3, cv::Scalar::all(120))) ||
      !st::PublishPlayerFrameInputs(game, plan, {{image, image}}).ok())
    return false;
  for (const auto& flags : std::vector<std::vector<const char*>>{
           {"--clean", "--clean-expected-invalidation-id=stale"},
           {"--clean-from-control-points",
            "--clean-expected-invalidation-id=capture",
            "--options=stitching.stitch_frame_time=7"}}) {
    if (!refuses_without_changes(flags))
      return false;
  }
  if (!run({"--clean", "--clean-expected-invalidation-id=capture", "--stitch-frame-time=00:00:05"}) ||
      fs::exists(seam) || !fs::exists(input))
    return false;
  const auto result = YAML::LoadFile(config.string());
  const auto repaired = st::ParsePlayerFrameSelectionPlan(result["stitching"]["calibration_frame_selection"]);
  return repaired.ok() && repaired->fingerprint == plan.fingerprint &&
      !result["rink"]["stitched_output_pending_generation"];
}

inline bool CheckSelectedCleanup(
    const fs::path& game,
    const std::function<bool(const std::vector<const char*>&)>& run) {
  const auto state = game / "_hockeymon";
  fs::create_directories(state);
  const auto path = state / "config.yaml", seam = state / "seam_file.png", left = state / "left.png";
  if (!CheckDeferredSelectionRecovery(game, run))
    return false;
  // Generic configuration accepts seconds and abbreviated clocks for the same stored input.
  for (const bool selected : {false, true}) {
    auto game_config = YAML::Load(
        "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: capture, control_points: 750,"
        " frame_count: 1}}\n");
    const char* saved_time = selected ? "-00:00:01.000" : "00:00:05.250";
    game_config["stitching"]["stitch_frame_time"] = saved_time;
    if (selected) {
      game_config["stitching"]["calibration_frame_selection"] = Selected(game, true);
    } else {
      auto capture = game_config["hstream_ui"]["stitching_calibration"]["backend_generation"];
      capture["invalidation_id"] = "capture";
      capture["stitch_frame_time"] = saved_time;
    }
    const auto original = YAML::Dump(game_config) + "\n";
    const auto reset = [&] {
      std::ofstream(path) << original;
      std::ofstream(seam) << "old seam";
      std::ofstream(left) << "synchronized input";
    };
    const char* guard = "--clean-expected-invalidation-id=capture";
    const auto overlay = game / "reference.yaml";
    std::ofstream(overlay) << "stitching: {stitch_frame_time: '" << (selected ? "-0:01" : "0:05.250") << "'}\n";
    for (const std::string& option :
         {std::string("--options=stitching.stitch_frame_time=") + (selected ? "-1.000" : "5.25"),
          "--settings-overlay=" + overlay.string()}) {
      reset();
      if (!run({"--clean", guard, option.c_str()}) || fs::exists(seam) || fs::exists(left) != selected)
        return false;
      const auto after = YAML::LoadFile(path.string());
      if (after["stitching"]["stitch_frame_time"].as<std::string>() != saved_time)
        return false;
      if (selected) {
        const auto plan = st::ParsePlayerFrameSelectionPlan(after["stitching"]["calibration_frame_selection"]);
        if (!plan.ok() || plan->fingerprint !=
                game_config["stitching"]["calibration_frame_selection"]["fingerprint"].as<std::string>())
          return false;
      }
    }
    reset();
    const char* different = selected ? "--options=stitching.stitch_frame_time=-1.001"
                                     : "--options=stitching.stitch_frame_time=5.251";
    if (run({"--clean", guard, different}) || !fs::exists(seam) || !fs::exists(left))
      return false;
    std::ifstream after(path);
    if (std::string(std::istreambuf_iterator<char>(after), {}) != original)
      return false;
  }
  YAML::Node saved = YAML::Load(
      "hstream_ui: {stitching_calibration: {status: complete, invalidation_id: promoted, control_points: 750,"
      " frame_count: 1, match_snapshot: saved}}\n"
      "stitching: {stitch_frame_time: '00:00:05', manual_control_points: saved}\n");
  saved["stitching"]["calibration_frame_selection"] = Selected(game);
  const auto original = YAML::Dump(saved) + "\n# Keep the complete selection on refusal\n";
  const auto reset = [&](const std::string& document) {
    std::ofstream(path) << document;
    std::ofstream(seam) << "generated seam";
    std::ofstream(left) << "synchronized input";
  };
  const auto refuses = [&](const std::string& document, const std::vector<const char*>& args) {
    reset(document);
    if (run(args) || !fs::exists(seam) || !fs::exists(left))
      return false;
    std::ifstream after(path);
    return std::string(std::istreambuf_iterator<char>(after), {}) == document;
  };
  const auto flags = [](const char* time, const char* points) {
    return std::vector<const char*>{"--clean", time, "--options=pipeline.hmstitcher.calibration-frame-count=2", points};
  };
  const char* new_time = "--stitch-frame-time=00:00:02";
  const char* limit = "--options=hstream_ui.stitching_calibration.control_points=600";
  auto stale = flags(new_time, limit);
  stale.push_back("--clean-expected-invalidation-id=superseded");
  for (const auto& invalid :
       {flags(new_time, "--options=hstream_ui.stitching_calibration.control_points=bad"),
        flags("--stitch-frame-time=invalid", limit),
        stale}) {
    if (!refuses(original, invalid))
      return false;
  }
  auto reserved = YAML::Clone(saved);
  auto stamp = reserved["hstream_ui"]["stitching_calibration"];
  stamp["backend_generation"]["invalidation_id"] = "promoted";
  stamp["backend_generation"]["stitch_frame_time"] = "00:00:05";
  const char* guard = "--clean-expected-invalidation-id=promoted";
  // A matching guard protects a running capture's selected inputs.
  stamp["status"] = "pending";
  const auto pending = YAML::Dump(reserved) + "\n";
  auto guarded_replacement = flags(new_time, "--options=hstream_ui.stitching_calibration.control_points=750");
  guarded_replacement.push_back(guard);
  if (!refuses(pending, guarded_replacement))
    return false;
  // Promoting a finished experiment retains its capture receipt. A deliberate
  // replacement can supersede that completed owner with or without a time change.
  stamp["status"] = "complete";
  const auto completed = YAML::Dump(reserved) + "\n";
  for (const bool has_receipt : {false, true}) {
    for (const char* time : {"00:00:02", "00:00:05"}) {
      const std::string option = std::string("--stitch-frame-time=") + time;
      reset(has_receipt ? completed : original);
      auto replacement = flags(option.c_str(), limit);
      if (has_receipt || option == "--stitch-frame-time=00:00:05")
        replacement.push_back(guard);
      if (!run(replacement) || fs::exists(seam) || fs::exists(left))
        return false;
      const auto after = YAML::LoadFile(path.string());
      const auto calibration = after["hstream_ui"]["stitching_calibration"];
      const auto owner = calibration["invalidation_id"].as<std::string>();
      if (after["stitching"]["calibration_frame_selection"] || after["stitching"]["manual_control_points"] ||
          calibration["match_snapshot"] || calibration["backend_generation"] ||
          calibration["frame_count"].as<int>() != 2 || calibration["control_points"].as<int>() != 600 ||
          calibration["status"].as<std::string>() != "pending" || owner.empty() || owner == "promoted" ||
          after["stitching"]["stitch_frame_time"].as<std::string>() != time)
        return false;
    }
  }
  saved["stitching"].remove("calibration_frame_selection");
  // Removing an explicit reference equal to the baseline still needs an admitted cleanup.
  auto redundant = YAML::Clone(saved);
  redundant["stitching"]["stitch_frame_time"] = "00:00:00";
  auto calibration = redundant["hstream_ui"]["stitching_calibration"];
  calibration["artifacts_invalidated"] = true;
  for (const char* status : {"complete", "pending"}) {
    calibration["status"] = status;
    const auto document = YAML::Dump(redundant) + "\n# Preserve the game when cleanup is refused\n";
    if (!refuses(document, {"--clean", guard, "--stitch-frame-time=00:00:00"}))
      return false;
  }
  // A completed calibration from before backend receipts also gets a new generation on a reference edit.
  std::ofstream(path) << saved;
  if (!run({"--clean", "--clean-expected-invalidation-id=promoted", new_time}))
    return false;
  const auto updated = YAML::LoadFile(path.string())["hstream_ui"]["stitching_calibration"];
  return updated["status"].as<std::string>() == "pending" &&
      updated["invalidation_id"].as<std::string>() != "promoted";
}
} // namespace hm::cli_test
