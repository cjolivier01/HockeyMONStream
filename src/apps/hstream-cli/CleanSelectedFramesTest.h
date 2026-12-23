#pragma once

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <opencv2/imgcodecs.hpp>

#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"

namespace hm::cli_test {
namespace fs = std::filesystem;
namespace st = hm::stitching;

inline bool Failed(const std::string& what) {
  std::cerr << "FAIL: " << what << '\n';
  return false;
}

// For cases written as one sequence, where the first check that fails ends it: Require() throws,
// and Sequence() makes the test's failure of that, and of a saved document without a key that a
// case reads.
inline void Require(bool ok, const std::string& what) {
  if (!ok)
    throw std::runtime_error(what);
}

template <class Cases>
bool Sequence(Cases&& cases) {
  try {
    cases();
    return true;
  } catch (const std::exception& error) {
    return Failed(error.what());
  }
}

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
      return Failed(
          std::string(mode) + " under a stale guard was admitted or removed a file, with a view edit pending");
    std::ifstream after(path);
    if (std::string(std::istreambuf_iterator<char>(after), {}) != saved)
      return Failed(std::string(mode) + " under a stale guard changed the configuration it refused");
    if (!run({mode, "--clean-expected-invalidation-id=solve"}) || fs::exists(seam) ||
        fs::exists(left) != (std::string(mode) == "--clean-from-control-points"))
      return Failed(std::string(mode) + " under its guard did not clean its scope of a game with a pending view edit");
    // The view edit's plan marked the cleanup as applied, because a reframe deletes nothing.
    // A cleanup that cancels the edit clears the mark with it.
    const auto calibration = YAML::LoadFile(path.string())["hstream_ui"]["stitching_calibration"];
    const auto applied = calibration["artifacts_invalidated"];
    if (calibration["reframe"] || calibration["invalidation_id"].as<std::string>() != "solve" || !applied ||
        applied.as<bool>())
      return Failed(std::string(mode) + " did not cancel the view edit, keep its ID and clear the applied mark");
  }
  return true;
}

// A promoted plan of one frame. `wrapped` gives it the newer scan clock and its reference, one
// second before the end; an older plan is anchored at 5 s.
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

// Selected() with entries of its context replaced, or taken out where the value is null. Three
// of the plans the cases below make this way are ones no version of the code wrote: a plan
// without its anchor, one on the newer clock without its reference, and one on an unknown clock.
// A launch refuses each. The cleaners' reference rule answers for them all the same.
inline YAML::Node SelectedWith(
    const fs::path& game,
    bool wrapped,
    const std::vector<std::pair<const char*, const char*>>& context) {
  auto plan = st::ParsePlayerFrameSelectionPlan(Selected(game, wrapped)).value();
  for (const auto& [key, value] : context) {
    if (value)
      plan.context[key] = value;
    else
      plan.context.erase(key);
  }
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
      return Failed(
          std::string(mode) +
          " was not refused without changes on a legacy-formatted frame selection that has"
          " no retained bundle");
  }
  const auto image = game / "selected.png";
  if (!cv::imwrite(image.string(), cv::Mat(4, 8, CV_8UC3, cv::Scalar::all(120))) ||
      !st::PublishPlayerFrameInputs(game, plan, {{image, image}}).ok())
    return Failed("the frame selection fixture could not publish its retained inputs");
  for (const auto& flags : std::vector<std::vector<const char*>>{
           {"--clean", "--clean-expected-invalidation-id=stale"},
           {"--clean-from-control-points",
            "--clean-expected-invalidation-id=capture",
            "--options=stitching.stitch_frame_time=7"}}) {
    if (!refuses_without_changes(flags))
      return Failed(
          std::string(flags.front()) +
          " under a stale guard or at another reference was not refused without changes"
          " on a legacy-formatted frame selection");
  }
  if (!run({"--clean", "--clean-expected-invalidation-id=capture", "--stitch-frame-time=00:00:05"}) ||
      fs::exists(seam) || !fs::exists(input))
    return Failed("--clean at a legacy-formatted frame selection's own reference did not clean and keep its input");
  const auto result = YAML::LoadFile(config.string());
  const auto repaired = st::ParsePlayerFrameSelectionPlan(result["stitching"]["calibration_frame_selection"]);
  if (!repaired.ok() || repaired->fingerprint != plan.fingerprint ||
      result["rink"]["stitched_output_pending_generation"])
    return Failed("--clean did not publish the repaired frame selection and retire the abandoned output");
  // A replacement checks the plan as this cleanup repaired it. The launch's configuration still
  // has it as the file does, with the reformatted field.
  std::ofstream(config) << original;
  std::ofstream(seam) << "seam";
  if (!run(
          {"--clean",
           "--clean-expected-invalidation-id=capture",
           "--stitch-frame-time=00:00:05",
           "--options=stitching.calibration_frame_count=2"}) ||
      fs::exists(seam) || fs::exists(input) ||
      YAML::LoadFile(config.string())["stitching"]["calibration_frame_selection"])
    return Failed(
        "a replacement of a legacy-formatted frame selection's frames did not release the selection and clean");
  return true;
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
    const auto original = YAML::Dump(game_config) + "\n# Keep this document on refusal\n";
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
      const std::string what = std::string("--clean with ") + option + (selected ? " on a frame selection" : "");
      if (!run({"--clean", guard, option.c_str()}) || fs::exists(seam) || fs::exists(left) != selected)
        return Failed(what + " did not clean its scope");
      const auto after = YAML::LoadFile(path.string());
      if (after["stitching"]["stitch_frame_time"].as<std::string>() != saved_time)
        return Failed(what + " did not keep the saved reference as it was spelled");
      if (selected) {
        const auto plan = st::ParsePlayerFrameSelectionPlan(after["stitching"]["calibration_frame_selection"]);
        if (!plan.ok() ||
            plan->fingerprint !=
                game_config["stitching"]["calibration_frame_selection"]["fingerprint"].as<std::string>())
          return Failed(what + " did not keep the selected plan");
      }
    }
    reset();
    const char* different =
        selected ? "--options=stitching.stitch_frame_time=-1.001" : "--options=stitching.stitch_frame_time=5.251";
    if (run({"--clean", guard, different}) || !fs::exists(seam) || !fs::exists(left))
      return Failed(std::string("--clean with ") + different + " was admitted or removed a file at another reference");
    std::ifstream after(path);
    if (std::string(std::istreambuf_iterator<char>(after), {}) != original)
      return Failed(std::string("--clean with ") + different + " changed the configuration it refused");
  }
  // A compact game: it saves no reference, and its capture is reserved at another reference than
  // the one it inherits. A guarded cleanup that names the capture's reference with
  // --stitch-frame-time has nothing to edit: it cleans, and the game still saves no reference.
  {
    std::ofstream(path)
        << "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: capture, control_points: 750,"
           " frame_count: 1, backend_generation: {invalidation_id: capture, stitch_frame_time: '00:00:05.250'}}}\n";
    std::ofstream(seam) << "old seam";
    std::ofstream(left) << "synchronized input";
    if (!run({"--clean", "--clean-expected-invalidation-id=capture", "--stitch-frame-time=00:00:05.250"}) ||
        fs::exists(seam) || fs::exists(left))
      return Failed("--clean at a reserved capture's own reference did not clean");
    const auto after = YAML::LoadFile(path.string());
    if (after["stitching"] && after["stitching"]["stitch_frame_time"])
      return Failed("--clean at a reserved capture's own reference saved a reference the game did not have");
  }
  YAML::Node saved = YAML::Load(
      "hstream_ui: {stitching_calibration: {status: complete, invalidation_id: promoted, control_points: 750,"
      " frame_count: 1, match_snapshot: saved}}\n"
      "stitching: {stitch_frame_time: '00:00:05', manual_control_points: saved}\n");
  saved["stitching"]["calibration_frame_selection"] = Selected(game);
  // The reference to the selection's retained inputs, as a promotion saves it beside the plan.
  const auto selected_fingerprint = saved["stitching"]["calibration_frame_selection"]["fingerprint"].as<std::string>();
  saved["stitching"]["calibration_frame_inputs_fingerprint"] = selected_fingerprint;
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
      return Failed(
          "a replacement of the selected frames with a limit or a time that does not parse, or under a stale guard,"
          " was not refused without changes");
  }
  // The plan fixes the reference for a cleanup that names another one in an option, without a
  // guard, in either scope.
  for (const char* scope : {"--clean", "--clean-from-control-points"}) {
    if (!refuses(original, {scope, "--options=stitching.stitch_frame_time=00:00:00"}))
      return Failed(
          std::string(scope) +
          " with a reference option that is not a finished calibration's frame selection's was"
          " not refused without changes");
  }
  // The selection's own count replaces nothing. At another reference the plan still fixes the
  // reference. At the plan's own the cleanup keeps the plan, its inputs and the saved edits.
  const char* own_count = "--options=stitching.calibration_frame_count=1";
  if (!refuses(original, {"--clean", new_time, own_count}))
    return Failed("--clean at another reference with the frame selection's own count was not refused without changes");
  reset(original);
  if (!run({"--clean", "--stitch-frame-time=00:00:05", own_count}) || fs::exists(seam) || !fs::exists(left))
    return Failed("--clean at a frame selection's own reference and count did not clean and keep its input");
  {
    const auto after = YAML::LoadFile(path.string());
    const auto plan = st::ParsePlayerFrameSelectionPlan(after["stitching"]["calibration_frame_selection"]);
    if (!plan.ok() || plan->fingerprint != selected_fingerprint ||
        after["stitching"]["calibration_frame_inputs_fingerprint"].as<std::string>("") != selected_fingerprint ||
        after["stitching"]["manual_control_points"].as<std::string>("") != "saved" ||
        after["hstream_ui"]["stitching_calibration"]["frame_count"].as<int>(0) != 1)
      return Failed("--clean at a frame selection's own reference and count did not keep the selected plan");
  }
  // A plan without its anchor records no reference of its own. The game's saved reference stands
  // for it, in the spelling the game saved, and without one no reference can be shown to be the
  // plan's.
  {
    auto legacy = YAML::Load(
        "hstream_ui: {stitching_calibration: {status: complete, invalidation_id: promoted, control_points: 750,"
        " frame_count: 1}}\n");
    legacy["stitching"]["calibration_frame_selection"] = SelectedWith(game, false, {{"decode_anchor_ns", nullptr}});
    const auto unreferenced = YAML::Dump(legacy) + "\n# Keep this document on refusal\n";
    legacy["stitching"]["stitch_frame_time"] = "00:00:05.000";
    const auto referenced = YAML::Dump(legacy) + "\n# Keep this document on refusal\n";
    if (!refuses(unreferenced, {"--clean", "--stitch-frame-time=00:00:05"}))
      return Failed("--clean named a reference for a frame selection that records none and has no saved one");
    if (!refuses(referenced, {"--clean", "--stitch-frame-time=00:00:02"}))
      return Failed("--clean at another reference than the saved one of a selection without an anchor was admitted");
    reset(referenced);
    if (!run({"--clean", "--stitch-frame-time=00:00:05"}) || fs::exists(seam) || !fs::exists(left))
      return Failed("--clean at the saved reference of a selection without an anchor did not clean and keep its input");
    const auto after = YAML::LoadFile(path.string());
    if (!after["stitching"]["calibration_frame_selection"] ||
        after["stitching"]["stitch_frame_time"].as<std::string>("") != "00:00:05.000")
      return Failed("--clean at the saved reference of a selection without an anchor lost the plan or the spelling");
    // An anchor at the start of the recording is a reference like any other.
    legacy["stitching"].remove("stitch_frame_time");
    legacy["stitching"]["calibration_frame_selection"] = SelectedWith(game, false, {{"decode_anchor_ns", "0"}});
    reset(YAML::Dump(legacy) + "\n");
    if (!run({"--clean", "--stitch-frame-time=00:00:00"}) || fs::exists(seam) || !fs::exists(left) ||
        !YAML::LoadFile(path.string())["stitching"]["calibration_frame_selection"])
      return Failed("--clean at the reference of a frame selection anchored at the start did not clean and keep it");
    // A plan on the newer clock has to record its reference, and a clock this build does not
    // know fixes no reference it could compare.
    legacy["stitching"]["stitch_frame_time"] = "-00:00:01";
    for (const auto& [what, context] :
         {std::pair{"records no reference on the newer clock", std::pair{"scan_reference_ns", (const char*)nullptr}},
          std::pair{"names a clock this build does not know", std::pair{"scan_clock", "another-clock"}}}) {
      legacy["stitching"]["calibration_frame_selection"] = SelectedWith(game, true, {context});
      if (!refuses(
              YAML::Dump(legacy) + "\n# Keep this document on refusal\n", {"--clean", "--stitch-frame-time=-00:00:01"}))
        return Failed(std::string("--clean was admitted at the reference of a frame selection that ") + what);
    }
  }
  auto reserved = YAML::Clone(saved);
  auto stamp = reserved["hstream_ui"]["stitching_calibration"];
  stamp["backend_generation"]["invalidation_id"] = "promoted";
  stamp["backend_generation"]["stitch_frame_time"] = "00:00:05";
  const char* guard = "--clean-expected-invalidation-id=promoted";
  // A matching guard protects a running capture's selected inputs.
  stamp["status"] = "pending";
  const auto pending = YAML::Dump(reserved) + "\n# Keep this document on refusal\n";
  auto guarded_replacement = flags(new_time, "--options=hstream_ui.stitching_calibration.control_points=750");
  guarded_replacement.push_back(guard);
  if (!refuses(pending, guarded_replacement))
    return Failed("a guarded replacement of a pending capture's selected frames was not refused without changes");
  // At the capture's own reference too: the count alone needs a generation of its own.
  auto own_reference =
      flags("--stitch-frame-time=00:00:05", "--options=hstream_ui.stitching_calibration.control_points=750");
  own_reference.push_back(guard);
  if (!refuses(pending, own_reference))
    return Failed(
        "a guarded change of a pending capture's frame count at the capture's own reference was not refused without"
        " changes");
  // Without the guard the same replacement starts a generation of its own, which the reserved
  // capture does not hold back.
  reset(pending);
  guarded_replacement.pop_back();
  if (!run(guarded_replacement) || fs::exists(seam) || fs::exists(left))
    return Failed("a replacement of a pending capture's selected frames without a guard did not clean");
  {
    const auto after = YAML::LoadFile(path.string());
    const auto calibration = after["hstream_ui"]["stitching_calibration"];
    if (after["stitching"]["calibration_frame_selection"] || calibration["backend_generation"] ||
        calibration["invalidation_id"].as<std::string>("promoted") == "promoted" ||
        calibration["frame_count"].as<int>(0) != 2)
      return Failed("a replacement of a pending capture's selected frames without a guard kept the capture or its ID");
  }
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
      const std::string what = std::string("a replacement of a completed frame selection ") +
          (has_receipt ? "with" : "without") + " a capture receipt, with " + option + ",";
      if (!run(replacement) || fs::exists(seam) || fs::exists(left))
        return Failed(what + " did not clean");
      const auto after = YAML::LoadFile(path.string());
      const auto calibration = after["hstream_ui"]["stitching_calibration"];
      const auto owner = calibration["invalidation_id"].as<std::string>();
      if (after["stitching"]["calibration_frame_selection"] || after["stitching"]["manual_control_points"] ||
          after["stitching"]["calibration_frame_inputs_fingerprint"] || calibration["match_snapshot"] ||
          calibration["backend_generation"] || calibration["frame_count"].as<int>() != 2 ||
          calibration["control_points"].as<int>() != 600 || calibration["status"].as<std::string>() != "pending" ||
          owner.empty() || owner == "promoted" || after["stitching"]["stitch_frame_time"].as<std::string>() != time)
        return Failed(what + " did not release the selection and stamp a new solve with the launch's sampling");
    }
  }
  // The launch can name its count in any of the four spellings a count has.
  for (const char* key :
       {"pipeline.hmstitcher.calibration-frame-count",
        "pipeline.hmstitcher.calibration_frame_count",
        "hstream_ui.stitching_calibration.frame_count",
        "stitching.calibration_frame_count"}) {
    const std::string count = std::string("--options=") + key + "=2";
    reset(original);
    if (!run({"--clean", new_time, count.c_str(), limit}) || fs::exists(seam) || fs::exists(left))
      return Failed(
          std::string("a replacement of the selected frames that names its count as ") + key + " did not clean");
    const auto after = YAML::LoadFile(path.string());
    if (after["stitching"]["calibration_frame_selection"] ||
        after["hstream_ui"]["stitching_calibration"]["frame_count"].as<int>(0) != 2)
      return Failed(
          std::string("a replacement of the selected frames that names its count as ") + key +
          " kept the selection or did not stamp the count");
  }
  // A game can hold a promoted plan and no stamp at all. The replacement gives it one.
  {
    YAML::Node bare;
    bare["stitching"]["calibration_frame_selection"] = Selected(game);
    reset(YAML::Dump(bare) + "\n");
    if (!run(flags(new_time, limit)) || fs::exists(seam) || fs::exists(left))
      return Failed("a replacement of the selected frames of a game without a stamp did not clean");
    const auto calibration = YAML::LoadFile(path.string())["hstream_ui"]["stitching_calibration"];
    if (calibration["status"].as<std::string>("") != "pending" ||
        calibration["invalidation_id"].as<std::string>("").empty() || calibration["frame_count"].as<int>(0) != 2)
      return Failed("a replacement of the selected frames of a game without a stamp started no solve");
    // The stamp it gives has a new solve's keys and no other.
    std::set<std::string> keys;
    for (const auto& entry : calibration)
      keys.insert(entry.first.as<std::string>());
    if (keys !=
        std::set<std::string>{
            "artifacts_invalidated",
            "control_points",
            "frame_count",
            "invalidation_id",
            "rink_mask_status",
            "stale_from",
            "status"})
      return Failed("a replacement of the selected frames of a game without a stamp stamped other keys than a solve's");
  }
  // An empty worker variable is no setting: the replacement goes on as without it.
  setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "", 1);
  reset(original);
  const bool empty_variable = run(flags(new_time, limit)) && !fs::exists(seam);
  unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  if (!empty_variable)
    return Failed("an empty HM_STITCH_CALIBRATION_FRAME_COUNT stopped a replacement of the selected frames");
  // A worker count that is not the launch's stops the replacement at the plan's own reference
  // too, where no other reference starts the solve: without a guard and under the calibration's.
  setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "3", 1);
  auto at_own_reference = flags("--stitch-frame-time=00:00:05", limit);
  bool other_count = refuses(original, at_own_reference);
  at_own_reference.push_back(guard);
  other_count = other_count && refuses(original, at_own_reference);
  unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  if (!other_count)
    return Failed(
        "a replacement of the selected frames at the plan's own reference went on, or changed the game, under a"
        " worker frame count that is not the launch's");
  saved["stitching"].remove("calibration_frame_selection");
  saved["stitching"].remove("calibration_frame_inputs_fingerprint");
  // Removing an explicit reference equal to the baseline still needs an admitted cleanup.
  auto redundant = YAML::Clone(saved);
  redundant["stitching"]["stitch_frame_time"] = "00:00:00";
  auto calibration = redundant["hstream_ui"]["stitching_calibration"];
  calibration["artifacts_invalidated"] = true;
  for (const char* status : {"complete", "pending"}) {
    calibration["status"] = status;
    const auto document = YAML::Dump(redundant) + "\n# Preserve the game when cleanup is refused\n";
    if (!refuses(document, {"--clean", guard, "--stitch-frame-time=00:00:00"}))
      return Failed(
          std::string("--clean that only drops a redundant reference, on a ") + status +
          " calibration whose cleanup is already recorded, was not refused without changes");
  }
  // A completed calibration from before backend receipts also gets a new generation on a reference edit.
  std::ofstream(path) << saved;
  if (!run({"--clean", "--clean-expected-invalidation-id=promoted", new_time}))
    return Failed("a guarded reference edit of a completed calibration without a capture receipt was refused");
  const auto updated = YAML::LoadFile(path.string())["hstream_ui"]["stitching_calibration"];
  if (updated["status"].as<std::string>() != "pending" || updated["invalidation_id"].as<std::string>() == "promoted")
    return Failed("a reference edit of a completed calibration without a capture receipt started no new generation");
  return true;
}

