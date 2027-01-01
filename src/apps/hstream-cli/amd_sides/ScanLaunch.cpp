// What the AMD start-up reads of a player scan's line and of a materialization's (ScanLaunch.h).
// docs/gpu-backend-one-application-plan.md, unit 31f.
#include "src/apps/hstream-cli/amd_sides/ScanLaunch.h"

#include <exception>
#include <set>
#include <string_view>
#include <vector>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/SinkSchema.h"
#include "hstream/src/libs/recording/TelemetryReplay.h"
#include "hstream/src/libs/stitching/ControlPointMatcher.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/StitchFrameTimeOverride.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"
#include "hstream/src/libs/tracking/LookAheadCamera.h"
#include "src/apps/hstream-cli/DetectionBenchmark.h"
#include "src/apps/hstream-cli/StitchingCalibrationMode.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ScanGraph.h"

namespace hm::application::amd::scan {
namespace {
// The rank of what a line's options and its overlay name, which they share.
constexpr int kLaunchRank = 3;

// The control points' selection, which a scan's line names where it is the saved calibration's.
constexpr char kSelection[] = "stitching.control_point_selection";

// The spellings a line can name a calibration's frame count by, in the configurator's order
// (Configurator::reconcile_selected_frame_count_override).
constexpr const char* kFrameCounts[] = {
    "stitching.calibration_frame_count",
    "hstream_ui.stitching_calibration.frame_count",
    "pipeline.hmstitcher.calibration_frame_count",
    "pipeline.hmstitcher.calibration-frame-count"};

// Whether `path` is the key `root` or a key below it.
bool IsOrBelow(std::string_view path, std::string_view root) {
  return path.size() >= root.size() && path.substr(0, root.size()) == root &&
      (path.size() == root.size() || path[root.size()] == '.');
}

// Whether a line's options or overlay name the setting at `path`.
bool Names(const ProgramLaunch& launch, const std::string& path) {
  const auto named = launch.configuration.ranks.find(path);
  return named != launch.configuration.ranks.end() && named->second >= kLaunchRank;
}

// Whether a key of a section says yes as the application reads a section's flag: a scalar that is neither
// 0 nor false.
bool Says(const YAML::Node& value) {
  return value && value.IsScalar() && value.Scalar() != "0" && value.Scalar() != "false";
}
} // namespace

bool IsOneScan(const hm::program::AmdPipelineOptions& launch) {
  return launch.player_scan_output && launch.player_scan_interval_ms && launch.player_scan_frame_count &&
      launch.sinks == std::set<std::string>{"FAKE"};
}

bool IsAScansPipeline(const YAML::Node& pipeline) {
  using hm::pipeline_internal::stage_enabled;
  if (!pipeline || !pipeline.IsMap())
    return false;
  const YAML::Node mask = pipeline["ds-fieldmask"];
  if (!stage_enabled(pipeline["primary-gie"]) || !stage_enabled(mask) || !Says(mask["require-existing-mask"]))
    return false;
  // Nothing behind the mask takes a detection.
  for (const char* consumer : {"tracker", "ds-playtracker", "hmplaycropper"})
    if (stage_enabled(pipeline[consumer]))
      return false;
  // One sink is on, and it discards.
  const std::string discards = std::to_string(hm::sink_schema::kFake);
  int sinks = 0;
  for (const auto& entry : pipeline) {
    if (!entry.first.IsScalar() || entry.first.Scalar().rfind("sink", 0) != 0 || !stage_enabled(entry.second))
      continue;
    const YAML::Node type = entry.second["type"];
    if (!type || !type.IsScalar() || type.Scalar() != discards)
      return false;
    ++sinks;
  }
  return sinks == 1;
}

YAML::Node ShapedForAScan(const YAML::Node& pipeline) {
  YAML::Node shaped = YAML::Clone(pipeline);
  hm::pipeline_internal::configure_stitching_player_scan_pipeline(shaped);
  return shaped;
}

bool IsAScansLine(int argc, char* argv[], const hm::program::AmdPipelineOptions& launch) {
  // Every option's long name: the letters of a playback line are the game's, the start's, the limit's and
  // the structural file's, which a scan's line may hold.
  static constexpr const char* kWords[] = {
      "game-id",
      "enable-sources",
      "enable-sinks",
      "start-time",
      "time-limit",
      "options",
      "settings-overlay",
      "cfg-file"};
  for (int index = 1; index < argc; ++index) {
    const std::string_view word = argv[index];
    if (word.substr(0, 2) != "--")
      continue;
    const std::string_view name = word.substr(2, word.find('=') == word.npos ? word.npos : word.find('=') - 2);
    bool known = false;
    for (const char* option : kWords)
      known = known || name == option;
    for (const char* option : kScanValues)
      known = known || name == option;
    for (const char* option : kScanNumbers)
      known = known || name == option;
    if (!known)
      return false;
  }
  // Where the scan starts: the line's start, or the pair it wraps by, and not both.
  return IsOneScan(launch) && launch.start.has_value() != launch.player_scan_reference.has_value() &&
      launch.player_scan_reference.has_value() == launch.player_scan_playback_start.has_value();
}

bool IsAMaterializationsLine(int argc, char* argv[], const hm::program::AmdPipelineOptions& launch) {
  static constexpr const char* kWords[] = {
      "game-id",
      "enable-sources",
      "enable-sinks",
      "start-time",
      "time-limit",
      "options",
      "settings-overlay",
      "cfg-file"};
  for (int index = 1; index < argc; ++index) {
    const std::string_view word = argv[index];
    if (word.substr(0, 2) != "--")
      continue;
    const std::string_view name = word.substr(2, word.find('=') == word.npos ? word.npos : word.find('=') - 2);
    bool known = name == kMaterializationFlag;
    for (const char* option : kWords)
      known = known || name == option;
    for (const char* option : kMaterializationValues)
      known = known || name == option;
    if (!known)
      return false;
  }
  // The launcher's parser has turned down a materialization without its owner, into another sink than the
  // one that discards, and with a scan, a mask, a forced calibration, a cleanup or a preview.
  return launch.materialize_selected_frames && launch.calibration_only && launch.expected_invalidation &&
      launch.sinks == std::set<std::string>{"FAKE"} && !launch.player_scan_output;
}

bool ScanLineMayName(const std::string& path) {
  // What a line that plays may name: the two keys the desktop puts on a scan's line, the stitcher's show and
  // the control points' selection, are of that line's table (unit 30e). The selection is one value, compared
  // below as it is named: a key below it, which a line that plays may name by its table, is none here.
  return CalibratingLineMayName(path) && (path == kSelection || !IsOrBelow(path, kSelection));
}

std::optional<std::string> ScanNeedsACalibration(const ProgramLaunch& launch, bool calibrates, const std::string& why) {
  const std::string game = launch.game.filename().string();
  const auto refused = [&](const std::string& reason) {
    return "a player scan of a game that would be calibrated first: " + game + " (" + reason +
        "): " + kScanNeedsACalibration;
  };
  if (calibrates)
    return refused(why.empty() ? "its stitching calibration is not complete" : why);
  if (SavedMapsAreOfAnotherCanvas(launch))
    return refused("the saved maps are of another canvas width than the launch asks for");
  return std::nullopt;
}

std::optional<std::string> ScanOfATurnedOutput(const ProgramLaunch& launch) {
  // Refused in the sentence the launcher's admission has for a turned output on Program's line. The angle is
  // the one every AMD graph gives its stitcher, by the launcher's resolver, which reads a nought written
  // -0.0 as nought. The one application plays a turned output on Program's line and the panorama's (unit
  // 30c); no launch of it has scanned one.
  try {
    const auto rotation = hm::program::ResolveCalibrationRotation(launch.configuration);
    if (!rotation.ok())
      return "a player scan the AMD launcher refuses: " + std::string(rotation.status().message());
    if (*rotation != 0)
      return std::string("a player scan of a turned stitched output, which the one application does not scan yet: ") +
          kProgramNeedsAnUnturnedOutput;
  } catch (const std::exception& error) {
    return std::string("a player scan whose settings do not read: ") + error.what();
  }
  return std::nullopt;
}

std::optional<std::string> ScanNotRun(const ProgramLaunch& launch) {
  const std::string game = launch.game.filename().string();
  try {
    for (const auto& [path, rank] : launch.configuration.ranks) {
      if (rank >= kLaunchRank && !ScanLineMayName(path))
        return "calibrating: the launch's options or overlay name " + path +
            ", a setting the stitching's calibration of " + game +
            " is made from, and a scan's line names only those a line that plays may, the stitcher's show and "
            "the control points' selection";
    }
    // The control points' selection is open only as the one the saved calibration was made with: by the
    // library's reader of a launch's selection and its reader of a saved calibration's.
    if (Names(launch, kSelection)) {
      const auto launchs = hm::stitching::read_control_point_selection(launch.configuration.values);
      const auto saved = hm::stitching::read_saved_control_point_selection(launch.saved);
      if (!launchs.ok() || !saved.ok())
        return "a player scan whose control points' selection does not read: " +
            std::string((launchs.ok() ? saved.status() : launchs.status()).message());
      if (*launchs != *saved)
        return std::string("calibrating: the launch's options or overlay name ") + kSelection + " as " +
            hm::stitching::ControlPointSelectionName(*launchs) + ", and the saved calibration of " + game +
            " was made with " + hm::stitching::ControlPointSelectionName(*saved);
    }
    // What the two programs read in two places (kReadInTwoPlaces): named by any layer of the launch, the
    // account's, the game's or the line's, it would make two reports of one scan.
    for (const ReadInTwoPlaces& setting : kReadInTwoPlaces)
      for (const auto& named : launch.configuration.ranks)
        if (IsOrBelow(named.first, setting.key))
          return std::string("a player scan whose settings name ") + setting.key +
              ", which the two AMD programs read in two places: " + setting.why;
    // The stitched output: a turned one is not scanned, whichever layer names the rotation.
    const std::string refuses = "a player scan the AMD launcher refuses: ";
    if (const auto turned = ScanOfATurnedOutput(launch))
      return *turned;
    // A recording: read as the application reads it on every line, and not replayed by a scan, which is
    // no graph of Program's and replays no tracks.
    const std::string claimed = "a player scan the application refuses once the game is claimed: ";
    const auto replay = hm::recording::ReadReplaySelection(launch.configuration.values);
    if (!replay.ok())
      return claimed + std::string(replay.status().message());
    const auto plans = hm::tracking::ResolveLookAheadLaunch(
        launch.configuration.values, /*program_graph=*/false, /*replays_tracks=*/false);
    if (!plans.ok())
      return claimed + std::string(plans.status().message());
    // The model cache names what a scan's report says was compiled.
    const auto amd = hm::program::ResolveAmdProgramSettings(launch.configuration.values);
    if (!amd.ok())
      return refuses + std::string(amd.status().message());
    if (!amd->model_cache)
      return refuses + kScanNeedsTheModelCache;
  } catch (const std::exception& error) {
    return std::string("a player scan whose settings do not read: ") + error.what();
  }
  return std::nullopt;
}

std::optional<std::string> MaterializationNotRun(
    const ProgramLaunch& launch,
    const hm::program::AmdPipelineOptions& line,
    const char* owner) {
  const std::string game = launch.game.filename().string();
  const std::string lines = line.expected_invalidation.value_or(std::string());
  // The stitcher takes the calibration's owner from the environment and the application from the line.
  if (!owner || lines != owner)
    return "a materialization whose owner the stitcher and the application read differently: the stitcher takes "
           "HSTREAM_CALIBRATION_INVALIDATION_ID of the environment, which " +
        (owner ? "is " + std::string(owner) : std::string("is not set")) +
        ", and the application the line's --clean-expected-invalidation-id, which is " + lines;
  const std::string stitcher = "a materialization the stitcher refuses: ";
  try {
    // The stitcher's own preconditions, in its order.
    if (hm::stitching::HasStitchingReframeIntent(launch.saved))
      return stitcher + kMaterializationNeedsASelection;
    if (const absl::Status pending = hm::stitching::validate_pending_stitching_invalidation(launch.saved, lines);
        !pending.ok())
      return stitcher + std::string(pending.message());
    const auto plan = hm::stitching::player_frame_selection_fingerprint(launch.saved);
    if (!plan.ok())
      return stitcher + std::string(plan.status().message());
    if (plan->empty())
      return stitcher + kMaterializationNeedsAPlan;
    // The plan's clock decides how the stitcher comes to the plan's frames. The plan of a wrapped scan is
    // the one a launch of the one application has retained: one pair captured, the plan's stills read from
    // the recordings. A plan that names no clock has its pairs taken from the stream as they pass, which no
    // launch of the one application has run: refused by name. A clock the stitcher does not know it refuses.
    const auto clock = hm::get_node(launch.saved, "stitching.calibration_frame_selection.context.scan_clock");
    if (!clock || clock->IsNull())
      return "a materialization the one application does not run yet: the frame plan " + game +
          " saves names no scan clock (stitching.calibration_frame_selection.context.scan_clock), so the "
          "stitcher would take its pairs from the stream as they pass; the one application retains the plan of "
          "a wrapped scan alone, whose stills the stitcher reads from the recordings";
    if (!clock->IsScalar() || clock->Scalar() != kWrappedScanClock)
      return stitcher + kMaterializationNeedsAKnownClock;
    // The frame count, as the configurator compares one of the line's own rank with the plan's number of
    // pairs. The line names it by one key: of two the configurator takes the last in its order and the
    // launcher's resolver the first in another.
    std::vector<std::string> named;
    for (const char* key : kFrameCounts)
      if (Names(launch, key))
        named.push_back(key);
    const std::string counts = "a materialization whose frame count ";
    if (named.empty())
      return counts + "the line does not name: it names the number of pairs of the frame plan " + game +
          " saves (pipeline.hmstitcher.calibration-frame-count)";
    if (named.size() > 1)
      return counts + "the line names by more than one key (" + named[0] + " and " + named[1] + ")";
    YAML::Node as_canonical;
    if (const auto value = hm::get_node(launch.configuration.values, named[0]))
      as_canonical["stitching"]["calibration_frame_count"] = YAML::Clone(*value);
    const auto count = hm::stitching::persisted_stitching_calibration_frame_count(as_canonical);
    if (!count.ok())
      return counts + "does not read (" + named[0] + "): " + std::string(count.status().message());
    const size_t pairs = launch.saved["stitching"]["calibration_frame_selection"]["selected"].size();
    if (*count != pairs)
      return "calibrating: the line's frame count is " + std::to_string(*count) + " (" + named[0] +
          ") and the frame plan " + game + " saves has " + std::to_string(pairs) +
          " pairs: the application's configurator would replace the plan and delete the calibration's files";
    // The reference, where the line names one: the plan fixes it.
    if (line.saved_stitch_time) {
      const std::string references = "a materialization whose reference is not the one its game holds it to: ";
      const YAML::Node requested(*line.saved_stitch_time);
      const auto bound = hm::stitching::checked_stitch_frame_reference(launch.saved, requested);
      if (!bound.ok())
        return references + std::string(bound.status().message());
      const auto fixed = hm::stitching::checked_selected_frame_reference(launch.saved, *bound, requested);
      if (!fixed.ok())
        return references + std::string(fixed.status().message());
    }
  } catch (const std::exception& error) {
    return std::string("a materialization whose settings do not read: ") + error.what();
  }
  return std::nullopt;
}

} // namespace hm::application::amd::scan
