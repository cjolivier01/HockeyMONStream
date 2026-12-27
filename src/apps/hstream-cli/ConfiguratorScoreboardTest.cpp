#include "hstream/src/gst-plugins/testutils/GstPluginTestHarness.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "src/apps/hstream-cli/configurator.h"
#include "src/apps/hstream-cli/deepstream_app.h"

#include <fstream>
#include <memory>

GST_DEBUG_CATEGORY(NVDS_APP);

namespace hm {
struct ConfiguratorTestAccess {
  static void Enable(Configurator& value, bool live = false) {
    value.config_["rink"]["scoreboard"]["camera"]["enabled"] = true;
    value.config_["rink"]["scoreboard"]["camera"]["uri"] =
        live ? YAML::Node("rtsp://scoreboard/live") : YAML::Node(YAML::NodeType::Null);
  }
  static void PanoramicReadings(Configurator& value) {
    value.config_["rink"]["scoreboard"]["camera"]["enabled"] = false;
    value.scoreboard_readings_enabled_ = true;
  }
  static absl::Status Rates(
      Configurator& value,
      const std::vector<std::string>& left,
      const std::vector<std::string>& right,
      YAML::Node& pipeline) {
    size_t width = 0, height = 0, area = 0;
    return value.apply_frame_offsets_and_sizes(
        left, right, YAML::Load("{left: 0, right: 0}"), width, height, area, pipeline);
  }
  // What a launch decides about its scoreboard, for a graph that has a play cropper or one that has none.
  static absl::Status DecideScoreboard(Configurator& value, bool cropper = true) {
    YAML::Node pipeline = YAML::Load(cropper ? "{hmplaycropper: {}}" : "{hmstitcher: {}}");
    return value.apply_scoreboard_perspective(pipeline);
  }
};
} // namespace hm

namespace {
// Which launches keep a scoreboard timeline, where and how much of it: a launch of a game that reads a board, with
// rink.scoreboard.readings.record, which the baseline has on, in the game's working output or in a managed run's
// own directory.
void CheckScoreboardTimeline() {
  using hm::media::test::Check;
  namespace fs = std::filesystem;
  hm::media::test::Directory directory;
  // The games, the account's settings and the working output are the test's own.
  const fs::path games = directory.path / "games", home = directory.path / "home", work = directory.path / "work";
  const fs::path game = games / "timeline-game";
  fs::create_directories(game);
  fs::create_directories(home);
  Check(
      g_setenv("HM_GAME_DIR", games.c_str(), TRUE) && g_setenv("HM_OUTPUT_WORK_DIR", work.c_str(), TRUE) &&
          g_setenv("HOME", home.c_str(), TRUE) && g_setenv("XDG_CONFIG_HOME", (home / "config").c_str(), TRUE) &&
          g_setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", TRUE),
      "Cannot set the launch's environment");
  g_unsetenv("HSTREAM_JOB_MANIFEST");
  // A reading layout: with one, a launch reads the board.
  const fs::path layout = directory.path / "layout.json";
  std::ofstream(layout) << R"({"schema":"hstream-scoreboard-layout-v1","name":"Test Arena","size":[60,40],"fields":{
"home_score":{"number":{"digits":[[1,1,7,11],[10,1,7,11]]}},
"away_penalty_2_clock":{"m:ss":{"digits":[[10,1,7,11],[20,1,7,11],[30,1,7,11]],"dots":[[18,2,1,2],[18,7,1,2]]}}
}})";
  const auto root = hm::baseline_config::resolve_root();
  Check(root.ok(), root.status().ToString());

  // A setting as --options gives it, and the decision made from the settings so far.
  const auto set = [](hm::Configurator& configurator, const char* key, const std::string& value) {
    const auto status = configurator.apply_config_item(std::string("rink.scoreboard.readings.") + key, value);
    Check(status.ok(), status.ToString());
  };
  const auto decide = [](hm::Configurator& configurator, bool cropper = true) {
    const auto status = hm::ConfiguratorTestAccess::DecideScoreboard(configurator, cropper);
    Check(status.ok(), status.ToString());
  };
  const auto keeps_none = [](const hm::Configurator& configurator) {
    return configurator.scoreboard_timeline_directory().empty() && configurator.scoreboard_timeline_bytes() == 0;
  };

  hm::Configurator configurator("timeline-game", root->string(), -1);
  Check(configurator.configure().ok(), "Cannot load the launch's configuration");
  // The baseline keeps a run's readings, and reads no board without a rink's layout: there are no readings to
  // keep, and the launch keeps no timeline.
  decide(configurator);
  Check(keeps_none(configurator), "A launch that reads no board keeps a scoreboard timeline");
  // A layout, with the baseline's key: the game's working output, and the baseline's limit.
  set(configurator, "layout", layout.string());
  decide(configurator);
  Check(
      configurator.scoreboard_timeline_directory() == work / "timeline-game",
      "A launch that reads a board does not keep the baseline's timeline in the game's working output: " +
          configurator.scoreboard_timeline_directory().string());
  Check(
      configurator.scoreboard_timeline_bytes() == 67108864,
      "A launch that keeps the baseline's timeline does not have the baseline's size limit");
  // The limit the configuration gives.
  set(configurator, "record_max_bytes", "2048");
  decide(configurator);
  Check(configurator.scoreboard_timeline_bytes() == 2048, "A launch that keeps a timeline lost its size limit");
  // A working output that is the game's own directory is confined to the game's private state, as its other
  // working files are.
  Check(g_setenv("HM_OUTPUT_WORK_DIR", games.c_str(), TRUE), "Cannot move the working output");
  decide(configurator);
  Check(
      configurator.scoreboard_timeline_directory() == game / "_hockeymon" / "work",
      "A timeline in the game's own directory is not confined to its private state: " +
          configurator.scoreboard_timeline_directory().string());
  Check(g_setenv("HM_OUTPUT_WORK_DIR", work.c_str(), TRUE), "Cannot move the working output back");
  // A managed run keeps it in the run's own directory, beside its manifest.
  const fs::path run = directory.path / "run";
  Check(g_setenv("HSTREAM_JOB_MANIFEST", (run / "run.yaml").c_str(), TRUE), "Cannot name a managed run");
  decide(configurator);
  Check(
      configurator.scoreboard_timeline_directory() == run && configurator.scoreboard_timeline_bytes() == 2048,
      "A managed launch does not name its run's directory for the timeline: " +
          configurator.scoreboard_timeline_directory().string());
  g_unsetenv("HSTREAM_JOB_MANIFEST");
  // A graph without a play cropper has nothing that posts readings: the decision before it does not stand.
  decide(configurator, false);
  Check(keeps_none(configurator), "A graph without a play cropper keeps a scoreboard timeline");
  decide(configurator);
  Check(
      configurator.scoreboard_timeline_directory() == work / "timeline-game",
      "The launch's graph with a cropper does not keep the timeline again");
  // With the key off the launch keeps none, whatever was decided before, and with it on again it keeps one.
  set(configurator, "record", "false");
  decide(configurator);
  Check(keeps_none(configurator), "A launch without rink.scoreboard.readings.record keeps a scoreboard timeline");
  set(configurator, "record", "true");
  decide(configurator);
  Check(
      configurator.scoreboard_timeline_directory() == work / "timeline-game",
      "A launch with rink.scoreboard.readings.record set again keeps no scoreboard timeline");
  // A launch of no game has no game's working output to keep a timeline in.
  hm::Configurator nameless("", root->string(), -1);
  Check(nameless.configure().ok(), "Cannot load the configuration of a launch without a game");
  set(nameless, "layout", layout.string());
  set(nameless, "record", "true");
  decide(nameless);
  Check(keeps_none(nameless), "A launch without a game keeps a scoreboard timeline");
}
} // namespace