using Launcher = std::function<bool(const std::vector<const char*>&)>;

// One private game's files and the cleaner under test. Both CLI tests keep their games under
// <root>/games, HOME at <root>/home, which is where the user's defaults file is found, and the
// baseline they give the cleaner in <root>/config-root.
struct CleanGame {
  fs::path state, config, seam, left, defaults, baseline;
  std::function<bool(const std::vector<std::string>&)> run;

  CleanGame(const fs::path& game, const Launcher& launcher)
      : state(game / "_hockeymon"),
        config(state / "config.yaml"),
        seam(state / "seam_file.png"),
        left(state / "left.png"),
        defaults(game.parent_path().parent_path() / "home/.config/hstream-ui/defaults.yaml"),
        baseline(game.parent_path().parent_path() / "config-root/baseline.yaml"),
        run([launcher](const std::vector<std::string>& flags) {
          std::vector<const char*> raw;
          for (const auto& flag : flags)
            raw.push_back(flag.c_str());
          return launcher(raw);
        }) {
    fs::create_directories(state);
    fs::create_directories(defaults.parent_path());
    fs::remove(defaults);
    for (const char* name :
         {"HM_MAX_CONTROL_POINTS", "HM_STITCH_CALIBRATION_FRAME_COUNT", "HSTREAM_CALIBRATION_INVALIDATION_ID"})
      unsetenv(name);
  }
  void Artifacts() const {
    std::ofstream(seam) << "generated seam";
    std::ofstream(left) << "synchronized input";
  }
  // The file Write() makes of a document. It ends in a comment, which a launcher that wrote the
  // same settings again would not keep.
  static std::string Document(const YAML::Node& saved) {
    std::ostringstream out;
    out << saved << "\n# as the test saved it\n";
    return out.str();
  }
  void Write(const YAML::Node& saved) const {
    std::ofstream(config) << Document(saved);
    Artifacts();
  }
  void WriteText(const std::string& document) const {
    std::ofstream(config) << document;
    Artifacts();
  }
  YAML::Node Load() const {
    return YAML::LoadFile(config.string());
  }
  std::string Text() const {
    std::ifstream in(config);
    return std::string(std::istreambuf_iterator<char>(in), {});
  }
  // What a refusal leaves: both artifacts and the file Write() made, byte for byte.
  bool Kept(const YAML::Node& saved) const {
    return fs::exists(seam) && fs::exists(left) && Text() == Document(saved);
  }
};

inline YAML::Node PendingSolve() {
  return YAML::Load(
      "game: {stitching: {frame_offsets: {left: 3, right: 0}}}\n"
      "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: solve, stale_from: input,"
      " control_points: 750, frame_count: 3}}\n"
      "stitching: {camera_fov: broken-for-playback}\n");
}

// An application whose stitcher is active. Its stage resumes the pending generation it finds, which
// gives a cleanup that generation as its owner without a guard.
inline std::string ActiveStitcher(const fs::path& game) {
  const auto application = game.parent_path().parent_path() / "active-stitcher.yaml";
  std::ofstream(application) << "application: {stage: 0, complete-configuration: 1}\n"
                             << "hmstitcher: {enable: 1, one-pass-mode: 1}\n";
  return application.string();
}

// A cleanup that edits no reference and cancels no view edit leaves the stamp as it found it,
// key for key: both cleaners save the same document.
inline bool CheckStampKept(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const auto saved = PendingSolve();
  const auto stamp = YAML::Dump(saved["hstream_ui"]);
  for (const auto& flags : std::vector<std::vector<std::string>>{
           {"--clean"}, {"--clean-from-control-points"}, {"--clean", "--clean-expected-invalidation-id=solve"}}) {
    files.Write(saved);
    if (!files.run(flags) || fs::exists(files.seam))
      return Failed(flags.front() + " of a pending solve failed");
    if (YAML::Dump(files.Load()["hstream_ui"]) != stamp)
      return Failed(
          flags.front() + " changed the stamp of a pending solve it was not asked to edit:\n" +
          YAML::Dump(files.Load()["hstream_ui"]));
  }
  return true;
}

// A complete stage owns the cleanup when its stitcher is on in any of its three ways: enabled,
// configure-only or one-pass. Each of the last two is enough with the stitcher's enable at 0.
inline bool CheckStageOwnsCleanup(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const auto application = game.parent_path().parent_path() / "stage-owner.yaml";
  for (const std::string mode : {"configure-only", "one-pass-mode"}) {
    std::ofstream(application) << "application: {stage: 0, complete-configuration: 1}\n"
                               << "hmstitcher: {enable: 0, " << mode << ": 1}\n";
    files.Write(PendingSolve());
    if (!files.run({"-c", application.string(), "--clean"}) || fs::exists(files.seam))
      return Failed("a complete stage whose stitcher is " + mode + " did not own the cleanup");
  }
  // A stage that names none of the three leaves it to the canonical stitching.enabled, which the
  // baseline turns on. A launch option or the user's Defaults can turn it off, and then the stage
  // owns no cleanup, as one whose stitcher's own enable is 0 owns none.
  std::ofstream(application) << "application: {stage: 0, complete-configuration: 1}\nhmstitcher: {}\n";
  files.Write(PendingSolve());
  if (!files.run({"-c", application.string(), "--clean"}) || fs::exists(files.seam))
    return Failed("a complete stage that leaves its stitcher to stitching.enabled did not own the cleanup");
  files.Write(PendingSolve());
  if (files.run({"-c", application.string(), "--clean", "--options=stitching.enabled=false"}) ||
      !files.Kept(PendingSolve()))
    return Failed("a complete stage owned the cleanup with stitching.enabled turned off by the launch");
  std::ofstream(files.defaults) << "stitching: {enabled: false}\n";
  files.Write(PendingSolve());
  const bool off_by_default = !files.run({"-c", application.string(), "--clean"}) && files.Kept(PendingSolve());
  fs::remove(files.defaults);
  if (!off_by_default)
    return Failed("a complete stage owned the cleanup with stitching.enabled turned off in the user's Defaults");
  std::ofstream(application) << "application: {stage: 0, complete-configuration: 1}\nhmstitcher: {enable: 0}\n";
  files.Write(PendingSolve());
  if (files.run({"-c", application.string(), "--clean"}) || !files.Kept(PendingSolve()))
    return Failed("a complete stage whose stitcher's enable is 0 owned the cleanup");
  // The stitcher's own enable, alone, is the first of the three, and outranks the canonical key.
  std::ofstream(application) << "application: {stage: 0, complete-configuration: 1}\nhmstitcher: {enable: 1}\n";
  for (const auto& flags : std::vector<std::vector<std::string>>{
           {"-c", application.string(), "--clean"},
           {"-c", application.string(), "--clean", "--options=stitching.enabled=false"}}) {
    files.Write(PendingSolve());
    if (!files.run(flags) || fs::exists(files.seam))
      return Failed(
          std::string("a complete stage whose stitcher names its enable alone did not own the cleanup") +
          (flags.size() == 4 ? ", with stitching.enabled turned off" : ""));
  }
  return true;
}

// A saved configuration that is not a map is refused before anything is removed or rewritten.
// A file with no document in it is a game without settings, and cleans.
inline bool CheckConfigurationMustBeMap(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  for (const std::string mode : {"--clean", "--clean-from-control-points"}) {
    for (const std::string document : {"settings\n", "[broken]\n", "- {a: 1}\n- b\n", "settings: [\n"}) {
      files.WriteText(document);
      if (files.run({mode}) || !fs::exists(files.seam) || !fs::exists(files.left) || files.Text() != document)
        return Failed(mode + " cleaned or rewrote a configuration that is not a map: " + document);
    }
    for (const std::string document : {"", "# No game overrides\n"}) {
      files.WriteText(document);
      if (!files.run({mode}) || fs::exists(files.seam))
        return Failed(mode + " refused a configuration file that holds no document");
    }
  }
  return true;
}

