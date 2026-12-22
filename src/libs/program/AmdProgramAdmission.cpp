#include "hstream/src/libs/program/AmdProgramAdmission.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/detection/TileInferenceConfig.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/ProgramDiagnosticDrawing.h"

namespace hm::program {
namespace {
bool Flag(const YAML::Node& node) {
  if (node.IsScalar() && (node.Scalar() == "0" || node.Scalar() == "1"))
    return node.Scalar() == "1";
  return node.as<bool>();
}
int Rank(const config::ProgramConfiguration& config, const std::string& path) {
  const auto found = config.ranks.find(path);
  return found == config.ranks.end() ? 0 : found->second;
}
YAML::Node Choice(
    const config::ProgramConfiguration& config,
    const std::vector<std::string>& paths,
    bool include_null = false) {
  YAML::Node selected;
  int rank = -1;
  for (const auto& path : paths) {
    const auto value = get_node(config.values, path);
    if (value && (include_null || !value->IsNull()) && Rank(config, path) >= rank) {
      selected.reset(YAML::Clone(*value));
      rank = Rank(config, path);
    }
  }
  return selected;
}
} // namespace
absl::Status ValidateAmdProgramAdmission(
    const config::ProgramConfiguration& config,
    bool shared_play_tracker,
    bool frames_by_rink_map,
    bool draws_diagnostics,
    bool detects_at_intervals,
    bool rotates_output) {
  try {
    const auto reuse = get_node(config.values, "telemetry.reuse.mode");
    const bool recorded_detections =
        reuse && (reuse->as<std::string>() == "detections" || reuse->as<std::string>() == "tracks");
    const bool recorded_tracks = reuse && reuse->as<std::string>() == "tracks";
    const auto stitching = Choice(config, {"stitching.enabled", "pipeline.hmstitcher.enable"});
    if (stitching.IsNull() || !Flag(stitching))
      return absl::UnimplementedError("AMD Program currently requires stitching.enabled=true");
    const auto rotation = Choice(
        config,
        {"game.stitching.stitch-rotate-degrees",
         "game.stitching.stitch_rotate_degrees",
         "game.stitching.post_stitch_rotate_degrees",
         "stitching.stitch-rotate-degrees",
         "stitching.stitch_rotate_degrees",
         "stitching.post_stitch_rotate_degrees",
         "pipeline.hmstitcher.post_stitch_rotate_degrees",
         "pipeline.hmstitcher.post-stitch-rotate-degrees",
         "pipeline.hmstitcher.properties.post-stitch-rotate-degrees",
         "pipeline.hmstitcher.private-properties.post-stitch-rotate-degrees"},
        true);
    // Null means no post-projection rotation, as in the native configurator.
    const bool cleared_rotation =
        rotation.IsNull() || (rotation.IsScalar() && (rotation.Scalar() == "null" || rotation.Scalar() == "~"));
    const double asked = cleared_rotation ? 0. : rotation.as<double>();
    if (!std::isfinite(asked))
      return absl::InvalidArgumentError("AMD Program post-stitch rotation must be finite");
    // The angle the shared stitcher is given. A saved rink mask belongs to one
    // rotation, so an angle asked for where that reading does not find it is
    // refused rather than stitched at another.
    const auto applied = ResolveCalibrationRotation(config);
    if (!applied.ok())
      return applied.status();
    if (asked != *applied)
      return absl::InvalidArgumentError(
          "Set the stitched output's rotation with stitching.post_stitch_rotate_degrees or "
          "pipeline.hmstitcher.post-stitch-rotate-degrees; another setting asks for a different rotation");
    // The default runner's stitch stage independently verifies that the saved output is unrotated.
    if (*applied != 0 && !rotates_output)
      return absl::UnimplementedError("AMD Program currently requires unrotated saved output geometry");
    for (const auto* stage : {"primary-gie", "ds-fieldmask", "tracker", "ds-playtracker", "hmplaycropper"}) {
      if ((recorded_detections && std::string(stage) == "primary-gie") ||
          (recorded_tracks && std::string(stage) == "tracker"))
        continue;
      const auto path = std::string("pipeline.") + stage + ".enable";
      const auto value = get_node(config.values, path);
      if (!value || !Flag(*value))
        return absl::UnimplementedError("AMD Program currently requires " + path + "=1");
    }
    const auto reject = [&](const std::vector<std::string>& paths, const char* feature) {
      const auto value = Choice(config, paths);
      if (!value.IsNull() && Flag(value))
        throw std::runtime_error(
            std::string("AMD Program does not yet support ") + feature + "; disable " + paths.back());
    };
    reject({"pipeline.hmstitcher.configure-only"}, "calibration-only playback");
    // Audio selections are validated separately against the saved source offsets.
    const auto pipeline = config.values["pipeline"];
    for (const auto& entry : pipeline) {
      const auto name = entry.first.as<std::string>();
      if (name.rfind("secondary-gie", 0) == 0)
        reject({"pipeline." + name + ".enable"}, "secondary inference");
      if (name.rfind("dewarper", 0) == 0 || name == "ds-example" || name == "hm-image-meta-merger" ||
          name == "nvds-analytics")
        reject({"pipeline." + name + ".enable"}, name.c_str());
    }
    if (!recorded_tracks)
      reject({"pipeline.tracker.reid-enable"}, "appearance reassociation");
    for (const auto* feature : {"pose", "jersey", "action"})
      reject({std::string("pipeline.player-analytics.") + feature + ".enable"}, "player analytics");
    reject({"team.enabled", "pipeline.player-analytics.team.enable"}, "team analytics");
    for (const auto& names :
         {std::pair<const char*, const char*>{"plot_pose", "draw-pose"},
          {"plot_jersey_numbers", "draw-jerseys"},
          {"plot_actions", "draw-actions"},
          {"plot_teams", "draw-teams"}})
      reject(
          {std::string("plot.") + names.first, std::string("pipeline.player-analytics.") + names.second},
          "player overlays");
    const auto drawing = ResolveProgramDiagnosticDrawing(config);
    if (!drawing.ok())
      return drawing.status();
    if (draws_diagnostics) {
      for (const auto* group : {"properties", "private-properties"}) {
        const std::string place = std::string("pipeline.hmplaycropper.") + group;
        const auto map = get_node(config.values, place);
        if (!map || !map->IsMap())
          continue;
        for (const auto& entry : *map) {
          auto key = entry.first.as<std::string>();
          std::replace(key.begin(), key.end(), '_', '-');
          // The NVIDIA application lets this typed string replace the
          // cropper's whole private map, the drawing switches with it, and it
          // does so whatever the entry holds. A runner that draws builds the
          // cropper's settings itself and reads none of the string.
          if (key == "plugin-private-config" && group == std::string("properties"))
            return absl::UnimplementedError(
                "Streaming Program does not read " + place + "." + entry.first.as<std::string>() +
                "; set cropper settings under private-properties");
          // The cropper takes the first in place of its players' switch and adds the second to it. The
          // runner hands it the switch alone, so a mask at launch would be
          // lost, and with it the choice the launch made.
          if (key == "player-drawing-layers" || key == "player-overlay-layers")
            return absl::UnimplementedError(
                "Streaming Program does not take " + place + "." + entry.first.as<std::string>() +
                " at launch; set pipeline.hmplaycropper.plot-player-tracking");
        }
      }
    } else {
      for (const auto& [enabled, native] :
           {std::pair<bool, const char*>{drawing->play_tracking, "pipeline.hmplaycropper.plot-play-tracking"},
            {drawing->tracker_draw, "pipeline.ds-playtracker.draw"},
            {drawing->player_tracking, "pipeline.hmplaycropper.plot-player-tracking"}})
        if (enabled)
          throw std::runtime_error(std::string("AMD Program does not yet support diagnostic drawing: ") + native);
    }
    for (const auto* flag :
         {"plot_boundaries", "plot_all_detections", "plot_trajectories", "plot_speed", "plot_ice_mask"})
      reject({std::string("plot.") + flag}, "diagnostic overlays");
    reject({"pipeline.osd.enable"}, "DeepStream OSD");
    if (!frames_by_rink_map)
      reject({"pipeline.ds-playtracker.private-properties.rink-camera-enable"}, "rink framing");
    // The telemetry directory, under either of its names and spelled with
    // dashes or underscores, in each place a play tracker setting can sit.
    for (const std::string bag : {"", "properties.", "private-properties."}) {
      const auto settings =
          get_node(config.values, "pipeline.ds-playtracker" + (bag.empty() ? "" : "." + bag.substr(0, bag.size() - 1)));
      if (!settings || !settings->IsMap())
        continue;
      for (const auto& entry : *settings) {
        const auto spelled = entry.first.as<std::string>();
        auto key = spelled;
        std::replace(key.begin(), key.end(), '_', '-');
        const auto path = "pipeline.ds-playtracker." + bag + spelled;
        // The NVIDIA application lets this typed string replace the whole
        // private map, the telemetry directory with it, also when the string
        // is empty. A runner that records builds the play tracker's settings
        // itself and reads none, so the key is refused wherever it is set.
        if (shared_play_tracker && bag == "properties." && key == "plugin-private-config" && !entry.second.IsNull())
          return absl::UnimplementedError(
              "Streaming Program does not read " + path + "; set play tracker settings under private-properties");
        if ((key != "telemetry-db-dir" && key != "telemetry-csv-dir") || entry.second.IsNull() ||
            entry.second.as<std::string>().empty())
          continue;
        if (bag != "private-properties.")
          return absl::InvalidArgumentError(
              "Set the telemetry directory with pipeline.ds-playtracker.private-properties.telemetry-db-dir, not " +
              path);
      }
    }
    if (const auto interval = get_node(config.values, "pipeline.primary-gie.interval");
        interval && !recorded_detections) {
      const int skipped = interval->as<int>();
      if (skipped < 0)
        return absl::InvalidArgumentError("pipeline.primary-gie.interval must not be negative");
      if (skipped != 0 && !detects_at_intervals)
        return absl::UnimplementedError("AMD Program currently requires pipeline.primary-gie.interval=0");
      if (skipped != 0) {
        // A track the detector misses keeps the last frame it was current on,
        // so the next detection is `interval + 1` frames away, and
        // `runtime.amd.tracker.keep_lost_frames` is how many frames it may
        // wait: the tracker erases it once that wait is longer. An interval
        // of the budget or more therefore loses every track the detector
        // misses once, so it is refused here rather than giving a picture
        // whose players come and go. The key has no compiled-in default, as
        // the tracker's own resolver has none.
        const auto kept = get_node(config.values, "runtime.amd.tracker.keep_lost_frames");
        if (!kept || !kept->IsScalar())
          return absl::InvalidArgumentError(
              "Missing scalar runtime.amd.tracker.keep_lost_frames, which bounds pipeline.primary-gie.interval");
        const auto budget = kept->as<int64_t>();
        if (skipped >= budget)
          return absl::InvalidArgumentError(
              "pipeline.primary-gie.interval=" + std::to_string(skipped) + " waits " +
              std::to_string(static_cast<int64_t>(skipped) + 1) +
              " frames for the next detection, which runtime.amd.tracker.keep_lost_frames=" + std::to_string(budget) +
              " does not let a track that missed one live");
        // Two crops of one frame in one batch leave no room to pass frames
        // by. The detector refuses the pair when it is built; refusing it
        // here keeps a launch that cannot run from reaching the GPU at all.
        // The reading is the one the detector itself uses, so the two cannot
        // disagree about what the setting says, and a setting neither can
        // read is refused here too.
        const auto tiled = get_node(config.values, "pipeline.primary-gie.tiled-inference");
        auto tiling = detection::ReadTileInferenceSettings(tiled ? *tiled : YAML::Node());
        if (!tiling.ok())
          return tiling.status();
        if (*tiling)
          return absl::InvalidArgumentError(
              "pipeline.primary-gie.tiled-inference.enable and a nonzero pipeline.primary-gie.interval cannot "
              "both be set");
      }
    }
    return absl::OkStatus();
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid AMD feature selection: ") + error.what());
  } catch (const std::exception& error) {
    return absl::UnimplementedError(error.what());
  }
}
} // namespace hm::program
