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
    Check(
        check({video, "telemetry.reuse.mode=detections,pipeline.primary-gie.enable=0"}).ok(),
        "Historical detections must not require a live detector");
    Check(
        check(
            {video,
             "telemetry.reuse.mode=tracks,pipeline.primary-gie.enable=0,pipeline.tracker.enable=0,pipeline.tracker.reid-enable=1"})
            .ok(),
        "Historical tracks must bypass live tracker and ReID admission");
    Check(
        !check({video, "telemetry.reuse.mode=detections,pipeline.tracker.reid-enable=1"}).ok(),
        "Fresh AMD tracking must still reject unsupported ReID");
    for (const auto* unsupported :
         {"pipeline.tracker.enable=0",
          "pipeline.player-analytics.pose.enable=true",
          "plot.plot_individual_player_tracking=true",
          "pipeline.primary-gie.interval=1",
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
          "pipeline.ds-playtracker.private-properties.rink-camera-enable=true",
          "rink.camera.look_ahead.enabled=true"})
      Check(!check({video, unsupported}).ok(), std::string("Unsupported request accepted: ") + unsupported);
    // A managed launch may turn off capture over a saved recording directory.
    // The launcher resolves that choice before it selects the graph.
    const std::vector<std::string> names = {
        "telemetry-db-dir", "telemetry-csv-dir", "telemetry_db_dir", "telemetry_csv_dir"};
    const std::vector<std::string> places = {
        "pipeline.ds-playtracker.private-properties.",
        "pipeline.ds-playtracker.",
        "pipeline.ds-playtracker.properties."};
    for (const auto& name : names) {
      Check(check({video, places[0] + name + "=/tmp/log", "hstream_ui.job.capture_telemetry=false"}).ok(),
            "Disabled capture rejected a saved recording directory: " + name);
      for (const auto& elsewhere : {places[1], places[2]})
        Check(absl::IsInvalidArgument(check({video, elsewhere + name + "=/tmp/log"})),
              "Accepted a telemetry directory outside the play tracker's private settings: " + name);
    }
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
    // The look-ahead camera is refused by name on either runner: neither plans one.
    {
      const auto planned = recording("rink.camera.look_ahead.enabled=true");
      Check(
          !planned.ok() && planned.message().find("look-ahead camera") != std::string::npos &&
              planned.message().find("rink.camera.look_ahead.enabled") != std::string::npos,
          "The look-ahead camera was admitted, or refused without its name: " + planned.ToString());
      Check(recording("rink.camera.look_ahead.enabled=false").ok(), "A launch that follows the play was refused");
    }
    {
      auto config = hm::config::ResolveProgramConfiguration(
          baseline, YAML::Node(YAML::NodeType::Map), YAML::Node(YAML::NodeType::Map), native, {video, framing});
      Check(config.ok(), config.status().ToString());
      for (const bool records : {false, true}) {
        const auto admitted = hm::program::ValidateAmdProgramAdmission(*config, records, true);
        Check(admitted.ok(), "A runner that frames by the rink map refused rink framing: " + admitted.ToString());
      }
    }
    // The detector's interval is admitted by the runner whose detector can pass frames by, and by that alone.
    // Zero is every frame, which either runner reads. A negative interval is refused by both.
    {
      const auto interval = [&](const char* value, bool detects) {
        auto config = hm::config::ResolveProgramConfiguration(
            baseline,
            YAML::Node(YAML::NodeType::Map),
            YAML::Node(YAML::NodeType::Map),
            native,
            {video, std::string("pipeline.primary-gie.interval=") + value});
        Check(config.ok(), config.status().ToString());
        return hm::program::ValidateAmdProgramAdmission(*config, true, true, true, detects);
      };
      Check(interval("0", false).ok() && interval("0", true).ok(), "An interval of zero was refused");
      Check(interval("1", true).ok() && interval("3", true).ok(), "A runner that passes frames by refused an interval");
      Check(
          absl::IsUnimplemented(interval("1", false)),
          "A runner that records, frames and draws, and reads every frame, admitted an interval");
      for (const bool detects : {false, true})
        Check(absl::IsInvalidArgument(interval("-1", detects)), "A negative interval was admitted");
      Check(absl::IsInvalidArgument(interval("often", true)), "An interval that is no number was admitted");
      // A track that missed a detection waits `interval + 1` frames for the next one, so an interval
      // past the frames it may wait is refused. The bound comes from the configuration, not from a
      // number written here, so the baseline can change it without turning this red.
      const auto with_budget = [&](const char* value, const char* frames) {
        auto user = YAML::Node(YAML::NodeType::Map);
        user["runtime"]["amd"]["tracker"]["keep_lost_frames"] = frames;
        auto config = hm::config::ResolveProgramConfiguration(
            baseline,
            user,
            YAML::Node(YAML::NodeType::Map),
            native,
            {video, std::string("pipeline.primary-gie.interval=") + value});
        Check(config.ok(), config.status().ToString());
        return hm::program::ValidateAmdProgramAdmission(*config, true, true, true, true);
      };
      Check(with_budget("100", "120").ok(), "A game that keeps a track longer refused an interval it allows");
      // A track the detector misses waits `interval + 1` frames, so the budget must be more than the
      // interval, not equal to it: at equality the track is erased before the next detection.
      Check(with_budget("29", "30").ok(), "An interval one inside the budget was refused");
      Check(absl::IsInvalidArgument(with_budget("30", "30")), "An interval equal to the budget was admitted");
      Check(absl::IsInvalidArgument(with_budget("31", "30")), "An interval past the budget was admitted");
      Check(
          absl::IsInvalidArgument(with_budget("10", "5")),
          "A game that keeps a track briefly admitted a long interval");
      // Zero is every frame, which no budget bounds: a negative or absent one must not refuse it.
      Check(with_budget("0", "-1").ok(), "A negative budget refused reading every frame");
      {
        auto user = YAML::Node(YAML::NodeType::Map);
        user["runtime"]["amd"]["tracker"]["keep_lost_frames"] = YAML::Node(YAML::NodeType::Null);
        auto config = hm::config::ResolveProgramConfiguration(
            baseline, user, YAML::Node(YAML::NodeType::Map), native, {video, "pipeline.primary-gie.interval=1"});
        Check(config.ok(), config.status().ToString());
        Check(
            absl::IsInvalidArgument(hm::program::ValidateAmdProgramAdmission(*config, true, true, true, true)),
            "An interval was admitted with no budget to check it against");
      }
      // Two crops of one frame in one batch leave no room to pass frames by. The detector refuses the
      // pair when it is built; admission refuses it before the GPU is touched.
      const auto tiled = [&](const char* value) {
        auto config = hm::config::ResolveProgramConfiguration(
            baseline,
            YAML::Node(YAML::NodeType::Map),
            YAML::Node(YAML::NodeType::Map),
            native,
            {video,
             std::string("pipeline.primary-gie.interval=") + value,
             "pipeline.primary-gie.tiled-inference.enable=1"});
        Check(config.ok(), config.status().ToString());
        return hm::program::ValidateAmdProgramAdmission(*config, true, true, true, true);
      };
      Check(tiled("0").ok(), "Tiled inference on every frame was refused");
      Check(absl::IsInvalidArgument(tiled("2")), "Tiled inference with an interval was admitted");
      // A tiled setting neither the detector nor this check can read is refused here, not dropped.
      for (const auto* malformed :
           {"pipeline.primary-gie.tiled-inference.enable=2", "pipeline.primary-gie.tiled-inference.overlap=9"}) {
        auto config = hm::config::ResolveProgramConfiguration(
            baseline,
            YAML::Node(YAML::NodeType::Map),
            YAML::Node(YAML::NodeType::Map),
            native,
            {video, "pipeline.primary-gie.interval=2", malformed});
        Check(config.ok(), config.status().ToString());
        Check(
            !hm::program::ValidateAmdProgramAdmission(*config, true, true, true, true).ok(),
            std::string("A tiled setting that cannot be read was admitted: ") + malformed);
      }
    }
    // The drawing switches are admitted by the runner whose cropper and play tracker take them, and by that
    // alone: recording telemetry and framing by the rink map do not admit them.
    const auto admit =
        [&](const std::string& option, bool draws, const YAML::Node& user = YAML::Node(YAML::NodeType::Map)) {
          auto config = hm::config::ResolveProgramConfiguration(
              baseline, user, YAML::Node(YAML::NodeType::Map), native, {video, option});
          Check(config.ok(), config.status().ToString());
          return hm::program::ValidateAmdProgramAdmission(*config, true, true, draws);
        };
    for (const auto* drawing :
         {"plot.debug_play_tracker=true",
          "plot.plot_moving_boxes=true",
          "plot.plot_individual_player_tracking=true",
          "pipeline.hmplaycropper.plot-play-tracking=1",
          "pipeline.ds-playtracker.draw=1",
          "pipeline.hmplaycropper.plot-player-tracking=1",
          "pipeline.hmplaycropper.private-properties.plot-play-tracking=1",
          "pipeline.ds-playtracker.private-properties.draw=1"}) {
      Check(admit(drawing, true).ok(), std::string("A runner that draws refused ") + drawing);
      const auto status = admit(drawing, false);
      Check(
          absl::IsUnimplemented(status) && status.message().find("diagnostic drawing: pipeline.") != std::string::npos,
          std::string("A runner that records and frames, and does not draw, admitted ") + drawing + ": " +
              status.ToString());
    }
    // A setting the drawing resolver refuses is refused for either runner, on or off.
    for (const auto* misplaced :
         {"pipeline.hmplaycropper.properties.plot-player-tracking=0",
          "pipeline.ds-playtracker.properties.draw=1",
          "pipeline.hmplaycropper.plot_play_tracking=0",
          "pipeline.hmplaycropper.private-properties.plot-player-tracking=2"})
      for (const bool draws : {false, true})
        Check(
            absl::IsInvalidArgument(admit(misplaced, draws)),
            std::string("A drawing setting the resolver refuses was admitted: ") + misplaced);
    // Five canonical switches ask for drawing that no native code makes. Either runner refuses one that is on.
    for (const auto* unread :
         {"plot.plot_boundaries=true",
          "plot.plot_all_detections=true",
          "plot.plot_trajectories=true",
          "plot.plot_speed=true",
          "plot.plot_ice_mask=true"})
      for (const bool draws : {false, true}) {
        const auto status = admit(unread, draws);
        Check(
            absl::IsUnimplemented(status) && status.message().find("diagnostic overlays") != std::string::npos,
            std::string("A switch no native code reads was admitted: ") + unread + ": " + status.ToString());
      }
    {
      // The element reads a private property after its own key. One that turns the boxes off wins over a
      // canonical switch from a higher layer, so a runner that does not draw has nothing to refuse.
      YAML::Node user;
      user["pipeline"]["hmplaycropper"]["private-properties"]["plot-player-tracking"] = 0;
      Check(
          admit("plot.plot_individual_player_tracking=true", false, user).ok(),
          "A private property that turns the players' boxes off did not win");
    }
    // The NVIDIA application lets a typed private string replace the cropper's whole private map, the drawing
    // switches with it. A runner that draws reads no such string and refuses the key by name, whatever it
    // holds. A runner that does not draw leaves the key alone, as before.
    for (const auto* spelled : {"plugin-private-config", "plugin_private_config"})
      for (const auto* held : {"plot-player-tracking=1", ""}) {
        YAML::Node user;
        user["pipeline"]["hmplaycropper"]["properties"][spelled] = held;
        const auto status = admit("pipeline.hmaudio.enable=0", true, user);
        Check(
            absl::IsUnimplemented(status) &&
                status.message().find(std::string("pipeline.hmplaycropper.properties.") + spelled) != std::string::npos,
            std::string(
                "A runner that draws accepted the cropper's typed private string, or refused it without its "
                "name: ") +
                spelled + ": " + status.ToString());
        Check(
            admit("pipeline.hmaudio.enable=0", false, user).ok(),
            std::string("A runner that does not draw refused the cropper's typed private string: ") + spelled);
      }
    {
      // A key that is there without a value is one too: the NVIDIA application applies it all the same.
      YAML::Node user;
      user["pipeline"]["hmplaycropper"]["properties"]["plugin-private-config"] = YAML::Node();
      const auto status = admit("pipeline.hmaudio.enable=0", true, user);
      Check(
          absl::IsUnimplemented(status) &&
              status.message().find("pipeline.hmplaycropper.properties.plugin-private-config") != std::string::npos,
          "A runner that draws accepted the cropper's typed private string without a value: " + status.ToString());
    }
    // The cropper takes a mask of layers in place of its players' switch. A runner that draws hands the
    // cropper the switch alone, so it refuses the mask at launch by name, in either group of the cropper's
    // properties and in either spelling. A runner that does not draw leaves it alone.
    for (const auto* group : {"properties", "private-properties"})
      for (const auto* spelled : {"player-drawing-layers", "player_drawing_layers", "player-overlay-layers"}) {
        YAML::Node user;
        user["pipeline"]["hmplaycropper"][group][spelled] = 0;
        const auto status = admit("plot.plot_individual_player_tracking=true", true, user);
        Check(
            absl::IsUnimplemented(status) &&
                status.message().find(std::string("pipeline.hmplaycropper.") + group + "." + spelled) !=
                    std::string::npos,
            std::string("A runner that draws took a mask of layers at launch, or refused it without its name: ") +
                group + "." + spelled + ": " + status.ToString());
        Check(
            admit("pipeline.hmaudio.enable=0", false, user).ok(),
            std::string("A runner that does not draw refused a mask of layers: ") + group + "." + spelled);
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
    // A stitched output rotated after stitching is admitted by the runner whose stitcher is the shared element,
    // and by that alone, under each spelling that runner reads its angle from.
    const auto rotated = [&](const std::string& option, bool rotates) {
      auto config = hm::config::ResolveProgramConfiguration(
          baseline, YAML::Node(YAML::NodeType::Map), YAML::Node(YAML::NodeType::Map), native, {video, option});
      Check(config.ok(), config.status().ToString());
      return hm::program::ValidateAmdProgramAdmission(*config, false, false, false, false, rotates);
    };
    for (const auto* read :
         {"stitching.post_stitch_rotate_degrees=2.5",
          "stitching.stitch_rotate_degrees=-90",
          "stitching.stitch-rotate-degrees=3",
          "game.stitching.post_stitch_rotate_degrees=3",
          "game.stitching.stitch_rotate_degrees=90",
          "game.stitching.stitch-rotate-degrees=3",
          "pipeline.hmstitcher.post_stitch_rotate_degrees=90",
          "pipeline.hmstitcher.post-stitch-rotate-degrees=90",
          "stitching.post_stitch_rotate_degrees=null,pipeline.hmstitcher.post-stitch-rotate-degrees=90",
          // What `--stitch-rotate-degrees` becomes.
          "stitching.post_stitch_rotate_degrees=7.500000,pipeline.hmstitcher.post-stitch-rotate-degrees=7.500000"}) {
      const auto shared = rotated(read, true);
      Check(
          shared.ok(),
          std::string("The shared stitcher's runner refused a rotation: ") + read + ": " + shared.ToString());
      Check(
          absl::IsUnimplemented(rotated(read, false)),
          std::string("A runner with its own stitch stage admitted a rotation: ") + read);
    }
    // The runner builds its stitcher's settings itself and does not read the rotation from the stitcher's
    // property maps. The element takes four keys as this setting under `private-properties` and one typed
    // property under `properties`, and the NVIDIA application hands it each. An angle asked for under any
    // key of either map that is not the one the stitcher is given would be dropped, so it is refused for
    // either runner, with the setting to use: alone, beside a read spelling, and where it says zero beside a
    // read one that rotates.
    for (const auto* map : {"properties", "private-properties"})
      for (const auto* key :
           {"post-stitch-rotate-degrees", "post_stitch_rotate_degrees", "stitch-rotate-degrees", "stitch_rotate_degrees"}) {
        const std::string path = std::string("pipeline.hmstitcher.") + map + "." + key;
        for (const auto& unread :
             {path + "=90",
              "stitching.post_stitch_rotate_degrees=3," + path + "=90",
              "stitching.post_stitch_rotate_degrees=3," + path + "=0"})
          for (const bool rotates : {false, true}) {
            const auto status = rotated(unread, rotates);
            Check(
                absl::IsInvalidArgument(status) &&
                    status.message().find("stitching.post_stitch_rotate_degrees") != std::string::npos,
                std::string(
                    "A rotation the stitcher would not be given was admitted, or refused without the setting to "
                    "use: ") +
                    unread + ": " + status.ToString());
          }
      }
    // The same angle there as where it is read asks for nothing else, and zero is no rotation under any spelling.
    Check(
        rotated(
            "stitching.post_stitch_rotate_degrees=90,pipeline.hmstitcher.private-properties.post-stitch-rotate-degrees=90",
            true)
            .ok(),
        "A property that repeats the angle the stitcher is given was refused");
    for (const auto* none :
         {"stitching.post_stitch_rotate_degrees=0",
          "stitching.post_stitch_rotate_degrees=-0.0",
          "pipeline.hmstitcher.private-properties.post-stitch-rotate-degrees=0",
          "pipeline.hmstitcher.private-properties.stitch_rotate_degrees=0",
          "pipeline.hmstitcher.properties.post_stitch_rotate_degrees=0"})
      for (const bool rotates : {false, true})
        Check(rotated(none, rotates).ok(), std::string("A rotation of zero was refused: ") + none);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