// A cleanup without an owner compares the launch only with what a pending stamp, or the game's
// canonical key for the value, records. The desktop's first stamps named no frame count, and a
// count replacement can leave one without a control-point limit.
// A guard names the generation, and an active stitcher's stage resumes the one it finds: the
// worker then needs the limit, and reads a missing frame count as the baseline's.
inline bool CheckUnrecordedSampling(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string guard = "--clean-expected-invalidation-id=solve";
  auto no_count = PendingSolve();
  no_count["hstream_ui"]["stitching_calibration"].remove("frame_count");
  auto no_limit = PendingSolve();
  no_limit["hstream_ui"]["stitching_calibration"].remove("control_points");
  // The user's default differs from the baseline's in the value the stamp leaves out.
  struct Case {
    const char* name;
    YAML::Node stamp;
    const char* user_default;
  };
  for (const auto& [name, stamp, user_default] :
       {Case{"frame count", no_count, "stitching: {calibration_frame_count: 8}\n"},
        Case{"control-point limit", no_limit, "stitching: {control_point_limit: 640}\n"},
        // The same default under the stamp's own key: the game still records no limit.
        Case{"control-point limit", no_limit, "hstream_ui: {stitching_calibration: {control_points: 640}}\n"}}) {
    std::ofstream(files.defaults) << user_default;
    for (const std::string mode : {"--clean", "--clean-from-control-points"}) {
      files.Write(stamp);
      if (!files.run({mode}) || fs::exists(files.seam) ||
          fs::exists(files.left) != (mode == "--clean-from-control-points")) {
        fs::remove(files.defaults);
        std::string named = user_default;
        named.pop_back();
        return Failed(
            mode + " was refused for a pending stamp that records no " + name + ", under the default " + named);
      }
    }
    fs::remove(files.defaults);
  }
  files.Write(no_limit);
  if (files.run({"--clean", guard}) || !files.Kept(no_limit))
    return Failed("a guarded cleanup admitted a pending generation without its control-point limit");
  // Under a guard a stamp without a frame count has the baseline's. The comparison comes before
  // a reference edit, which stamps the launch's count: afterwards the two would agree.
  std::ofstream(files.defaults) << "stitching: {calibration_frame_count: 8}\n";
  files.Write(no_count);
  bool refused = true;
  for (const auto& flags :
       std::vector<std::vector<std::string>>{{"--clean", guard}, {"--clean", guard, "--stitch-frame-time=00:00:02"}})
    refused = refused && !files.run(flags) && files.Kept(no_count);
  fs::remove(files.defaults);
  if (!refused)
    return Failed("a guarded cleanup admitted a frame count that its pending generation does not have");
  // A default under the stamp's own key is not the launch's count, which is the baseline's then,
  // as the count of a stamp that names none is: the guarded cleanup goes on.
  std::ofstream(files.defaults) << "hstream_ui: {stitching_calibration: {frame_count: 8}}\n";
  files.Write(no_count);
  const bool stamp_default = files.run({"--clean", guard}) && !fs::exists(files.seam);
  fs::remove(files.defaults);
  if (!stamp_default)
    return Failed("a guarded cleanup took a default under the stamp's key for the launch's frame count");
  // An active stitcher's stage owns the pending generation as a guard does. A reference edit
  // starts a generation of its own instead, stamped with the launch's count.
  const std::string application = ActiveStitcher(game);
  files.Write(no_limit);
  if (files.run({"-c", application, "--clean"}) || !files.Kept(no_limit))
    return Failed("an active stitcher's cleanup admitted a pending generation without its control-point limit");
  std::ofstream(files.defaults) << "stitching: {calibration_frame_count: 8}\n";
  files.Write(no_count);
  const bool resumed = !files.run({"-c", application, "--clean"}) && files.Kept(no_count);
  files.Write(no_count);
  const bool restamped = files.run({"-c", application, "--clean", "--stitch-frame-time=00:00:02"}) &&
      !fs::exists(files.seam) && files.Load()["hstream_ui"]["stitching_calibration"]["frame_count"].as<int>() == 8;
  fs::remove(files.defaults);
  if (!resumed)
    return Failed("an active stitcher's cleanup admitted a frame count that its pending generation does not have");
  if (!restamped)
    return Failed("an active stitcher's reference edit did not start a generation with the launch's frame count");
  // A reference option equal to the inherited time only drops a redundant saved reference: it
  // starts no solve. The resumed generation is still compared whole, before that is published,
  // and so is one with a pending view edit, before the edit is cancelled.
  const std::string same_time = "--stitch-frame-time=00:00:00";
  auto redundant = YAML::Clone(no_count);
  redundant["stitching"]["stitch_frame_time"] = "00:00:00";
  auto viewed = YAML::Clone(no_count);
  viewed["hstream_ui"]["stitching_calibration"]["stale_from"] = "canvas";
  viewed["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
  viewed["hstream_ui"]["stitching_calibration"]["reframe"]["desired_owner"] = "solve";
  std::ofstream(files.defaults) << "stitching: {calibration_frame_count: 8}\n";
  files.Write(redundant);
  const bool redundant_refused = !files.run({"-c", application, "--clean", same_time}) && files.Kept(redundant);
  files.Write(viewed);
  const bool viewed_refused = !files.run({"-c", application, "--clean"}) && files.Kept(viewed);
  fs::remove(files.defaults);
  if (!redundant_refused)
    return Failed("an active stitcher's cleanup dropped a redundant reference before comparing the solve it resumes");
  if (!viewed_refused)
    return Failed("an active stitcher's cleanup cancelled a view edit before comparing the solve it resumes");
  // A reserved capture's own reference is no edit either, and the solve is compared whole there too.
  auto reserved = YAML::Clone(no_count);
  auto capture = reserved["hstream_ui"]["stitching_calibration"]["backend_generation"];
  capture["invalidation_id"] = "solve";
  capture["stitch_frame_time"] = "00:00:05";
  std::ofstream(files.defaults) << "stitching: {calibration_frame_count: 8}\n";
  files.Write(reserved);
  const bool reserved_refused =
      !files.run({"-c", application, "--clean", "--stitch-frame-time=00:00:05"}) && files.Kept(reserved);
  fs::remove(files.defaults);
  if (!reserved_refused)
    return Failed(
        "an active stitcher's cleanup at a reserved capture's reference did not compare the solve it resumes");
  // A promoted frame selection's own reference is no edit either: the plan fixes it, and the
  // solve the stage resumes is compared whole there as well.
  auto selected = YAML::Clone(no_limit);
  selected["hstream_ui"]["stitching_calibration"]["frame_count"] = 1;
  selected["stitching"]["calibration_frame_selection"] = Selected(game);
  files.Write(selected);
  if (files.run({"-c", application, "--clean", "--stitch-frame-time=00:00:05"}) || !files.Kept(selected))
    return Failed("an active stitcher's cleanup at a frame selection's reference did not compare the solve it resumes");
  // Without an owner the same option goes on, whatever the stamp leaves out.
  auto redundant_limit = YAML::Clone(no_limit);
  redundant_limit["stitching"]["stitch_frame_time"] = "00:00:00";
  files.Write(redundant_limit);
  if (!files.run({"--clean", same_time}) || fs::exists(files.seam))
    return Failed("a redundant reference made a cleanup without an owner compare a value its stamp leaves out");
  // The resumed generation also decides what a plain --clean does: nothing when its cleanup is
  // already recorded, and the control-point scope when it is stale from the features on.
  auto applied = PendingSolve();
  applied["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
  files.Write(applied);
  if (files.run({"-c", application, "--clean"}) || !files.Kept(applied))
    return Failed("an active stitcher's cleanup repeated a cleanup its pending generation records as applied");
  // Without an owner the recorded cleanup is no obstacle: a plain --clean under the bundled
  // application cleans again. And the stage's own claim to the solve does not replace a guard
  // that names another generation.
  files.Write(applied);
  if (!files.run({"--clean"}) || fs::exists(files.seam))
    return Failed("a cleanup without an owner was stopped by a cleanup its pending generation records as applied");
  files.Write(PendingSolve());
  if (files.run({"-c", application, "--clean", "--clean-expected-invalidation-id=stale"}) ||
      !files.Kept(PendingSolve()))
    return Failed("an active stitcher's cleanup ignored a guard that names another generation");
  auto features = PendingSolve();
  features["hstream_ui"]["stitching_calibration"]["stale_from"] = "features";
  files.Write(features);
  if (!files.run({"-c", application, "--clean"}) || fs::exists(files.seam) || !fs::exists(files.left))
    return Failed("an active stitcher's cleanup of a generation stale from the features removed the wrong scope");
  // Only a stage that resumes the solve takes its scope from it: under the bundled application a
  // guarded --clean of the same generation removes everything. So does the active stitcher's own
  // --clean of a generation that is stale from the input.
  files.Write(features);
  if (!files.run({"--clean", guard}) || fs::exists(files.seam) || fs::exists(files.left))
    return Failed("a guarded --clean of a generation stale from the features kept the synchronized inputs");
  files.Write(PendingSolve());
  if (!files.run({"-c", application, "--clean"}) || fs::exists(files.seam) || fs::exists(files.left))
    return Failed("an active stitcher's --clean of a generation stale from the input kept the synchronized inputs");
  return true;
}

// A pending stamp that records no frame count, in a game that saves none either and has a
// promoted frame selection of one pair. A cleanup that owns the solve reads the missing count as
// the baseline's four, and not as the size of the selection's plan. Without a reference edit it
// holds the launch to that four and refuses another count, the plan's own size too, with the
// game as it was. With a reference edit at the plan's own reference it refuses the plan's size,
// which replaces nothing and is not the four, and takes four, which replaces the selection.
inline bool CheckUnrecordedCountBesideSelection(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string guard = "--clean-expected-invalidation-id=solve";
  const std::string application = ActiveStitcher(game);
  const std::string count = "--options=stitching.calibration_frame_count=";
  auto saved = PendingSolve();
  saved["hstream_ui"]["stitching_calibration"].remove("frame_count");
  saved["stitching"]["calibration_frame_selection"] = Selected(game);
  const auto fingerprint = saved["stitching"]["calibration_frame_selection"]["fingerprint"].as<std::string>();
  // What a cleanup that keeps the selection leaves: no seam, the selected input and the plan.
  const auto selection_kept = [&] {
    if (fs::exists(files.seam) || !fs::exists(files.left))
      return false;
    const auto plan = st::ParsePlayerFrameSelectionPlan(files.Load()["stitching"]["calibration_frame_selection"]);
    return plan.ok() && plan->fingerprint == fingerprint;
  };
  // An active stitcher's stage resumes the solve it finds. With no reference edit nothing
  // replaces the selection, so the launch's count is held to the solve's: in either scope, in
  // the stitcher's own spelling of the count, and where it is the size of the plan.
  for (const auto& flags : std::vector<std::vector<std::string>>{
           {"--clean", count + "3"},
           {"--clean-from-control-points", count + "3"},
           {"--clean", "--options=pipeline.hmstitcher.calibration-frame-count=3"},
           {"--clean", count + "1"}}) {
    files.Write(saved);
    if (files.run({"-c", application, flags[0], flags[1]}) || !files.Kept(saved))
      return Failed(
          "an active stitcher's cleanup without a reference edit admitted a frame count that is not the baseline's,"
          " or its refusal changed the game, on a stamp that records none beside a frame selection: " +
          flags[0] + " " + flags[1]);
  }
  for (const auto& flags : std::vector<std::vector<std::string>>{{"--clean"}, {"--clean", count + "4"}}) {
    files.Write(saved);
    std::vector<std::string> launch{"-c", application};
    launch.insert(launch.end(), flags.begin(), flags.end());
    if (!files.run(launch) || !selection_kept())
      return Failed(
          std::string("an active stitcher's cleanup that names ") + (flags.size() == 1 ? "no" : "the baseline's") +
          " frame count did not clean and keep the frame selection of a stamp that records no count");
  }
  // Under the guard, with a reference edit at the plan's own reference. The plan's size replaces
  // nothing there, so it is held to the solve's count, and the solve has four.
  const std::string own_reference = "--stitch-frame-time=00:00:05";
  for (const std::string scope : {"--clean", "--clean-from-control-points"}) {
    files.Write(saved);
    if (files.run({scope, guard, own_reference, count + "1"}) || !files.Kept(saved))
      return Failed(
          scope +
          " under its guard, at a frame selection's own reference, admitted the selection's size for the frame count"
          " of a stamp that records none, or its refusal changed the game");
  }
  files.Write(saved);
  if (!files.run({"--clean", guard, own_reference}) || !selection_kept())
    return Failed(
        "a guarded cleanup at a frame selection's own reference that names no frame count did not clean and keep the"
        " selection of a stamp that records no count");
  // Four is not the plan's size: with the reference edit it replaces the selection, and the
  // solve it leaves pending has four frames.
  files.Write(saved);
  if (!files.run({"--clean", guard, own_reference, count + "4"}) || fs::exists(files.seam) || fs::exists(files.left))
    return Failed(
        "a guarded cleanup at a frame selection's own reference that names the baseline's frame count did not"
        " replace the selection and clean");
  const auto replaced = files.Load();
  if (replaced["stitching"]["calibration_frame_selection"] ||
      replaced["hstream_ui"]["stitching_calibration"]["frame_count"].as<int>(0) != 4)
    return Failed(
        "a guarded cleanup at a frame selection's own reference that names the baseline's frame count kept the"
        " selection or did not stamp four frames");
  return true;
}

// Launch sampling against a pending solve: options, their aliases and the worker environment.
inline bool CheckPendingSampling(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string guard = "--clean-expected-invalidation-id=solve";
  const std::string changed_time = "--stitch-frame-time=-00:00:01.500";
  const auto sampling = PendingSolve();
  for (const auto& [name, conflicting] :
       {std::pair{"HM_MAX_CONTROL_POINTS", "751"}, std::pair{"HM_STITCH_CALIBRATION_FRAME_COUNT", "1"}}) {
    setenv(name, conflicting, 1);
    files.Write(sampling);
    bool kept = true;
    for (const auto& flags : std::vector<std::vector<std::string>>{
             {"--clean", guard}, {"--clean-from-control-points"}, {"--clean", guard, changed_time}})
      kept = kept && !files.run(flags) && files.Kept(sampling);
    unsetenv(name);
    if (!kept)
      return Failed(std::string(name) + " conflicted with the pending solve but its state or artifacts changed");
  }
  setenv("HM_MAX_CONTROL_POINTS", "750", 1);
  setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "3", 1);
  files.Write(sampling);
  const bool matching =
      files.run({"--clean-from-control-points", guard}) && !fs::exists(files.seam) && fs::exists(files.left);
  unsetenv("HM_MAX_CONTROL_POINTS");
  unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  if (!matching)
    return Failed("a matching pending calibration environment blocked the cleanup");
  // With and without a guard: under one, the NVIDIA configurator has a later comparison of its
  // own, so only the plain cleanup shows whether the shared one ran.
  for (const std::string option :
       {"--options=hstream_ui.stitching_calibration.control_points=751",
        "--options=stitching.calibration_frame_count=4"}) {
    for (const auto& flags : std::vector<std::vector<std::string>>{
             {"--clean", guard, option}, {"--clean", option}, {"--clean-from-control-points", option}}) {
      files.Write(sampling);
      if (files.run(flags) || !files.Kept(sampling))
        return Failed("a launch sampling override displaced the pending solve: " + flags.front() + " " + option);
    }
  }
  const std::string dashed = "pipeline.hmstitcher.calibration-frame-count=";
  const std::string underscored = "pipeline.hmstitcher.calibration_frame_count=";
  const std::string canonical = "stitching.calibration_frame_count=";
  for (const auto& option :
       {dashed + "4", underscored + "bad", canonical + "3," + dashed + "4", dashed + "bad," + underscored + "3"}) {
    files.Write(sampling);
    if (files.run({"--clean", guard, "--options=" + option}) || !files.Kept(sampling))
      return Failed("the worker's frame count would reject this pending solve: " + option);
  }
  for (const auto& option :
       {dashed + "3",
        underscored + "3",
        canonical + "4," + underscored + "3",
        underscored + "bad," + dashed + "3",
        canonical + "4,hstream_ui.stitching_calibration.frame_count=3",
        std::string("stitching.control_point_limit=999")}) {
    files.Write(sampling);
    if (!files.run({"--clean-from-control-points", guard, "--options=" + option}) || fs::exists(files.seam) ||
        !fs::exists(files.left))
      return Failed("cleanup rejected an effective worker setting that matches the pending solve: " + option);
  }
  auto canonical_game = YAML::Clone(sampling);
  canonical_game["stitching"]["calibration_frame_count"] = 3;
  canonical_game["hstream_ui"]["stitching_calibration"].remove("frame_count");
  std::ofstream(files.defaults) << "hstream_ui: {stitching_calibration: {frame_count: 4}}\n"
                                << "pipeline: {hmstitcher: {calibration-frame-count: 5}}\n";
  files.Write(canonical_game);
  const bool lower_layers = files.run({"--clean", guard}) && !fs::exists(files.seam);
  fs::remove(files.defaults);
  if (!lower_layers)
    return Failed("lower-layer aliases displaced the worker's canonical saved frame count");
  // A launch can name its count in the stamp's own spelling. A reference option or a pending
  // view edit makes the NVIDIA configurator take the saved stamp for its own, and that count goes
  // with the old one. The cleanup compared it before it wrote; it must not look for it again
  // after the redundant reference is dropped or the view edit cancelled.
  const std::string same_time = "--stitch-frame-time=00:00:00";
  const std::string application = ActiveStitcher(game);
  auto redundant = YAML::Clone(canonical_game);
  redundant["stitching"]["stitch_frame_time"] = "00:00:00";
  auto viewed = YAML::Clone(canonical_game);
  viewed["hstream_ui"]["stitching_calibration"]["stale_from"] = "canvas";
  viewed["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
  viewed["hstream_ui"]["stitching_calibration"]["reframe"]["desired_owner"] = "solve";
  for (const auto& owner : std::vector<std::vector<std::string>>{{guard}, {"-c", application}}) {
    const auto with = [&](std::vector<std::string> flags) {
      flags.insert(flags.begin(), owner.begin(), owner.end());
      return flags;
    };
    const std::string count = "--options=hstream_ui.stitching_calibration.frame_count=";
    const std::string who = owner.size() == 1 ? "a guarded cleanup" : "an active stitcher's cleanup";
    files.Write(redundant);
    if (files.run(with({"--clean", same_time, count + "4"})) || !files.Kept(redundant))
      return Failed(who + " took a stamp-spelled count that its pending solve does not have");
    if (!files.run(with({"--clean", same_time, count + "3"})) || fs::exists(files.seam) ||
        files.Load()["stitching"]["stitch_frame_time"])
      return Failed(
          who + " looked for the launch's stamp-spelled count again after it dropped the redundant reference");
    files.Write(canonical_game);
    if (!files.run(with({"--clean", same_time, count + "3"})) || fs::exists(files.seam))
      return Failed(who + " looked for the launch's stamp-spelled count again at a reference that changes nothing");
    files.Write(viewed);
    if (!files.run(with({"--clean", count + "3"})) || fs::exists(files.seam) ||
        files.Load()["hstream_ui"]["stitching_calibration"]["reframe"])
      return Failed(who + " looked for the launch's stamp-spelled count again after it cancelled a view edit");
  }
  auto legacy_sampling = YAML::Clone(canonical_game);
  legacy_sampling["stitching"]["control_point_limit"] = 400;
  legacy_sampling["hstream_ui"]["stitching_calibration"].remove("control_points");
  for (const std::string scope : {"--clean", "--clean-from-control-points"}) {
    files.Write(legacy_sampling);
    if (files.run({scope, guard, "--options=stitching.control_point_limit=401"}) || !files.Kept(legacy_sampling))
      return Failed("cleanup displaced a legacy capture's canonical control-point limit");
    setenv("HM_MAX_CONTROL_POINTS", "401", 1);
    const bool refused = !files.run({scope, guard}) && files.Kept(legacy_sampling);
    unsetenv("HM_MAX_CONTROL_POINTS");
    if (!refused)
      return Failed("the worker environment displaced a legacy capture's control-point limit");
    if (!files.run({scope, guard}) || fs::exists(files.seam))
      return Failed("cleanup rejected a matching legacy control-point limit");
  }
  // The user's Defaults can hold a limit in the stamp's spelling, which read_control_point_limit
  // prefers to the game's canonical key. That is no launch setting: a cleanup without an owner
  // goes on, and one that owns the solve compares the two as the worker would.
  std::ofstream(files.defaults) << "hstream_ui: {stitching_calibration: {control_points: 640}}\n";
  bool defaults_admitted = true, defaults_owned = true;
  for (const std::string scope : {"--clean", "--clean-from-control-points"}) {
    files.Write(legacy_sampling);
    defaults_owned = defaults_owned && !files.run({scope, guard}) && files.Kept(legacy_sampling);
    defaults_admitted = defaults_admitted && files.run({scope}) && !fs::exists(files.seam);
  }
  // A reference edit without an owner starts a solve of its own, and stamps it with the limit the
  // launch reads, which is that default. The comparison before the edit leaves the worker
  // environment alone: a limit it had published there would be the one stamped.
  files.Write(legacy_sampling);
  const bool defaults_edited = files.run({"--clean", "--stitch-frame-time=00:00:02"}) && !fs::exists(files.seam);
  const int defaults_stamped =
      defaults_edited ? files.Load()["hstream_ui"]["stitching_calibration"]["control_points"].as<int>(0) : 0;
  fs::remove(files.defaults);
  if (!defaults_admitted)
    return Failed("a user default displaced a canonical saved limit in a cleanup without an owner");
  if (!defaults_owned)
    return Failed("a guarded cleanup did not compare a user default with the canonical saved limit");
  if (defaults_stamped != 640)
    return Failed(
        "a reference edit without an owner did not stamp its solve with the launch's limit, where the game keeps"
        " another under the canonical key");
  // A Default of 400 in the stamp's spelling is the worker's limit even when the launch names
  // another canonical one, so that launch agrees with this solve. An owner's cleanup has to give
  // that answer once: after it has cancelled a view edit or dropped a redundant reference, or
  // taken the saved stamp at a reference that changes nothing, it must not read the launch again
  // and find the canonical 401.
  std::ofstream(files.defaults) << "hstream_ui: {stitching_calibration: {control_points: 400}}\n";
  const std::string other_limit = "--options=stitching.control_point_limit=401";
  auto viewed_legacy = YAML::Clone(legacy_sampling);
  viewed_legacy["hstream_ui"]["stitching_calibration"]["stale_from"] = "canvas";
  viewed_legacy["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
  viewed_legacy["hstream_ui"]["stitching_calibration"]["reframe"]["desired_owner"] = "solve";
  auto redundant_legacy = YAML::Clone(legacy_sampling);
  redundant_legacy["stitching"]["stitch_frame_time"] = "00:00:00";
  std::string compared_twice;
  for (const auto& owner : std::vector<std::vector<std::string>>{{guard}, {"-c", application}}) {
    const auto with = [&](std::vector<std::string> flags) {
      flags.insert(flags.begin(), owner.begin(), owner.end());
      return flags;
    };
    const std::string who = owner.size() == 1 ? "a guarded cleanup" : "an active stitcher's cleanup";
    files.Write(viewed_legacy);
    if (!files.run(with({"--clean", other_limit})) || fs::exists(files.seam) ||
        files.Load()["hstream_ui"]["stitching_calibration"]["reframe"])
      compared_twice = who + " read the launch's limit again after it cancelled a view edit";
    files.Write(redundant_legacy);
    if (!files.run(with({"--clean", same_time, other_limit})) || fs::exists(files.seam))
      compared_twice = who + " read the launch's limit again after it dropped a redundant reference";
    files.Write(legacy_sampling);
    if (!files.run(with({"--clean", same_time, other_limit})) || fs::exists(files.seam))
      compared_twice = who + " read the launch's limit again at a reference that changes nothing";
  }
  fs::remove(files.defaults);
  if (!compared_twice.empty())
    return Failed(compared_twice);
  // Without an owner too, the game's canonical keys bind a stamp that leaves the value out.
  for (const std::string scope : {"--clean", "--clean-from-control-points"}) {
    for (const std::string option :
         {"--options=stitching.control_point_limit=401", "--options=stitching.calibration_frame_count=4"}) {
      files.Write(legacy_sampling);
      if (files.run({scope, option}) || !files.Kept(legacy_sampling))
        return Failed("a cleanup without an owner displaced a canonical saved value: " + scope + " " + option);
    }
  }
  legacy_sampling["hstream_ui"]["stitching_calibration"]["control_points"] = "invalid";
  files.Write(legacy_sampling);
  if (files.run({"--clean", guard}) || !files.Kept(legacy_sampling))
    return Failed("a canonical limit hid an invalid saved control-point stamp");
  auto unrepresentable = YAML::Clone(sampling);
  unrepresentable["hstream_ui"]["stitching_calibration"]["control_points"] = "2147483648";
  files.Write(unrepresentable);
  if (files.run({"--clean", guard}) || !files.Kept(unrepresentable))
    return Failed("cleanup accepted a control-point limit beyond the worker's integer range");
  // A launch frame count replaces a promoted selection only together with a reference edit.
  auto selected_solve = PendingSolve();
  selected_solve["hstream_ui"]["stitching_calibration"]["frame_count"] = 1;
  selected_solve["stitching"]["calibration_frame_selection"] = Selected(game);
  for (const auto& flags : std::vector<std::vector<std::string>>{
           {"--clean", guard, "--options=pipeline.hmstitcher.calibration-frame-count=2"},
           {"--clean", "--options=pipeline.hmstitcher.calibration-frame-count=2"}}) {
    files.Write(selected_solve);
    if (files.run(flags) || !files.Kept(selected_solve))
      return Failed("a launch frame count displaced a promoted selection without a reference edit");
  }
  // A stamp whose count is not the game's canonical one is refused where a launch replaces the
  // selection as well, under the guard and without it: the replacement would write both counts.
  auto contradicting = YAML::Clone(selected_solve);
  contradicting["stitching"]["calibration_frame_count"] = 5;
  for (const auto& flags : std::vector<std::vector<std::string>>{
           {"--clean", guard, changed_time, "--options=pipeline.hmstitcher.calibration-frame-count=2"},
           {"--clean", changed_time, "--options=pipeline.hmstitcher.calibration-frame-count=2"}}) {
    files.Write(contradicting);
    if (files.run(flags) || !files.Kept(contradicting))
      return Failed(
          "a replacement of the selected frames went on, or changed the game, where the stamp's count is not the"
          " game's canonical one");
  }
  // The same game saves no reference, and the plan's is not the one it inherits. A cleanup that
  // names neither a count nor a reference is held to neither: it cleans and keeps the plan.
  for (const auto& flags : std::vector<std::vector<std::string>>{{"--clean", guard}, {"--clean"}}) {
    files.Write(selected_solve);
    if (!files.run(flags) || fs::exists(files.seam) || !fs::exists(files.left) ||
        !files.Load()["stitching"]["calibration_frame_selection"])
      return Failed("--clean of a promoted selection that saves no reference did not clean and keep the plan");
  }
  return true;
}

// A reserved capture holds a launch to its playback start only when the launch names one.
inline bool CheckReservedPlaybackStart(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string guard = "--clean-expected-invalidation-id=solve";
  auto reserved = PendingSolve();
  auto capture = reserved["hstream_ui"]["stitching_calibration"]["backend_generation"];
  capture["invalidation_id"] = "solve";
  capture["stitch_frame_time"] = "00:00:00";
  capture["playback_start_ns"] = 8000000000ULL;
  files.Write(reserved);
  if (!files.run({"--clean", guard}) || fs::exists(files.seam))
    return Failed("a cleanup that names no playback start was held to a reserved capture's");
  files.Write(reserved);
  if (files.run({"--clean", guard, "--start-time=15"}) || !files.Kept(reserved))
    return Failed("a cleanup that names another playback start than a reserved capture's was admitted");
  files.Write(reserved);
  if (!files.run({"--clean", guard, "--start-time=00:00:08"}) || fs::exists(files.seam))
    return Failed("a cleanup that names a reserved capture's own playback start was refused");
  return true;
}

// A reference edit that starts a generation stamps the launch's sampling: explicit options first,
// then the worker environment, then inherited defaults. A setting the worker would refuse changes nothing.
inline bool CheckFreshSampling(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const auto empty = YAML::Load("{}");
  auto finished = PendingSolve();
  finished["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  finished["stitching"]["calibration_frame_count"] = 3;
  const std::string new_time = "--stitch-frame-time=00:00:02";
  for (const auto& original : {empty, finished}) {
    for (const std::string option :
         {"pipeline.hmstitcher.calibration_frame_count=bad",
          "hstream_ui.stitching_calibration.control_points=invalid"}) {
      files.Write(original);
      if (files.run({"--clean", new_time, "--options=" + option}) || !files.Kept(original))
        return Failed("an invalid sampling setting changed a fresh calibration: " + option);
    }
    const std::vector<std::string> flags{
        "--clean",
        new_time,
        "--options=pipeline.hmstitcher.calibration-frame-count=7,"
        "stitching.calibration_frame_count=5,hstream_ui.stitching_calibration.control_points=600"};
    for (const auto& [key, value] :
         {std::pair{"HM_MAX_CONTROL_POINTS", "601"}, std::pair{"HM_STITCH_CALIBRATION_FRAME_COUNT", "5"}}) {
      files.Write(original);
      setenv(key, value, 1);
      const bool refused = !files.run(flags) && files.Kept(original);
      unsetenv(key);
      if (!refused)
        return Failed(std::string("conflicting worker sampling changed a fresh calibration: ") + key);
    }
    files.Write(original);
    if (!files.run(flags) || fs::exists(files.seam))
      return Failed("a fresh calibration could not use explicit launch sampling");
    const auto stamp = files.Load()["hstream_ui"]["stitching_calibration"];
    if (stamp["frame_count"].as<int>() != 7 || stamp["control_points"].as<int>() != 600)
      return Failed("a fresh calibration discarded the launch sampling settings");
    // A game that saves a count of its own keeps it equal to the stamp's. One that saves none
    // gets none.
    const auto own_count = files.Load()["stitching"]["calibration_frame_count"];
    if (original["stitching"] ? own_count.as<int>(0) != 7 : bool(own_count))
      return Failed("a fresh calibration's saved frame count did not follow the game's own");
    std::ofstream(files.seam) << "regenerated";
    if (!files.run(flags) || fs::exists(files.seam))
      return Failed("the same launch rejected the new generation's saved sampling");
  }
  files.Write(empty);
  setenv("HM_MAX_CONTROL_POINTS", "630", 1);
  setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "6", 1);
  const bool from_environment = files.run({"--clean", new_time}) && !fs::exists(files.seam);
  unsetenv("HM_MAX_CONTROL_POINTS");
  unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  if (!from_environment)
    return Failed("a fresh calibration could not use environment sampling");
  const auto environment_stamp = files.Load()["hstream_ui"]["stitching_calibration"];
  if (environment_stamp["frame_count"].as<int>() != 6 || environment_stamp["control_points"].as<int>() != 630)
    return Failed("a fresh calibration lost its environment sampling settings");
  std::ofstream(files.defaults) << "stitching: {calibration_frame_count: 8, control_point_limit: 640}\n";
  files.Write(empty);
  const bool inherited = files.run({"--clean", new_time}) && !fs::exists(files.seam);
  fs::remove(files.defaults);
  if (!inherited)
    return Failed("a fresh calibration could not inherit capture defaults");
  const auto inherited_stamp = files.Load()["hstream_ui"]["stitching_calibration"];
  if (inherited_stamp["frame_count"].as<int>() != 8 || inherited_stamp["control_points"].as<int>() != 640)
    return Failed("a fresh calibration lost its inherited capture defaults");
  // A pending solve edited under its guard keeps its ID. Any other edit starts a solve with a new one.
  const std::string guard = "--clean-expected-invalidation-id=solve";
  const auto owner = [&] {
    return files.Load()["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>();
  };
  // Either way the new stamp keeps the sampling the old one recorded, when the launch names none.
  const auto sampling_kept = [&] {
    const auto stamp = files.Load()["hstream_ui"]["stitching_calibration"];
    return stamp["frame_count"].as<int>(0) == 3 && stamp["control_points"].as<int>(0) == 750;
  };
  files.Write(PendingSolve());
  if (!files.run({"--clean", guard, new_time}) || owner() != "solve")
    return Failed("a pending solve edited under its guard did not keep its ID");
  if (!sampling_kept())
    return Failed("a pending solve edited under its guard did not keep its recorded sampling");
  files.Write(PendingSolve());
  if (!files.run({"--clean", new_time}) || owner().empty() || owner() == "solve")
    return Failed("a pending solve edited without its guard kept its ID");
  if (!sampling_kept())
    return Failed("a pending solve edited without its guard did not keep its recorded sampling");
  files.Write(finished);
  if (!files.run({"--clean", guard, new_time}) || owner().empty() || owner() == "solve")
    return Failed("a completed calibration edited under its guard kept its ID");
  // --stitch-frame-time is the edit. A reference the same launch names in --options is not held
  // to the pending solve's, which the edit replaces, and does not displace the edit's own.
  files.Write(PendingSolve());
  if (!files.run({"--clean", new_time, "--options=stitching.stitch_frame_time=00:00:07"}) || fs::exists(files.seam) ||
      files.Load()["stitching"]["stitch_frame_time"].as<std::string>("") != "00:00:02")
    return Failed("a reference option beside --stitch-frame-time stopped the edit or displaced its reference");
  // A cleanup that owns the solve it starts records that solve's sampling in the new stamp and
  // then deletes. These games save no count, so the stamp has to take the worker environment's.
  auto uncounted = YAML::Clone(finished);
  uncounted["hstream_ui"]["stitching_calibration"].remove("frame_count");
  uncounted["stitching"].remove("calibration_frame_count");
  const std::string application = ActiveStitcher(game);
  struct Owned {
    YAML::Node saved;
    std::vector<std::string> flags;
  };
  setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "6", 1);
  std::string lost;
  for (const auto& [saved, flags] : std::vector<Owned>{
           {uncounted, {"--clean", guard, new_time}},
           {uncounted, {"--clean-from-control-points", guard, new_time}},
           {uncounted, {"-c", application, "--clean", new_time}},
           {empty, {"-c", application, "--clean", new_time}}}) {
    files.Write(saved);
    if (!files.run(flags) || fs::exists(files.seam) ||
        files.Load()["hstream_ui"]["stitching_calibration"]["frame_count"].as<int>() != 6)
      lost = flags.front() == "-c" ? "an active stitcher's cleanup" : "a guarded cleanup";
  }
  unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  if (!lost.empty())
    return Failed(lost + " that starts a solve did not stamp the environment's frame count and clean");
  return true;
}

// A game without private settings has none after its cleanup either. A reference edit gives it
// some: the ones the same edit saves for a game whose settings file holds no document, which are
// the new solve's stamp and what the cleanup itself publishes.
inline bool CheckNoSettingsCreated(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  for (const std::string mode : {"--clean", "--clean-from-control-points"}) {
    fs::remove(files.config);
    files.Artifacts();
    if (!files.run({mode}) || fs::exists(files.seam) || fs::exists(files.config))
      return Failed(mode + " failed on a game without private settings or created them");
    // Naming the reference the game inherits is no edit, and publishes nothing either.
    files.Artifacts();
    if (!files.run({mode, "--stitch-frame-time=00:00:00"}) || fs::exists(files.seam) || fs::exists(files.config))
      return Failed(mode + " at the inherited reference failed on a game without private settings or created them");
  }
  std::string saved[2];
  for (const bool empty_file : {true, false}) {
    fs::remove(files.config);
    if (empty_file)
      files.WriteText("# No game overrides\n");
    else
      files.Artifacts();
    if (!files.run({"--clean", "--stitch-frame-time=00:00:02"}) || fs::exists(files.seam) || !fs::exists(files.config))
      return Failed("a reference edit failed on a game without private settings or saved none");
    auto document = files.Load();
    auto stamp = document["hstream_ui"]["stitching_calibration"];
    if (stamp["status"].as<std::string>() != "pending" || stamp["invalidation_id"].as<std::string>().empty())
      return Failed("a reference edit on a game without private settings started no solve");
    stamp.remove("invalidation_id");
    saved[empty_file] = YAML::Dump(document);
  }
  if (saved[0] != saved[1])
    return Failed(
        "a reference edit saved other settings for a game without a settings file:\n" + saved[0] + "\n" + saved[1]);
  return true;
}

// A launch option that names the pending stamp's own status, ID or cleanup mark differently is
// refused, and so is a mark that is neither set nor clear. The mark as the stamp has it, however
// it is spelled, is no contradiction.
inline bool CheckStampOptions(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string guard = "--clean-expected-invalidation-id=solve";
  const std::string option = "--options=hstream_ui.stitching_calibration.";
  const auto saved = PendingSolve();
  for (const std::string contradiction :
       {"status=complete", "invalidation_id=other", "artifacts_invalidated=true", "artifacts_invalidated=maybe"}) {
    files.Write(saved);
    if (files.run({"--clean", guard, option + contradiction}) || !files.Kept(saved))
      return Failed("a launch option contradicted the pending stamp and the cleanup went on: " + contradiction);
  }
  for (const std::string same : {"artifacts_invalidated=0", "artifacts_invalidated=false"}) {
    files.Write(saved);
    if (!files.run({"--clean", guard, option + same}) || fs::exists(files.seam))
      return Failed("a launch option that repeats the pending stamp's cleanup mark stopped the cleanup: " + same);
  }
  // The same options beside a reference edit, under the guard and without it. The refusal comes
  // before the edit is published: a cleaner that compared the option later would have saved it.
  for (const std::string contradiction :
       {"status=complete", "invalidation_id=other", "artifacts_invalidated=true", "artifacts_invalidated=maybe"}) {
    for (const auto& flags : std::vector<std::vector<std::string>>{
             {"--clean", guard, "--stitch-frame-time=00:00:02", option + contradiction},
             {"--clean-from-control-points", "--stitch-frame-time=00:00:02", option + contradiction}}) {
      files.Write(saved);
      if (files.run(flags) || !files.Kept(saved))
        return Failed(
            flags.front() +
            " with a reference edit went on, or changed the game, under a launch option that"
            " contradicts the pending stamp: " +
            contradiction);
    }
  }
  // The mark can also come from a settings overlay, with a reference edit or without one.
  const auto overlay = game.parent_path().parent_path() / "cleanup-mark.yaml";
  std::ofstream(overlay) << "hstream_ui: {stitching_calibration: {artifacts_invalidated: true}}\n";
  for (const auto& flags : std::vector<std::vector<std::string>>{
           {"--clean", guard, "--settings-overlay=" + overlay.string()},
           {"--clean-from-control-points",
            guard,
            "--stitch-frame-time=00:00:02",
            "--settings-overlay=" + overlay.string()}}) {
    files.Write(saved);
    if (files.run(flags) || !files.Kept(saved))
      return Failed("a settings overlay contradicted the pending stamp's cleanup mark and the cleanup went on");
  }
  // A mark that is set is contradicted by one that is clear: a pending view edit has it set.
  auto viewed = PendingSolve();
  viewed["hstream_ui"]["stitching_calibration"]["stale_from"] = "canvas";
  viewed["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
  viewed["hstream_ui"]["stitching_calibration"]["reframe"]["desired_owner"] = "solve";
  for (const std::string clear : {"artifacts_invalidated=false", "artifacts_invalidated=0"}) {
    files.Write(viewed);
    if (files.run({"--clean", guard, option + clear}) || !files.Kept(viewed))
      return Failed("a launch option cleared a pending view edit's cleanup mark and the cleanup went on: " + clear);
  }
  // The same for a mark that is set, in either spelling, in a cleanup without an owner.
  auto applied = PendingSolve();
  applied["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
  for (const std::string same : {"artifacts_invalidated=1", "artifacts_invalidated=true"}) {
    files.Write(applied);
    if (!files.run({"--clean", option + same}) || fs::exists(files.seam))
      return Failed("a launch option that repeats a set cleanup mark stopped the cleanup: " + same);
  }
  // A cleanup that only drops a redundant saved reference publishes that first. Without an owner a
  // set mark does not stop it, on a pending solve or a finished calibration; under the guard the
  // mark says the cleanup was applied, and the game stays as it was. A pending view edit has its
  // mark set, and its cleanup cancels it with or without the guard.
  const std::string same_time = "--stitch-frame-time=00:00:00";
  auto applied_redundant = YAML::Clone(applied);
  applied_redundant["stitching"]["stitch_frame_time"] = "00:00:00";
  auto finished_redundant = YAML::Clone(applied_redundant);
  finished_redundant["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  finished_redundant["hstream_ui"]["stitching_calibration"].remove("stale_from");
  for (const auto& [what, state] :
       {std::pair{"a pending solve", applied_redundant}, std::pair{"a finished calibration", finished_redundant}}) {
    for (const std::string scope : {"--clean", "--clean-from-control-points"}) {
      files.Write(state);
      if (!files.run({scope, same_time}) || fs::exists(files.seam) || files.Load()["stitching"]["stitch_frame_time"])
        return Failed(
            scope + " without an owner that drops a redundant reference was stopped by the set cleanup mark of " +
            what + ", or kept the reference");
    }
  }
  files.Write(applied_redundant);
  if (files.run({"--clean", guard, same_time}) || !files.Kept(applied_redundant))
    return Failed("a guarded cleanup that drops a redundant reference repeated a cleanup its solve records as applied");
  auto viewed_redundant = YAML::Clone(viewed);
  viewed_redundant["stitching"]["stitch_frame_time"] = "00:00:00";
  for (const auto& flags :
       std::vector<std::vector<std::string>>{{"--clean", guard, same_time}, {"--clean", same_time}}) {
    files.Write(viewed_redundant);
    if (!files.run(flags) || fs::exists(files.seam))
      return Failed("a cleanup that drops a redundant reference was stopped by a pending view edit's cleanup mark");
    const auto after = files.Load();
    if (after["hstream_ui"]["stitching_calibration"]["reframe"] || after["stitching"]["stitch_frame_time"])
      return Failed("a cleanup that drops a redundant reference kept a pending view edit or the reference");
  }
  // A pending stamp that names no solve has none to resume, so launch sampling is not held to it.
  auto unnamed = PendingSolve();
  unnamed["hstream_ui"]["stitching_calibration"].remove("invalidation_id");
  files.Write(unnamed);
  if (!files.run({"--clean", option + "control_points=751"}) || fs::exists(files.seam))
    return Failed("launch sampling was held to a pending stamp that names no solve");
  return true;
}

// A worker variable that is set and empty is no setting: a guarded cleanup goes on, and the
// stamp of a solve that a reference edit starts takes the inherited sampling.
inline bool CheckEmptyWorkerVariables(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  setenv("HM_MAX_CONTROL_POINTS", "", 1);
  setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "", 1);
  files.Write(PendingSolve());
  const bool plain = files.run({"--clean", "--clean-expected-invalidation-id=solve"}) && !fs::exists(files.seam);
  std::ofstream(files.defaults) << "stitching: {calibration_frame_count: 8, control_point_limit: 640}\n";
  files.Write(YAML::Load("{}"));
  const bool edited = files.run({"--clean", "--stitch-frame-time=00:00:02"}) && !fs::exists(files.seam);
  const YAML::Node stamp = edited ? files.Load()["hstream_ui"]["stitching_calibration"] : YAML::Node();
  fs::remove(files.defaults);
  unsetenv("HM_MAX_CONTROL_POINTS");
  unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  if (!plain)
    return Failed("an empty worker variable stopped a guarded cleanup");
  if (!edited || stamp["frame_count"].as<int>(0) != 8 || stamp["control_points"].as<int>(0) != 640)
    return Failed("an empty worker variable displaced the inherited sampling of a new solve");
  return true;
}

// The worker's guard variable beside the command line's guard: an empty one is no guard, one
// that names the same generation agrees, and one that names another stops the cleanup. Without a
// guard on the command line the variable binds nothing.
inline bool CheckWorkerGuard(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string guard = "--clean-expected-invalidation-id=solve";
  const char* const variable = "HSTREAM_CALIBRATION_INVALIDATION_ID";
  for (const char* value : {"", "solve"}) {
    setenv(variable, value, 1);
    files.Write(PendingSolve());
    const bool cleaned = files.run({"--clean", guard}) && !fs::exists(files.seam);
    unsetenv(variable);
    if (!cleaned)
      return Failed(std::string("a guarded cleanup was stopped by the worker's guard variable \"") + value + "\"");
  }
  setenv(variable, "other", 1);
  files.Write(PendingSolve());
  const bool refused = !files.run({"--clean", guard}) && files.Kept(PendingSolve());
  unsetenv(variable);
  if (!refused)
    return Failed("a worker's guard variable that names another generation did not stop the guarded cleanup");
  setenv(variable, "other", 1);
  files.Write(PendingSolve());
  const bool unguarded = files.run({"--clean"}) && !fs::exists(files.seam);
  unsetenv(variable);
  if (!unguarded)
    return Failed("a worker's guard variable stopped a cleanup that names no guard");
  return true;
}

// A reserved capture fixes its reference. Under the capture's guard an edit to another time stops
// with the game as it was; the capture's own time edits nothing, and the cleanup goes through.
inline bool CheckReservedReferenceEdit(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string guard = "--clean-expected-invalidation-id=solve";
  auto reserved = PendingSolve();
  auto claim = reserved["hstream_ui"]["stitching_calibration"]["backend_generation"];
  claim["invalidation_id"] = "solve";
  claim["stitch_frame_time"] = "00:00:05";
  for (const std::string scope : {"--clean", "--clean-from-control-points"}) {
    files.Write(reserved);
    if (files.run({scope, guard, "--stitch-frame-time=00:00:02"}) || !files.Kept(reserved))
      return Failed(scope + " under its guard moved a reserved capture's reference, or its refusal changed the game");
  }
  files.Write(reserved);
  if (!files.run({"--clean", guard, "--stitch-frame-time=00:00:05"}) || fs::exists(files.seam) ||
      files.Load()["stitching"]["stitch_frame_time"])
    return Failed("a guarded cleanup at a reserved capture's own reference was refused, or saved a reference");
  // A reference option is held to the capture's reference too, and not to the one the game
  // inherits, which this game does not save.
  const std::string option = "--options=stitching.stitch_frame_time=";
  files.Write(reserved);
  if (files.run({"--clean", guard, option + "00:00:00"}) || !files.Kept(reserved))
    return Failed("a reference option that is the inherited one and not the reserved capture's was admitted");
  files.Write(reserved);
  if (!files.run({"--clean", guard, option + "00:00:05"}) || fs::exists(files.seam))
    return Failed("a reference option that is the reserved capture's own stopped its guarded cleanup");
  return true;
}

// A guard names a pending generation. On a finished calibration it stops a cleanup that edits
// no reference, and one whose reference changes nothing, with the game as it was. A reference
// edit under it goes through and starts a new generation.
inline bool CheckGuardOnFinishedCalibration(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string guard = "--clean-expected-invalidation-id=solve";
  auto finished = PendingSolve();
  finished["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  finished["hstream_ui"]["stitching_calibration"].remove("stale_from");
  auto redundant = YAML::Clone(finished);
  redundant["stitching"]["stitch_frame_time"] = "00:00:00";
  for (const auto& [what, state] :
       {std::pair{"a finished calibration", finished},
        std::pair{"a finished calibration that saves the reference it inherits", redundant}}) {
    for (const auto& flags : std::vector<std::vector<std::string>>{
             {"--clean", guard},
             {"--clean-from-control-points", guard},
             {"--clean", guard, "--stitch-frame-time=00:00:00"}}) {
      files.Write(state);
      if (files.run(flags) || !files.Kept(state))
        return Failed(
            flags.front() + " under a guard was admitted on " + what + ", or its refusal changed the game" +
            (flags.size() == 3 ? ": at a reference that changes nothing" : ""));
    }
  }
  files.Write(finished);
  if (!files.run({"--clean", guard, "--stitch-frame-time=00:00:02"}) || fs::exists(files.seam))
    return Failed("a reference edit of a finished calibration under its guard was refused");
  const auto stamp = files.Load()["hstream_ui"]["stitching_calibration"];
  if (stamp["status"].as<std::string>("") != "pending" || stamp["invalidation_id"].as<std::string>("solve") == "solve")
    return Failed("a reference edit of a finished calibration under its guard started no new generation");
  return true;
}

// A reference that no parser takes stops a reference edit with the game as it was: the one the
// game saves, and the one it inherits from the user's Defaults.
inline bool CheckUnreadableReference(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string guard = "--clean-expected-invalidation-id=solve";
  const std::string edit = "--stitch-frame-time=00:00:02";
  auto finished = PendingSolve();
  finished["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  for (const auto& [what, state] :
       {std::pair{"a pending solve", PendingSolve()}, std::pair{"a finished calibration", finished}}) {
    auto saved = YAML::Clone(state);
    saved["stitching"]["stitch_frame_time"] = "soon";
    for (const auto& flags : std::vector<std::vector<std::string>>{
             {"--clean", edit}, {"--clean-from-control-points", edit}, {"--clean", guard, edit}}) {
      files.Write(saved);
      if (files.run(flags) || !files.Kept(saved))
        return Failed(
            flags.front() + " edited the reference of " + what + " whose saved reference no parser takes" +
            (flags.size() == 3 ? ", under its guard" : ""));
    }
    std::ofstream(files.defaults) << "stitching: {stitch_frame_time: soon}\n";
    files.Write(state);
    const bool inherited = !files.run({"--clean", edit}) && files.Kept(state);
    fs::remove(files.defaults);
    if (!inherited)
      return Failed(std::string("--clean edited the reference of ") + what + " that inherits one no parser takes");
  }
  return true;
}

// A reference edit is published before an artifact goes. When that publication is interrupted
// the cleanup fails with the artifacts and the settings as they were, and the same command line
// goes through afterwards.
inline bool CheckInterruptedEdit(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string guard = "--clean-expected-invalidation-id=solve";
  const std::string edit = "--stitch-frame-time=-00:00:01.500";
  auto finished = PendingSolve();
  finished["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  for (const std::string scope : {"--clean", "--clean-from-control-points"}) {
    files.Write(finished);
    setenv("HSTREAM_GAME_CONFIG_TEST_INTERRUPT_BEFORE_RENAME", "1", 1);
    const bool interrupted = !files.run({scope, guard, edit}) && files.Kept(finished);
    unsetenv("HSTREAM_GAME_CONFIG_TEST_INTERRUPT_BEFORE_RENAME");
    if (!interrupted)
      return Failed(scope + " removed an artifact or changed the settings when its reference edit was not published");
    if (!files.run({scope, guard, edit}) || fs::exists(files.seam) ||
        files.Load()["stitching"]["stitch_frame_time"].as<std::string>("") != "-00:00:01.500")
      return Failed(scope + " did not publish its reference edit and clean after an interrupted attempt");
  }
  return true;
}

// A stitched output that a live process still holds an authorization for stops every cleanup with
// the game as it was: in either scope, under a guard or without one, with a reference edit, with
// one that changes nothing, with none, and where the cleanup would cancel a view edit. The same
// record whose owner is gone holds nothing back, and the cleanup retires it in what it publishes.
inline bool CheckLiveAuthorization(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string guard = "--clean-expected-invalidation-id=solve";
  const auto owner = st::current_live_stitched_output_owner_process();
  if (!owner.ok())
    return Failed("this process could not be named as the owner of a stitched output");
  const auto held = [](YAML::Node saved, const std::string& process) {
    saved["rink"]["stitched_output_pending_generation"] = "reserved-output";
    saved["rink"]["stitched_output_pending_authorization_id"] = "authorization";
    saved["rink"]["stitched_output_pending_owner_process"] = process;
    return saved;
  };
  auto finished = PendingSolve();
  finished["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  finished["hstream_ui"]["stitching_calibration"].remove("stale_from");
  auto viewed = PendingSolve();
  viewed["hstream_ui"]["stitching_calibration"]["stale_from"] = "canvas";
  viewed["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
  viewed["hstream_ui"]["stitching_calibration"]["reframe"]["desired_owner"] = "solve";
  for (const auto& [what, state] :
       {std::pair{"a pending solve", PendingSolve()},
        std::pair{"a finished calibration", finished},
        std::pair{"a pending view edit", viewed}}) {
    const auto live = held(YAML::Clone(state), *owner);
    for (const auto& flags : std::vector<std::vector<std::string>>{
             {"--clean"},
             {"--clean", guard},
             {"--clean-from-control-points"},
             {"--clean-from-control-points", guard},
             {"--clean", "--stitch-frame-time=00:00:00"},
             {"--clean", "--stitch-frame-time=00:00:02"}}) {
      files.Write(live);
      if (files.run(flags) || !files.Kept(live)) {
        std::string line;
        for (const auto& flag : flags)
          line += " " + flag;
        return Failed(
            std::string("a cleanup went on, or changed the game, under a live stitched-output authorization on ") +
            what + ":" + line);
      }
    }
  }
  const auto abandoned = held(PendingSolve(), "999999999:1");
  for (const auto& flags : std::vector<std::vector<std::string>>{{"--clean"}, {"--clean-from-control-points", guard}}) {
    files.Write(abandoned);
    if (!files.run(flags) || fs::exists(files.seam))
      return Failed("a stitched-output authorization whose owner is gone held back " + flags.front());
    const auto rink = files.Load()["rink"];
    if (rink &&
        (rink["stitched_output_pending_generation"] || rink["stitched_output_pending_authorization_id"] ||
         rink["stitched_output_pending_owner_process"]))
      return Failed(flags.front() + " left an abandoned stitched-output record in the configuration it published");
  }
  return true;
}

// A worker variable or a recorded value that is no count stops a cleanup with the game as it
// was, wherever the cleanup compares it with a pending solve or would stamp a new solve with it.
// A cleanup that does neither is not held to a worker variable. A frame count is 1 to 64, and
// digits that are too many for a number are no count either.
inline bool CheckMalformedSampling(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string guard = "--clean-expected-invalidation-id=solve";
  const std::string edit = "--stitch-frame-time=00:00:02";
  const auto pending = PendingSolve();
  auto finished = PendingSolve();
  finished["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  finished["hstream_ui"]["stitching_calibration"].remove("stale_from");
  const auto empty = YAML::Load("{}");
  const auto refused = [&](const YAML::Node& saved, const std::vector<std::string>& flags) {
    files.Write(saved);
    return !files.run(flags) && files.Kept(saved);
  };
  for (const auto& [name, value] : std::vector<std::pair<const char*, const char*>>{
           {"HM_MAX_CONTROL_POINTS", "many"},
           {"HM_MAX_CONTROL_POINTS", "0"},
           {"HM_MAX_CONTROL_POINTS", "+750"},
           {"HM_MAX_CONTROL_POINTS", "99999999999999999999999"},
           {"HM_STITCH_CALIBRATION_FRAME_COUNT", "few"},
           {"HM_STITCH_CALIBRATION_FRAME_COUNT", "0"},
           {"HM_STITCH_CALIBRATION_FRAME_COUNT", "+3"},
           {"HM_STITCH_CALIBRATION_FRAME_COUNT", "65"},
           {"HM_STITCH_CALIBRATION_FRAME_COUNT", "99999999999999999999999"}}) {
    setenv(name, value, 1);
    const bool compared = refused(pending, {"--clean"}) && refused(pending, {"--clean", guard}) &&
        refused(pending, {"--clean-from-control-points"}) && refused(pending, {"--clean", guard, edit});
    const bool stamped = refused(finished, {"--clean", edit}) && refused(empty, {"--clean", edit});
    files.Write(finished);
    const bool passed_by = files.run({"--clean"}) && !fs::exists(files.seam);
    unsetenv(name);
    const std::string setting = std::string(name) + "=" + value;
    if (!compared)
      return Failed(setting + " did not stop the cleanup of a pending solve with the game as it was");
    if (!stamped)
      return Failed(setting + " did not stop a reference edit that starts a solve with the game as it was");
    if (!passed_by)
      return Failed(setting + " stopped the cleanup of a finished calibration, which reads no worker variable");
  }
  // A worker value that is a count, and not the one the new solve's stamp takes from the finished
  // calibration, stops the reference edit that starts the solve: in either scope and under the
  // guard. The calibration's own values in the worker stop nothing.
  for (const auto& [name, other, same] :
       {std::tuple{"HM_MAX_CONTROL_POINTS", "640", "750"}, std::tuple{"HM_STITCH_CALIBRATION_FRAME_COUNT", "5", "3"}}) {
    setenv(name, other, 1);
    const bool held = refused(finished, {"--clean", edit}) &&
        refused(finished, {"--clean-from-control-points", edit}) && refused(finished, {"--clean", guard, edit});
    setenv(name, same, 1);
    files.Write(finished);
    const bool agreed = files.run({"--clean", edit}) && !fs::exists(files.seam);
    const YAML::Node stamp = agreed ? files.Load()["hstream_ui"]["stitching_calibration"] : YAML::Node();
    unsetenv(name);
    if (!held)
      return Failed(
          std::string(name) + "=" + other +
          " did not stop a reference edit of a finished calibration that records another value");
    if (!agreed || stamp["control_points"].as<int>(0) != 750 || stamp["frame_count"].as<int>(0) != 3)
      return Failed(
          std::string(name) + "=" + same +
          " stopped a reference edit of a finished calibration that records that value, or changed its sampling");
  }
  setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "64", 1);
  files.Write(empty);
  const bool most = files.run({"--clean", edit}) && !fs::exists(files.seam);
  const int most_frames = most ? files.Load()["hstream_ui"]["stitching_calibration"]["frame_count"].as<int>(0) : 0;
  unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  if (most_frames != 64)
    return Failed("a worker's frame count of 64 was refused or was not the new solve's");
  // The smallest counts a worker can name, one frame and one control point: a new solve takes
  // them, and a pending solve that records them is cleaned.
  setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "1", 1);
  setenv("HM_MAX_CONTROL_POINTS", "1", 1);
  files.Write(empty);
  const bool least = files.run({"--clean", edit}) && !fs::exists(files.seam);
  const YAML::Node least_stamp = least ? files.Load()["hstream_ui"]["stitching_calibration"] : YAML::Node();
  auto smallest = PendingSolve();
  smallest["hstream_ui"]["stitching_calibration"]["control_points"] = 1;
  smallest["hstream_ui"]["stitching_calibration"]["frame_count"] = 1;
  files.Write(smallest);
  const bool least_compared = files.run({"--clean", guard}) && !fs::exists(files.seam);
  unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  unsetenv("HM_MAX_CONTROL_POINTS");
  if (!least || least_stamp["frame_count"].as<int>(0) != 1 || least_stamp["control_points"].as<int>(0) != 1)
    return Failed("a worker's one frame and one control point were refused or were not the new solve's");
  if (!least_compared)
    return Failed("one frame and one control point, in the worker and in the pending solve, stopped the cleanup");
  // The same for what a pending stamp records, with and without an owner.
  struct Recorded {
    const char* key;
    int value;
    bool valid;
  };
  for (const auto& [key, value, valid] :
       {Recorded{"frame_count", 64, true},
        Recorded{"frame_count", 65, false},
        Recorded{"frame_count", 0, false},
        Recorded{"control_points", 0, false}}) {
    auto recorded = PendingSolve();
    recorded["hstream_ui"]["stitching_calibration"][key] = value;
    for (const auto& flags : std::vector<std::vector<std::string>>{{"--clean"}, {"--clean", guard}}) {
      files.Write(recorded);
      const bool cleaned = files.run(flags);
      if (cleaned != valid || (valid ? fs::exists(files.seam) : !files.Kept(recorded)))
        return Failed(
            std::string("a pending stamp with ") + key + ": " + std::to_string(value) +
            (valid ? " was not cleaned" : " was cleaned, or its refusal changed the game"));
    }
  }
  // A recorded value that is text, has a sign, or is a list, is no count either.
  for (const auto& [key, value] : std::vector<std::pair<const char*, const char*>>{
           {"control_points", "many"},
           {"control_points", "-750"},
           {"control_points", "[750]"},
           {"frame_count", "few"},
           {"frame_count", "-3"},
           {"frame_count", "[3]"}}) {
    auto recorded = PendingSolve();
    recorded["hstream_ui"]["stitching_calibration"][key] = YAML::Load(value);
    if (!refused(recorded, {"--clean"}) || !refused(recorded, {"--clean", guard}) ||
        !refused(recorded, {"--clean-from-control-points"}))
      return Failed(
          std::string("a pending stamp with ") + key + ": " + value + " was cleaned, or its refusal changed the game");
  }
  // What a finished calibration records is read only where a reference edit takes it for the new
  // solve.
  for (const auto& [key, value] : std::vector<std::pair<const char*, const char*>>{
           {"control_points", "0"},
           {"frame_count", "0"},
           {"frame_count", "65"},
           {"control_points", "many"},
           {"control_points", "-750"},
           {"control_points", "[750]"},
           {"frame_count", "few"},
           {"frame_count", "-3"},
           {"frame_count", "[3]"}}) {
    auto recorded = YAML::Clone(finished);
    recorded["hstream_ui"]["stitching_calibration"][key] = YAML::Load(value);
    const std::string what = std::string(key) + " of " + value;
    if (!refused(recorded, {"--clean", edit}))
      return Failed("a reference edit took a finished calibration's " + what + " for its solve");
    files.Write(recorded);
    if (!files.run({"--clean"}) || fs::exists(files.seam))
      return Failed("a finished calibration's " + what + " stopped a cleanup that does not read it");
  }
  // A stamp and the game's canonical key have to name the same frame count.
  auto canonical = PendingSolve();
  canonical["stitching"]["calibration_frame_count"] = 5;
  if (!refused(canonical, {"--clean"}) || !refused(canonical, {"--clean", guard}) ||
      !refused(canonical, {"--clean-from-control-points"}))
    return Failed("a pending stamp that contradicts the game's canonical frame count was cleaned or changed");
  canonical["stitching"]["calibration_frame_count"] = 3;
  files.Write(canonical);
  if (!files.run({"--clean"}) || fs::exists(files.seam))
    return Failed("a pending stamp that repeats the game's canonical frame count was not cleaned");
  return true;
}

// The reference a game inherits can be the user's, from the Defaults. An edit to that reference
// saves none, and an edit away from it saves one, even when that one is the baseline's.
inline bool CheckInheritedReference(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  auto finished = PendingSolve();
  finished["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  auto saved_reference = YAML::Clone(finished);
  saved_reference["stitching"]["stitch_frame_time"] = "00:00:03";
  std::ofstream(files.defaults) << "stitching: {stitch_frame_time: '00:00:07'}\n";
  files.Write(saved_reference);
  const bool to_inherited = files.run({"--clean", "--stitch-frame-time=00:00:07"}) && !fs::exists(files.seam) &&
      !files.Load()["stitching"]["stitch_frame_time"];
  files.Write(finished);
  const bool from_inherited = files.run({"--clean", "--stitch-frame-time=00:00:00"}) && !fs::exists(files.seam) &&
      files.Load()["stitching"]["stitch_frame_time"].as<std::string>("") == "00:00:00";
  fs::remove(files.defaults);
  if (!to_inherited)
    return Failed("an edit to the reference the user's Defaults give did not clean or saved a reference");
  if (!from_inherited)
    return Failed("an edit away from the reference the user's Defaults give did not clean and save its own");
  // The same for the reference in the baseline file, which is not one the cleaner carries: with
  // 00:00:07 there and no Defaults, an edit to that time saves none.
  std::string bundled;
  {
    std::ifstream input(files.baseline);
    bundled.assign(std::istreambuf_iterator<char>(input), {});
  }
  const std::string start = "\n  stitch_frame_time: \"00:00:00\"\n";
  const auto at = bundled.find(start);
  if (at == std::string::npos || bundled.find(start, at + 1) != std::string::npos)
    return Failed("the test's baseline does not name the reference 00:00:00, once");
  std::string later = bundled;
  later.replace(at, start.size(), "\n  stitch_frame_time: \"00:00:07\"\n");
  std::ofstream(files.baseline) << later;
  files.Write(saved_reference);
  const bool to_baseline = files.run({"--clean", "--stitch-frame-time=00:00:07"}) && !fs::exists(files.seam) &&
      !files.Load()["stitching"]["stitch_frame_time"];
  std::ofstream(files.baseline) << bundled;
  if (!to_baseline)
    return Failed("an edit to the reference the baseline file gives did not clean or saved a reference");
  // A reference the launch names in --options is no edit. It is held to the one a pending solve
  // will resume. A finished calibration resumes nothing, nor does a pending stamp that names no
  // solve, so there the option is not compared.
  const std::string other = "--options=stitching.stitch_frame_time=00:00:09";
  files.Write(PendingSolve());
  if (files.run({"--clean", other}) || !files.Kept(PendingSolve()))
    return Failed("a reference option that differs from the one a pending solve resumes was admitted");
  files.Write(finished);
  if (!files.run({"--clean", other}) || fs::exists(files.seam))
    return Failed("a reference option stopped the cleanup of a finished calibration");
  auto unnamed = PendingSolve();
  unnamed["hstream_ui"]["stitching_calibration"].remove("invalidation_id");
  files.Write(unnamed);
  if (!files.run({"--clean", other}) || fs::exists(files.seam))
    return Failed("a reference option stopped the cleanup of a pending stamp that names no solve");
  return true;
}

// A pending stamp that names no frame count has the baseline's, and that is the count in the
// baseline file, not one the cleaner carries. With six frames there a guarded cleanup resumes a
// capture of six: it goes on by itself, and a launch that brings four names another count.
inline bool CheckBaselineFrameCount(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string guard = "--clean-expected-invalidation-id=solve";
  std::string bundled;
  {
    std::ifstream input(files.baseline);
    bundled.assign(std::istreambuf_iterator<char>(input), {});
  }
  const std::string four = "\n  calibration_frame_count: 4\n";
  const auto at = bundled.find(four);
  if (at == std::string::npos || bundled.find(four, at + 1) != std::string::npos)
    return Failed("the test's baseline does not name four calibration frames, once");
  std::string six = bundled;
  six.replace(at, four.size(), "\n  calibration_frame_count: 6\n");
  auto no_count = PendingSolve();
  no_count["hstream_ui"]["stitching_calibration"].remove("frame_count");
  std::ofstream(files.baseline) << six;
  files.Write(no_count);
  const bool resumed = files.run({"--clean", guard}) && !fs::exists(files.seam);
  files.Write(no_count);
  const bool refused =
      !files.run({"--clean", guard, "--options=stitching.calibration_frame_count=4"}) && files.Kept(no_count);
  std::ofstream(files.baseline) << bundled;
  if (!resumed)
    return Failed("a guarded cleanup of a stamp without a frame count did not take the baseline file's count");
  if (!refused)
    return Failed("a guarded cleanup admitted four frames for a stamp that has the baseline file's six");
  return true;
}

// GLib takes a value on a flag, so --clean=1 names a cleanup as --clean does, with its scope and
// its guard.
inline bool CheckFlagValues(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const auto saved = PendingSolve();
  files.Write(saved);
  if (!files.run({"--clean=1"}) || fs::exists(files.seam) || fs::exists(files.left))
    return Failed("--clean=1 did not clean");
  files.Write(saved);
  if (!files.run({"--clean-from-control-points=1"}) || fs::exists(files.seam) || !fs::exists(files.left))
    return Failed("--clean-from-control-points=1 did not clean from the control points on");
  for (const std::string mode : {"--clean=1", "--clean-from-control-points=1"}) {
    files.Write(saved);
    if (files.run({mode, "--clean-expected-invalidation-id=stale"}) || !files.Kept(saved))
      return Failed(mode + " ignored a stale guard");
  }
  return true;
}

// What the ROCm CLI test alone asked of a cleaner until both tests ran it: a launch option that
// contradicts the stamp, a reserved capture's playback start and reference, a reference edit of
// a solve that was interrupted, of a finished calibration and of a finished capture, an abandoned
// and a live stitched output, the worker's guard beside a view edit, and a promoted frame
// selection with its reference and its replacement.
inline bool CheckReferenceCleanups(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const auto& seam = files.seam;
  const auto& left = files.left;
  const auto& path = files.config;
  const auto& defaults = files.defaults;
  const auto& run = files.run;
  const auto write = [&](const YAML::Node& saved) { files.Write(saved); };
  const auto load = [&] { return files.Load(); };
  const auto unchanged = [&](const YAML::Node& saved) { return files.Text() == CleanGame::Document(saved); };
  const std::string guard = "--clean-expected-invalidation-id=solve";
  YAML::Node saved = PendingSolve();
  const bool passed = Sequence([&] {
    const std::string changed_time = "--stitch-frame-time=-00:00:01.500";
    const std::string stamp_option = "--options=hstream_ui.stitching_calibration.";
    for (const char* contradiction : {"status=complete", "invalidation_id=other", "artifacts_invalidated=true"}) {
      write(saved);
      Require(
          !run({"--clean", guard, stamp_option + contradiction}) && fs::exists(seam) && fs::exists(left) &&
              unchanged(saved),
          std::string("An explicit cleanup override contradicted the pending game: ") + contradiction);
    }
    write(saved);
    Require(
        run({"--clean", guard, stamp_option + "artifacts_invalidated=0"}) && !fs::exists(seam),
        "An equivalent explicit cleanup mark blocked the pending generation");
    auto precleaned = YAML::Clone(saved);
    precleaned["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
    write(precleaned);
    Require(
        !run({"--clean", guard}) && fs::exists(seam) && unchanged(precleaned),
        "Repeated guarded cleanup deleted an artifact produced after invalidation");

    auto reserved = YAML::Clone(saved);
    auto reservation = reserved["hstream_ui"]["stitching_calibration"];
    reservation["control_points"] = 750;
    reservation["frame_count"] = 4;
    auto claim = reservation["backend_generation"];
    claim["invalidation_id"] = "solve";
    claim["stitch_frame_time"] = "00:00:07";
    const auto overlay = game.parent_path().parent_path() / "runtime-settings.yaml";
    auto clock = YAML::Clone(reserved);
    auto clock_claim = clock["hstream_ui"]["stitching_calibration"]["backend_generation"];
    clock_claim["stitch_frame_time"] = "00:00:00";
    clock_claim["playback_start_ns"] = 8000000000ULL;
    std::ofstream(overlay) << "playback: {start_seconds: 15}\n";
    const std::string start_overlay = "--settings-overlay=" + overlay.string();
    const std::string wrong_start = "--start-time=15";
    const std::string start_option = "--options=playback.start_seconds=15";
    for (const auto& reference : {"00:00:00", "-00:00:01"}) {
      clock_claim["stitch_frame_time"] = reference;
      write(clock);
      const auto before = YAML::Dump(clock) + "\n# Preserve the capture and its artifacts\n";
      std::ofstream(path) << before;
      for (const auto& flags : std::vector<std::vector<std::string>>{
               {"--clean", guard, wrong_start},
               {"--clean", guard, start_option},
               {"--clean", start_overlay},
               {"--clean-from-control-points", wrong_start}}) {
        Require(
            !run(flags) && fs::exists(seam) && fs::exists(left), "A conflicting playback start deleted capture inputs");
        std::ifstream input(path);
        Require(
            std::string(std::istreambuf_iterator<char>(input), {}) == before,
            "Refused playback start changed the capture");
      }
      Require(
          run({"--clean", guard, start_option, "--start-time=00:00:08.000"}) && !fs::exists(seam),
          "Dedicated playback start did not take precedence over its options setting");
    }
    write(clock);
    Require(
        run({"--clean", guard, "--options=playback.start_seconds=8.0"}) && !fs::exists(seam),
        "Equivalent playback start did not resume the reserved capture");
    write(clock);
    std::ofstream(defaults) << "playback: {start_seconds: 15}\n";
    Require(run({"--clean", guard}) && !fs::exists(seam), "Inherited playback start displaced the capture clock");
    fs::remove(defaults);
    write(clock);
    Require(
        run({"--clean", "--stitch-frame-time=00:00:09", wrong_start}) && !fs::exists(seam),
        "A successor capture could not select a new playback start");
    clock["hstream_ui"]["stitching_calibration"]["frame_count"] = 1;
    write(clock);
    Require(
        run({"--clean", guard, wrong_start}) && !fs::exists(seam), "A single end-relative frame used playback start");
    clock["hstream_ui"]["stitching_calibration"]["frame_count"] = 4;
    clock_claim["stitch_frame_time"] = "00:00:07";
    write(clock);
    Require(run({"--clean", guard, start_option}) && !fs::exists(seam), "Forward reference used playback start");
    clock_claim["stitch_frame_time"] = "00:00:00";
    clock_claim.remove("playback_start_ns");
    write(clock);
    Require(
        run({"--clean", guard, wrong_start}) && !fs::exists(seam), "Cleanup required a legacy capture to bind a start");
    // A pending solve may have no backend reservation yet. Its original reference still controls cleanup.
    std::ofstream(defaults) << "stitching: {stitch_frame_time: '00:00:06'}\n";
    for (bool private_time : {false, true}) {
      auto unbound = YAML::Clone(saved);
      if (private_time)
        unbound["stitching"]["stitch_frame_time"] = "00:00:02";
      const std::string equivalent = private_time ? "00:00:02.000" : "00:00:06.000";
      for (bool use_overlay : {false, true}) {
        const auto option = [&](const std::string& time) {
          if (!use_overlay)
            return "--options=stitching.stitch_frame_time=" + time;
          std::ofstream(overlay) << "stitching: {stitch_frame_time: '" << time << "'}\n";
          return "--settings-overlay=" + overlay.string();
        };
        write(unbound);
        const auto before = YAML::Dump(unbound) + "\n# Preserve the pending capture on refusal\n";
        std::ofstream(path) << before;
        Require(
            !run({"--clean", guard, option("00:00:08")}) && fs::exists(seam) && fs::exists(left),
            "Cleanup admitted a different launch reference before capture reservation");
        std::ifstream after(path);
        Require(
            std::string(std::istreambuf_iterator<char>(after), {}) == before,
            "Refusing an unreserved reference override changed the private document");
        Require(
            run({"--clean", guard, option(equivalent)}) && !fs::exists(seam),
            "Cleanup refused the pending capture's equivalent private or inherited reference");
        auto saved_time = load()["stitching"]["stitch_frame_time"];
        Require(
            private_time ? saved_time.as<std::string>() == "00:00:02" : !saved_time,
            "An equivalent launch reference changed the pending capture's saved preference");
      }
    }
    fs::remove(defaults);
    std::ofstream(overlay) << "stitching: {stitch_frame_time: '00:00:08'}\n";
    for (const std::string& option :
         {std::string("--options=stitching.stitch_frame_time=00:00:08"), "--settings-overlay=" + overlay.string()}) {
      write(reserved);
      Require(
          !run({"--clean", guard, option}) && fs::exists(seam) && unchanged(reserved),
          "A launch setting conflicted with the reserved reference but cleanup deleted its artifacts");
    }
    auto inconsistent = YAML::Clone(reserved);
    inconsistent["stitching"]["stitch_frame_time"] = "00:00:08";
    write(inconsistent);
    Require(
        !run({"--clean", guard}) && fs::exists(seam) && unchanged(inconsistent),
        "Cleanup admitted a private preference that disagreed with its reserved reference");
    write(reserved);
    Require(
        run({"--clean", guard}) && !fs::exists(seam) && !load()["stitching"]["stitch_frame_time"],
        "An inherited default displaced the compact game's reserved reference");
    write(reserved);
    Require(
        run(
            {"--clean",
             guard,
             "--settings-overlay=" + overlay.string(),
             "--options=stitching.stitch_frame_time=00:00:07.000"}) &&
            !fs::exists(seam) && !load()["stitching"]["stitch_frame_time"],
        "Cleanup rejected an equivalent reference supplied above the settings overlay");

    auto abandoned = YAML::Clone(precleaned);
    abandoned["rink"]["stitched_output_pending_generation"] = "old-interrupted-output";
    abandoned["stitching"]["stitch_frame_time"] = "00:00:02";
    auto previous = abandoned["hstream_ui"]["stitching_calibration"];
    previous["backend_generation"]["invalidation_id"] = "solve";
    previous["backend_generation"]["stitch_frame_time"] = "00:00:02";
    previous["stale_from"] = "features";
    previous["control_points"] = 734;
    previous["frame_count"] = 3;
    write(abandoned);
    Require(
        !run({"--clean", guard, changed_time}) && fs::exists(seam) && unchanged(abandoned),
        "A guarded command moved a reserved calibration reference");
    Require(
        run({"--clean", changed_time}) && !fs::exists(seam) && !fs::exists(left),
        "Deliberate reference change failed to restart after the interrupted solve");
    const auto restarted = load();
    const auto stamp = restarted["hstream_ui"]["stitching_calibration"];
    Require(
        restarted["stitching"]["stitch_frame_time"].as<std::string>() == "-00:00:01.500" &&
            !restarted["rink"]["stitched_output_pending_generation"] &&
            !stamp["invalidation_id"].as<std::string>().empty() &&
            stamp["invalidation_id"].as<std::string>() != "solve" && stamp["status"].as<std::string>() == "pending" &&
            stamp["rink_mask_status"].as<std::string>() == "pending" &&
            stamp["stale_from"].as<std::string>() == "input" && stamp["frame_count"].as<int>() == 3 &&
            stamp["control_points"].as<int>() == 734,
        "Restart lost its signed reference, sampling controls or new owner");
    write(restarted);
    std::ofstream(seam) << "new generation";
    Require(
        !run({"--clean", guard, changed_time}) && fs::exists(seam) && unchanged(restarted),
        "Obsolete owner reentered the restarted calibration");

    auto active = YAML::Clone(saved);
    active["rink"]["stitched_output_pending_generation"] = "active-output";
    active["rink"]["stitched_output_pending_authorization_id"] = "live";
    active["rink"]["stitched_output_pending_owner_process"] = st::current_live_stitched_output_owner_process().value();
    write(active);
    Require(
        !run({"--clean", changed_time}) && fs::exists(seam) && unchanged(active),
        "A new reference superseded a live output authorization");

    auto legacy = YAML::Clone(saved);
    legacy["hstream_ui"]["stitching_calibration"]["status"] = "complete";
    write(legacy);
    setenv("HSTREAM_GAME_CONFIG_TEST_INTERRUPT_BEFORE_RENAME", "1", 1);
    const bool interrupted = run({"--clean-from-control-points", guard, changed_time});
    unsetenv("HSTREAM_GAME_CONFIG_TEST_INTERRUPT_BEFORE_RENAME");
    Require(
        !interrupted && fs::exists(seam) && unchanged(legacy),
        "An interrupted reference edit deleted artifacts or changed the private generation");
    Require(
        run({"--clean-from-control-points", guard, changed_time}) && !fs::exists(seam) && fs::exists(left) &&
            load()["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() != "solve" &&
            load()["stitching"]["stitch_frame_time"].as<std::string>() == "-00:00:01.500",
        "Editing a completed unreserved reference must start a new calibration generation");
    const auto successor = load();
    write(successor);
    std::ofstream(seam) << "new seam";
    Require(
        !run({"--clean", guard}) && fs::exists(seam) && unchanged(successor),
        "The previous generation must leave the new seam and the new generation's settings in place");
    Require(
        run({"--clean", "--stitch-frame-time=00:00:00.000"}) && !load()["stitching"]["stitch_frame_time"],
        "A reference equal to the baseline was left in game preferences");

    auto completed = YAML::Clone(legacy);
    completed["stitching"]["stitch_frame_time"] = "00:00:02";
    auto capture = completed["hstream_ui"]["stitching_calibration"]["backend_generation"];
    capture["invalidation_id"] = "solve";
    capture["stitch_frame_time"] = "00:00:02";
    write(completed);
    Require(run({"--clean", guard, changed_time}) && !fs::exists(seam), "Completed capture edit failed");
    const auto next = load();
    Require(
        next["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() != "solve" &&
            next["stitching"]["stitch_frame_time"].as<std::string>() == "-00:00:01.500",
        "Editing a completed capture reused its source generation");

    auto interrupted_output = YAML::Clone(completed);
    interrupted_output["rink"]["stitched_output_pending_generation"] = "interrupted";
    const auto verify_refusal = [&](const YAML::Node& fixture, const std::string& guard_flag) {
      write(fixture);
      std::ofstream(path, std::ios::app) << "# Preserve the private document on rejection\n";
      const auto bytes = [&] {
        std::ifstream in(path);
        return std::string(std::istreambuf_iterator<char>(in), {});
      };
      const auto before = bytes();
      return !run({"--clean", guard_flag, changed_time}) && fs::exists(seam) && fs::exists(left) && bytes() == before;
    };
    Require(
        verify_refusal(interrupted_output, "--clean-expected-invalidation-id=stale"),
        "Stale reference edit published legacy output recovery");
    auto live_output = YAML::Clone(interrupted_output);
    live_output["rink"]["stitched_output_pending_authorization_id"] = "live";
    live_output["rink"]["stitched_output_pending_owner_process"] =
        st::current_live_stitched_output_owner_process().value();
    Require(verify_refusal(live_output, guard), "Completed capture edit superseded a live output authorization");
    write(interrupted_output);
    Require(
        run({"--clean", guard, changed_time}) && !fs::exists(seam),
        "Guarded completed capture edit could not recover an interrupted legacy output");
    const auto recovered = load();
    Require(
        !recovered["rink"]["stitched_output_pending_generation"] &&
            recovered["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() != "solve" &&
            recovered["stitching"]["stitch_frame_time"].as<std::string>() == "-00:00:01.500",
        "Legacy output recovery lost the reference edit or its successor");

    auto edited = YAML::Clone(saved);
    auto calibration = edited["hstream_ui"]["stitching_calibration"];
    calibration["reframe"]["desired_owner"] = "solve";
    calibration["artifacts_invalidated"] = true;
    write(edited);
    setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", "other", 1);
    Require(
        !run({"--clean", guard}) && fs::exists(seam) && unchanged(edited),
        "Conflicting environment and CLI guards changed the saved view");
    unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
    saved["hstream_ui"]["stitching_calibration"]["frame_count"] = 1;
    saved["stitching"]["calibration_frame_selection"] = Selected(game);
    write(saved);
    Require(
        run({"--clean", "--clean-from-control-points", guard}) && !fs::exists(seam) && fs::exists(left) &&
            load()["stitching"]["calibration_frame_selection"],
        "Full clean discarded selected frame inputs");

    for (const bool wrapped : {false, true}) {
      auto retained = YAML::Clone(saved);
      retained["stitching"]["calibration_frame_selection"] = Selected(game, wrapped);
      const std::string original = wrapped ? "-00:00:01.000" : "00:00:05.000";
      write(retained);
      Require(
          run({"--clean", guard}) && !fs::exists(seam) && fs::exists(left) && !load()["stitching"]["stitch_frame_time"],
          "An inherited default displaced the promoted scan reference");
      for (const std::string option :
           {"--stitch-frame-time=", "--options=stitching.stitch_frame_time=", "--settings-overlay="}) {
        const auto flag = [&](const std::string& time) {
          if (option != "--settings-overlay=")
            return option + time;
          std::ofstream(overlay) << "stitching: {stitch_frame_time: '" << time << "'}\n";
          return option + overlay.string();
        };
        write(retained);
        Require(
            !run({"--clean", flag("00:00:00"), guard}) && fs::exists(seam) && fs::exists(left) && unchanged(retained),
            option + " displaced the frozen scan reference");
        Require(run({"--clean", flag(original), guard}), option + " rejected the equivalent scan reference");
        const auto after = load();
        Require(!fs::exists(seam) && fs::exists(left), "Equivalent scan reference cleaned its synchronized inputs");
        Require(!after["stitching"]["stitch_frame_time"], "Equivalent scan reference created a private preference");
        Require(
            st::player_frame_selection_fingerprint(after).value() ==
                st::player_frame_selection_fingerprint(retained).value(),
            "Equivalent scan reference changed the contents of the retained plan");
      }
    }
    auto counted = YAML::Clone(saved);
    counted["stitching"]["manual_control_points"] = "saved-edits";
    counted["hstream_ui"]["stitching_calibration"]["match_snapshot"] = "saved-match";
    write(counted);
    const std::string count = "--options=pipeline.hmstitcher.calibration-frame-count=2";
    setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "3", 1);
    Require(
        !run({"--clean", guard, changed_time, count}) && fs::exists(seam) && unchanged(counted),
        "A conflicting worker count replaced a promoted frame selection");
    setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "2", 1);
    Require(
        !run({"--clean", changed_time, count, "--clean-expected-invalidation-id=stale"}) && fs::exists(seam) &&
            unchanged(counted),
        "A stale count and reference edit released retained frames or matches");
    Require(
        run({"--clean", guard, changed_time, count}) && !fs::exists(left) && !fs::exists(seam),
        "Explicit count and reference changes did not release selected frames");
    unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
    const auto replaced = load();
    Require(
        !replaced["stitching"]["calibration_frame_selection"] && !replaced["stitching"]["manual_control_points"] &&
            !replaced["hstream_ui"]["stitching_calibration"]["match_snapshot"] &&
            replaced["stitching"]["calibration_frame_count"].as<int>() == 2 &&
            replaced["stitching"]["stitch_frame_time"].as<std::string>() == "-00:00:01.500" &&
            replaced["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() == "solve",
        "Count replacement split the retained edits, reference and invalidation owner");
    // The replacement writes its stamp and the game's count where they are read. A cleanup also
    // clears the scoreboard's polygon, under rink; no other key appears at the top of the game.
    std::set<std::string> known{"rink"}, found;
    for (const auto& entry : counted)
      known.insert(entry.first.as<std::string>());
    for (const auto& entry : replaced)
      found.insert(entry.first.as<std::string>());
    Require(
        std::includes(known.begin(), known.end(), found.begin(), found.end()),
        "Count replacement saved a key at the top of the game's settings that the game did not have");
  });
  // A sequence that ended early may have left these behind.
  for (const char* name :
       {"HSTREAM_CALIBRATION_INVALIDATION_ID",
        "HM_STITCH_CALIBRATION_FRAME_COUNT",
        "HSTREAM_GAME_CONFIG_TEST_INTERRUPT_BEFORE_RENAME"})
    unsetenv(name);
  fs::remove(defaults);
  return passed;
}

// The sampling a launch names for the solve its cleanup starts or resumes, as the NVIDIA CLI test
// alone asked it until both tests ran these: a count that is no number, the canonical keys as
// launch options, a finished calibration's successor, a guarded resume, and a capture that
// records its limit under the canonical key.
inline bool CheckLaunchSampling(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string time = "--stitch-frame-time=00:00:02";
  const std::vector<std::string> explicit_sampling{
      "--clean", time, "--options=stitching.calibration_frame_count=7,stitching.control_point_limit=600"};
  fs::remove(files.config);
  files.Artifacts();
  if (files.run({"--clean", time, "--options=pipeline.hmstitcher.calibration_frame_count=bad"}) ||
      !fs::exists(files.seam) || fs::exists(files.config) || !files.run(explicit_sampling) || fs::exists(files.seam))
    return Failed("fresh cleanup must validate explicit sampling before publication and deletion");
  const auto stamp = files.Load()["hstream_ui"]["stitching_calibration"];
  std::ofstream(files.seam) << "regenerated";
  if (stamp["frame_count"].as<int>(0) != 7 || stamp["control_points"].as<int>(0) != 600 ||
      !files.run(explicit_sampling) || fs::exists(files.seam))
    return Failed("repeating the same cleanup must agree with the newly persisted sampling");

  files.WriteText(
      "stitching: {calibration_frame_count: 3}\n"
      "hstream_ui: {stitching_calibration: {status: complete, invalidation_id: completed, "
      "frame_count: 3, control_points: 750}}\n");
  const std::vector<std::string> successor{
      "--clean",
      time,
      "--options=pipeline.hmstitcher.calibration-frame-count=1,stitching.calibration_frame_count=5,"
      "hstream_ui.stitching_calibration.control_points=600"};
  if (!files.run(successor) || fs::exists(files.seam))
    return Failed("a completed calibration could not accept new launch sampling");
  const auto next = files.Load()["hstream_ui"]["stitching_calibration"];
  std::ofstream(files.seam) << "regenerated";
  if (next["frame_count"].as<int>(0) != 1 || next["control_points"].as<int>(0) != 600 || !files.run(successor) ||
      fs::exists(files.seam))
    return Failed("completed cleanup failed to retain or reuse the winning sampling options");

  const std::string guard = "--clean-expected-invalidation-id=" + next["invalidation_id"].as<std::string>("");
  std::ofstream(files.seam) << "regenerated";
  if (!files.run({"--clean", guard, successor.back()}) || fs::exists(files.seam))
    return Failed("a guarded resume must use the same winning count as generation creation");

  const auto pending_bytes = files.Text();
  std::ofstream(files.seam) << "regenerated";
  for (const std::string field : {"status=complete", "invalidation_id=other", "artifacts_invalidated=true"}) {
    if (files.run({"--clean", guard, "--options=hstream_ui.stitching_calibration." + field}) ||
        !fs::exists(files.seam) || files.Text() != pending_bytes)
      return Failed("calibration-stage cleanup discarded a contradictory admission setting: " + field);
  }

  const std::string legacy_sampling =
      "stitching: {calibration_frame_count: 3, control_point_limit: 400}\n"
      "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: solve, stale_from: input}}\n";
  const std::string legacy_guard = "--clean-expected-invalidation-id=solve";
  for (const std::string scope : {"--clean", "--clean-from-control-points"}) {
    files.WriteText(legacy_sampling);
    if (files.run({scope, legacy_guard, "--options=stitching.control_point_limit=401"}) || !fs::exists(files.seam) ||
        files.Text() != legacy_sampling || !files.run({scope, legacy_guard}) || fs::exists(files.seam))
      return Failed("guarded cleanup must match the legacy capture's canonical control-point limit");
  }
  // A finished calibration can save its frame count under the game's canonical key alone. A
  // reference edit stamps that count on the solve it starts, under the calibration's guard too.
  for (const bool guarded : {false, true}) {
    files.WriteText(
        "hstream_ui: {stitching_calibration: {status: complete, invalidation_id: solve, control_points: 750}}\n"
        "stitching: {calibration_frame_count: 3}\n");
    std::vector<std::string> flags{"--clean", time};
    if (guarded)
      flags.push_back(legacy_guard);
    if (!files.run(flags) || fs::exists(files.seam) ||
        files.Load()["hstream_ui"]["stitching_calibration"]["frame_count"].as<int>(0) != 3)
      return Failed(
          std::string(
              "a reference edit did not stamp the frame count that a finished calibration saves under the"
              " canonical key alone") +
          (guarded ? ", under its guard" : ""));
  }
  return true;
}

// A reserved capture's playback start holds a cleanup that names another one, however the launch
// spells it: the dedicated flag, the canonical option and its two older names. The capture's own
// start goes through, and a forward reference binds no start.
inline bool CheckReservedStartSpellings(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  auto clock = YAML::Load(
      "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: clock, frame_count: 4,"
      " control_points: 750, backend_generation: {invalidation_id: clock, playback_start_ns: 8000000000}}}");
  auto clock_claim = clock["hstream_ui"]["stitching_calibration"]["backend_generation"];
  for (const auto* reference : {"00:00:00", "-00:00:01"}) {
    clock_claim["stitch_frame_time"] = reference;
    const auto before = YAML::Dump(clock) + "\n# Preserve the reserved capture\n";
    files.WriteText(before);
    for (const auto& flags : std::vector<std::vector<std::string>>{
             {"--clean", "--clean-expected-invalidation-id=clock", "--start-time=15"},
             {"--clean", "--options=playback.start_seconds=15"},
             {"--clean-from-control-points", "--options=runtime.amd.playback_start_seconds=15"},
             {"--clean", "--options=hstream_ui.playback_start_time=00:00:15"}}) {
      if (files.run(flags) || !fs::exists(files.seam) || files.Text() != before)
        return Failed("cleanup changed a capture with a conflicting playback start: " + flags.back());
    }
    if (!files.run({"--clean", "--start-time=00:00:08", "--options=playback.start_seconds=15"}) ||
        fs::exists(files.seam))
      return Failed("cleanup refused the capture's matching explicit start");
  }
  clock_claim["stitch_frame_time"] = "00:00:07";
  files.WriteText(YAML::Dump(clock) + "\n");
  if (!files.run({"--clean", "--start-time=15"}) || fs::exists(files.seam))
    return Failed("a forward reference acquired a playback start constraint");
  return true;
}

// A pending solve whose worker has not reserved its capture yet holds a guarded cleanup to the
// reference the game saves: another one is refused with the file as it was, and the same one in
// another spelling goes through.
inline bool CheckUnreservedReference(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string saved =
      "# Before the worker reserves its capture\n"
      "stitching: {stitch_frame_time: '00:00:02'}\n"
      "hstream_ui: {stitching_calibration: {control_points: 750, frame_count: 4, status: pending,"
      " invalidation_id: one}}\n";
  const std::string guard = "--clean-expected-invalidation-id=one";
  files.WriteText(saved);
  if (files.run({"--clean", guard, "--options=stitching.stitch_frame_time=00:00:08"}) || !fs::exists(files.seam) ||
      files.Text() != saved)
    return Failed("a guarded cleanup admitted another reference than an unreserved pending solve's, or changed it");
  if (!files.run({"--clean", guard, "--options=stitching.stitch_frame_time=00:00:02.000"}) || fs::exists(files.seam))
    return Failed("a guarded cleanup refused an unreserved pending solve's own reference in another spelling");
  return true;
}

// An active stitcher's stage resumes the pending generation it finds. A finished calibration has
// none to resume: its cleanup goes on without an owner, in the scope the command names, and a
// cleanup mark that is set there records nothing the cleanup would repeat.
inline bool CheckActiveStitcherOnFinished(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string application = ActiveStitcher(game);
  auto finished = PendingSolve();
  finished["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  finished["hstream_ui"]["stitching_calibration"].remove("stale_from");
  auto applied = YAML::Clone(finished);
  applied["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
  for (const auto& [what, state] :
       {std::pair{"a finished calibration", finished},
        std::pair{"a finished calibration whose cleanup mark is set", applied}}) {
    for (const std::string scope : {"--clean", "--clean-from-control-points"}) {
      files.Write(state);
      if (!files.run({"-c", application, scope}) || fs::exists(files.seam) ||
          fs::exists(files.left) != (scope == "--clean-from-control-points"))
        return Failed(std::string("an active stitcher's ") + scope + " of " + what + " did not clean its scope");
    }
  }
  return true;
}

// A pending view edit carries the reference of the capture it reframes. That reference holds a
// cleanup as a reserved capture's does: under the edit's guard another time is refused, as an
// edit and as an option, with the game as it was, and the capture's own time cancels the view
// edit and saves no reference.
inline bool CheckViewEditReference(const fs::path& game, const Launcher& launcher) {
  const CleanGame files(game, launcher);
  const std::string guard = "--clean-expected-invalidation-id=view";
  const auto viewed = YAML::Load(
      "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: view, control_points: 750,"
      " frame_count: 3, stale_from: canvas, artifacts_invalidated: true, reframe: {desired_owner: view,"
      " source_owner: solve, source_backend_generation: {invalidation_id: solve, stitch_frame_time: '00:00:05'}}}}");
  const std::string edit = "--stitch-frame-time=", option = "--options=stitching.stitch_frame_time=";
  for (const auto& flags : std::vector<std::vector<std::string>>{
           {"--clean", guard, edit + "00:00:02"},
           {"--clean-from-control-points", guard, edit + "00:00:00"},
           {"--clean", guard, option + "00:00:02"},
           {"--clean", option + "00:00:02"}}) {
    files.Write(viewed);
    if (files.run(flags) || !files.Kept(viewed))
      return Failed(
          flags.front() +
          " moved the reference a pending view edit carries, or its refusal changed the game: " + flags.back());
  }
  for (const auto& flags : std::vector<std::vector<std::string>>{
           {"--clean", guard, edit + "00:00:05"}, {"--clean", guard, option + "00:00:05"}}) {
    files.Write(viewed);
    if (!files.run(flags) || fs::exists(files.seam))
      return Failed("a cleanup at the reference a pending view edit carries was refused: " + flags.back());
    const auto after = files.Load();
    const auto stamp = after["hstream_ui"]["stitching_calibration"];
    if (stamp["reframe"] || stamp["invalidation_id"].as<std::string>("") != "view" ||
        (after["stitching"] && after["stitching"]["stitch_frame_time"]))
      return Failed(
          "a cleanup at the reference a pending view edit carries kept the edit, changed its ID or saved a"
          " reference: " +
          flags.back());
  }
  return true;
}

// Runs the cleaner and gives what it printed on standard output; `ok` says whether it succeeded.
using Reporter = std::function<std::string(const std::vector<std::string>&, bool& ok)>;

// A cleanup reports its time with its scope, and says how many files of which scope it removed.
// One that finds nothing to remove says nothing of the kind.
inline bool CheckCleanupReport(const fs::path& game, const Launcher& launcher, const Reporter& report) {
  const CleanGame files(game, launcher);
  const auto times = [](const std::string& text, const std::string& what) {
    size_t count = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1))
      ++count;
    return count;
  };
  for (const auto& [mode, scope, removed] :
       {std::tuple{"--clean", " detail=all\n", "Removed 2 stitch artifact file(s) from \""},
        std::tuple{
            "--clean-from-control-points",
            " detail=control-points\n",
            "Removed 1 control-point-dependent stitch artifact file(s) from \""}}) {
    files.Write(PendingSolve());
    bool ok = false;
    const std::string printed = report({mode}, ok);
    if (!ok)
      return Failed(std::string("Cleanup failed while its report was read: ") + mode);
    if (times(printed, "HSTREAM_TIMING scope=calibration step=invalidate ms=") != 1 || times(printed, scope) != 1)
      return Failed(std::string("Cleanup did not report its time with its scope: ") + mode);
    if (times(printed, removed) != 1)
      return Failed(std::string("Cleanup did not say what it removed: ") + mode);
    const std::string again = report({mode}, ok);
    if (!ok || times(again, "Removed ") != 0)
      return Failed(std::string("A cleanup with nothing to remove said that it removed files: ") + mode);
  }
  return true;
}
} // namespace hm::cli_test