int main() {
  using hm::media::test::Check;
  gst_init(nullptr, nullptr);
  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);
  try {
    Check(
        hm::gst::test::load_plugin_from_runfiles("src/gst-plugins/gst-videoprep/libnvdsgst_videoprep.so"),
        "Cannot load cropper plugin");
    hm::media::test::Directory directory;
    for (const int fps : {30, 60})
      hm::media::test::Ffmpeg(
          {"-f",
           "lavfi",
           "-i",
           "testsrc2=s=384x192:r=" + std::to_string(fps) + ":d=0.2",
           "-c:v",
           "libx264",
           (directory.path / (std::to_string(fps) + ".mp4")).string()});
    hm::Configurator configurator("scoreboard-clock", "configs", -1);
    for (const bool live : {false, true}) {
      hm::ConfiguratorTestAccess::Enable(configurator, live);
      auto pipeline = std::make_unique<NvDsPipeline>();
      auto config = std::make_unique<NvDsConfig>();
      const auto status = configurator.prepare_initial_pipeline_position(*pipeline, *config, 0);
      Check(status.ok(), "A stage without a scoreboard compositor must ignore scoreboard clock setup");
    }
    hm::ConfiguratorTestAccess::Enable(configurator);
    for (int count : {1, 2}) {
      // Use a saved panorama alone for the single-file case.
      if (count == 1)
        hm::ConfiguratorTestAccess::PanoramicReadings(configurator);
      else
        hm::ConfiguratorTestAccess::Enable(configurator);
      for (const bool mixed : {false, true}) {
        if (count == 1 && mixed)
          continue;
        auto pipeline = std::make_unique<NvDsPipeline>();
        auto config = std::make_unique<NvDsConfig>();
        auto* cropper = gst_element_factory_make("playcropper", nullptr);
        Check(cropper, "Cannot create cropper");
        pipeline->common_elements.hmplaycropper_bin.playcropper = cropper;
        const auto left = directory.path / "60.mp4";
        const auto right = directory.path / (mixed ? "30.mp4" : "60.mp4");
        gchar* uri = g_filename_to_uri(left.c_str(), nullptr, nullptr);
        config->multi_source_config[0].uri = uri;
        if (count == 2) {
          YAML::Node materialized;
          const auto status =
              hm::ConfiguratorTestAccess::Rates(configurator, {left.string()}, {right.string()}, materialized);
          Check(status.ok(), status.ToString());
          for (int index = 0; index < count; ++index) {
            auto source = materialized["source" + std::to_string(index)];
            config->multi_source_config[index].camera_fps_n = source["camera-fps-n"].as<int>();
            config->multi_source_config[index].camera_fps_d = source["camera-fps-d"].as<int>();
          }
        }
        // Before preroll, the single-source case deliberately has no decoded
        // caps or injected rate; the equal-rate pair uses normal preparation.
        const auto status = configurator.prepare_initial_pipeline_position(*pipeline, *config, 0);
        Check(status.ok(), status.ToString());
        gchar* properties = nullptr;
        g_object_get(cropper, "plugin-private-config", &properties, nullptr);
        Check(
            properties &&
                std::string(properties).find(mixed ? "timeline=0,30,1" : "timeline=0,60,1") != std::string::npos,
            "Initial scoreboard clock did not follow the game cameras");
        g_free(properties);
        g_free(uri);
        gst_object_unref(cropper);
      }
    }
    CheckScoreboardTimeline();
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
