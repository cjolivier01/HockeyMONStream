#include "hstream/src/libs/program/AmdProgramAdmission.h"

#include <iostream>
#include <stdexcept>

namespace {
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}
} // namespace
int main(int argc, char** argv) {
  try {
    Check(argc == 3, "Expected baseline and native YAML");
    const auto baseline = YAML::LoadFile(argv[1]), native = YAML::LoadFile(argv[2]);
    const auto check = [&](const std::vector<std::string>& options) {
      auto config = hm::config::ResolveProgramConfiguration(
          baseline, YAML::Node(YAML::NodeType::Map), YAML::Node(YAML::NodeType::Map), native, options);
      Check(config.ok(), config.status().ToString());
      return hm::program::ValidateAmdProgramAdmission(*config);
    };
    Check(check({}).ok(), "Default Program stages were rejected");
    const std::string video = "pipeline.hmaudio.enable=0,pipeline.hmplaycropper.show-scoreboard=0";
    Check(check({video}).ok(), check({video}).ToString());
    for (const auto* unsupported :
         {"pipeline.tracker.enable=0",
          "pipeline.player-analytics.pose.enable=true",
          "plot.plot_individual_player_tracking=true",
          "pipeline.primary-gie.interval=1",
          "pipeline.ds-playtracker.private-properties.telemetry-db-dir=/tmp/log",
          "stitching.enabled=false",
          "pipeline.hmstitcher.enable=0",
          "pipeline.hmstitcher.configure-only=1",
          "stitching.post_stitch_rotate_degrees=90",
          "game.stitching.stitch_rotate_degrees=90",
          "pipeline.hmstitcher.post_stitch_rotate_degrees=90",
          "pipeline.hmstitcher.post-stitch-rotate-degrees=90",
          "pipeline.hmstitcher.private-properties.post-stitch-rotate-degrees=90",
          "pipeline.ds-example.enable=1",
          "pipeline.dewarper0.enable=1",
          "pipeline.hm-image-meta-merger.enable=1",
          "pipeline.tracker.reid-enable=1",
          "team.enabled=true",
          "pipeline.hmplaycropper.plot-play-tracking=1",
          "pipeline.ds-playtracker.draw=1",
          "pipeline.hmplaycropper.private-properties.plot-play-tracking=1",
          "pipeline.secondary-gie0.enable=1",
          "pipeline.hmplaycropper.properties.plot-player-tracking=1",
          "pipeline.ds-playtracker.private-properties.rink-camera-enable=true"})
      Check(!check({video, unsupported}).ok(), std::string("Unsupported request accepted: ") + unsupported);
    // The telemetry directory has two names, each spelled with dashes or with
    // underscores, and three places it can be written. A runner that does not
    // record refuses every one of them.
    const std::vector<std::string> names = {
        "telemetry-db-dir", "telemetry-csv-dir", "telemetry_db_dir", "telemetry_csv_dir"};
    const std::vector<std::string> places = {
        "pipeline.ds-playtracker.private-properties.",
        "pipeline.ds-playtracker.",
        "pipeline.ds-playtracker.properties."};
    for (const auto& name : names)
      for (const auto& place : places)
        Check(
            absl::IsUnimplemented(check({video, place + name + "=/tmp/log"})),
            "A runner that does not record accepted a telemetry directory: " + place + name);
    // A runner that records admits it where the NVIDIA application reads it,
    // the private properties, and refuses it by name anywhere else.
    const auto recording = [&](const std::string& option, const YAML::Node& game = YAML::Node(YAML::NodeType::Map)) {
      auto config = hm::config::ResolveProgramConfiguration(
          baseline, YAML::Node(YAML::NodeType::Map), game, native, {video, option});
      Check(config.ok(), config.status().ToString());
      return hm::program::ValidateAmdProgramAdmission(*config, true);
    };
    for (const auto& name : names) {
      Check(
          recording(places[0] + name + "=/tmp/log").ok(),
          "A recording runner refused its telemetry directory: " + name);
      for (const auto& elsewhere : {places[1], places[2]}) {
        // Refused, and by the name it was written under.
        const auto status = recording(elsewhere + name + "=/tmp/log");
        Check(
            absl::IsInvalidArgument(status) && status.message().find(elsewhere + name) != std::string::npos,
            "A telemetry directory was accepted where nothing reads it, or refused without its name: " + elsewhere +
                name + ": " + status.ToString());
      }
    }
    // The NVIDIA application lets a typed private string replace the play
    // tracker's whole private map, also an empty one. A recording runner reads
    // no such string and refuses the key by name, whatever it holds.
    for (const auto* spelled : {"plugin-private-config", "plugin_private_config"})
      for (const auto* held : {"show=0", ""}) {
        YAML::Node game;
        game["pipeline"]["ds-playtracker"]["properties"][spelled] = held;
        const auto status = recording("pipeline.hmaudio.enable=0", game);
        Check(
            absl::IsUnimplemented(status) && status.message().find(spelled) != std::string::npos,
            std::string("A recording runner accepted a typed private string, or refused it without its name: ") +
                spelled + ": " + status.ToString());
      }
    // Rink framing is admitted by the runner whose play tracker can do it, and by that alone: recording
    // telemetry does not admit it.
    const std::string framing = "pipeline.ds-playtracker.private-properties.rink-camera-enable=true";
    Check(!recording(framing).ok(), "Recording telemetry admitted rink framing");
    {
      auto config = hm::config::ResolveProgramConfiguration(
          baseline, YAML::Node(YAML::NodeType::Map), YAML::Node(YAML::NodeType::Map), native, {video, framing});
      Check(config.ok(), config.status().ToString());
      for (const bool records : {false, true}) {
        const auto admitted = hm::program::ValidateAmdProgramAdmission(*config, records, true);
        Check(admitted.ok(), "A runner that frames by the rink map refused rink framing: " + admitted.ToString());
      }
    }
    Check(
        absl::IsInvalidArgument(check({video, "pipeline.player-analytics.pose.enable=maybe"})),
        "Malformed flag accepted");
    Check(
        check({video, "team.enabled=true,pipeline.player-analytics.team.enable=false"}).ok(),
        "Native disabled team choice lost precedence");
    Check(
        check({video, "plot.plot_individual_player_tracking=true,pipeline.hmplaycropper.plot-player-tracking=0"}).ok(),
        "Native disabled drawing choice lost precedence");
    Check(
        check({video, "plot.plot_pose=true,pipeline.player-analytics.draw-pose=0"}).ok(),
        "Native disabled pose drawing choice lost precedence");
    Check(
        check({video, "stitching.enabled=false,pipeline.hmstitcher.enable=1"}).ok(),
        "Native enabled stitching lost precedence");
    for (const auto* lower :
         {"pipeline: {hmstitcher: {post-stitch-rotate-degrees: 90}}", "stitching: {stitch_rotate_degrees: 90}"}) {
      auto config = hm::config::ResolveProgramConfiguration(
          baseline,
          YAML::Load(lower),
          YAML::Node(YAML::NodeType::Map),
          native,
          {video, "stitching.post_stitch_rotate_degrees=null"});
      Check(
          config.ok() && hm::program::ValidateAmdProgramAdmission(*config).ok(),
          "Explicit null did not clear lower-layer rotation");
      config = hm::config::ResolveProgramConfiguration(
          baseline, YAML::Load(lower), YAML::Load("stitching: {post_stitch_rotate_degrees: null}"), native, {video});
      Check(
          config.ok() && hm::program::ValidateAmdProgramAdmission(*config).ok(),
          "Game null did not clear user rotation");
    }
    Check(
        !check({video, "stitching.post_stitch_rotate_degrees=null,pipeline.hmstitcher.post-stitch-rotate-degrees=90"})
             .ok(),
        "Canonical null cleared same-layer native rotation");
    Check(
        absl::IsInvalidArgument(check({video, "stitching.post_stitch_rotate_degrees=.nan"})),
        "Nonfinite rotation accepted");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
