#pragma once

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/imgcodecs.hpp>

#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"

namespace hm::cli_test {
namespace fs = std::filesystem;
namespace st = hm::stitching;

inline bool Failed(const std::string& what) {
  std::cerr << "FAIL: " << what << '\n';
  return false;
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
    return Failed("a guarded replacement of a pending capture's selected frames was not refused without changes");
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
          calibration["match_snapshot"] || calibration["backend_generation"] ||
          calibration["frame_count"].as<int>() != 2 || calibration["control_points"].as<int>() != 600 ||
          calibration["status"].as<std::string>() != "pending" || owner.empty() || owner == "promoted" ||
          after["stitching"]["stitch_frame_time"].as<std::string>() != time)
        return Failed(what + " did not release the selection and stamp a new solve with the launch's sampling");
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
// <root>/games and HOME at <root>/home, which is where the user's defaults file is found.
struct CleanGame {
  fs::path state, config, seam, left, defaults;
  std::function<bool(const std::vector<std::string>&)> run;

  CleanGame(const fs::path& game, const Launcher& launcher)
      : state(game / "_hockeymon"),
        config(state / "config.yaml"),
        seam(state / "seam_file.png"),
        left(state / "left.png"),
        defaults(game.parent_path().parent_path() / "home/.config/hstream-ui/defaults.yaml"),
        run([launcher](const std::vector<std::string>& flags) {
          std::vector<const char*> raw;
          for (const auto& flag : flags)
            raw.push_back(flag.c_str());
          return launcher(raw);
        }) {
    fs::create_directories(state);
    fs::create_directories(defaults.parent_path());
    fs::remove(defaults);
    for (const char* name : {"HM_MAX_CONTROL_POINTS", "HM_STITCH_CALIBRATION_FRAME_COUNT"})
      unsetenv(name);
  }
  void Artifacts() const {
    std::ofstream(seam) << "generated seam";
    std::ofstream(left) << "synchronized input";
  }
  void Write(const YAML::Node& saved) const {
    std::ofstream(config) << saved << '\n';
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
  // What a refusal leaves: both artifacts and the saved document.
  bool Kept(const YAML::Node& saved) const {
    return fs::exists(seam) && fs::exists(left) && YAML::Dump(Load()) == YAML::Dump(saved);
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
        Case{"control-point limit", no_limit, "stitching: {control_point_limit: 640}\n"}}) {
    std::ofstream(files.defaults) << user_default;
    for (const std::string mode : {"--clean", "--clean-from-control-points"}) {
      files.Write(stamp);
      if (!files.run({mode}) || fs::exists(files.seam) ||
          fs::exists(files.left) != (mode == "--clean-from-control-points")) {
        fs::remove(files.defaults);
        return Failed(mode + " was refused for a pending stamp that records no " + name);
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
  auto features = PendingSolve();
  features["hstream_ui"]["stitching_calibration"]["stale_from"] = "features";
  files.Write(features);
  if (!files.run({"-c", application, "--clean"}) || fs::exists(files.seam) || !fs::exists(files.left))
    return Failed("an active stitcher's cleanup of a generation stale from the features removed the wrong scope");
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
    const auto before = YAML::Dump(files.Load());
    if (files.run({scope, guard, "--options=stitching.control_point_limit=401"}) || !fs::exists(files.seam) ||
        YAML::Dump(files.Load()) != before)
      return Failed("cleanup displaced a legacy capture's canonical control-point limit");
    setenv("HM_MAX_CONTROL_POINTS", "401", 1);
    const bool refused = !files.run({scope, guard}) && fs::exists(files.seam) && YAML::Dump(files.Load()) == before;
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
  fs::remove(files.defaults);
  if (!defaults_admitted)
    return Failed("a user default displaced a canonical saved limit in a cleanup without an owner");
  if (!defaults_owned)
    return Failed("a guarded cleanup did not compare a user default with the canonical saved limit");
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
  if (files.run({"--clean", guard}) || !fs::exists(files.seam))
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
  files.Write(PendingSolve());
  if (!files.run({"--clean", guard, new_time}) || owner() != "solve")
    return Failed("a pending solve edited under its guard did not keep its ID");
  files.Write(PendingSolve());
  if (!files.run({"--clean", new_time}) || owner().empty() || owner() == "solve")
    return Failed("a pending solve edited without its guard kept its ID");
  files.Write(finished);
  if (!files.run({"--clean", guard, new_time}) || owner().empty() || owner() == "solve")
    return Failed("a completed calibration edited under its guard kept its ID");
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
} // namespace hm::cli_test
