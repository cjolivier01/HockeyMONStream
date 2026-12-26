// Plans the Program camera over a recorded run and prints it, for measuring a plan against the recorded camera
// without rendering: `look_ahead_camera_plan DATABASE GAME_ID [RUN_ID] > plan.csv`. The database is read where it
// lies, beside the game's recordings, as a Program run that reuses it would read it, and the plan is made with the
// bundled baseline's settings: a run's own configuration can set others. A database of more than one run needs
// the run named. One line for each recorded frame: its number, and the planned frame's left, top, width and
// height, empty for a frame without a play target.
#include <filesystem>
#include <iostream>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/recording/TelemetryReplay.h"
#include "hstream/src/libs/tracking/LookAheadCamera.h"

int main(int argc, char** argv) {
  if (argc != 3 && argc != 4) {
    std::cerr << "Usage: look_ahead_camera_plan DATABASE GAME_ID [RUN_ID]\n";
    return 2;
  }
  try {
    const std::filesystem::path database(argv[1]);
    const auto baseline = hm::baseline_config::load();
    if (!baseline.ok())
      throw std::runtime_error(baseline.status().ToString());
    const auto settings = hm::tracking::ResolveLookAheadSettings(baseline->values);
    if (!settings.ok())
      throw std::runtime_error(settings.status().ToString());
    // The recording's own archived configuration stands for the launch's: the camera files must be the ones it
    // was captured from.
    YAML::Node archive;
    std::string run = argc == 4 ? argv[3] : "";
    {
      hm::recording::Database db(database.string());
      hm::recording::Statement config(
          db.get(),
          "SELECT run_id,artifact_contents FROM config_events WHERE kind='run-configuration' AND (?='' OR run_id=?) "
          "ORDER BY run_id");
      config.Bind(1, run);
      config.Bind(2, run);
      if (!config.Next())
        throw std::runtime_error("recording has no archived launch configuration" + (run.empty() ? "" : " of " + run));
      run = config.Text(0);
      archive = YAML::Load(config.Text(1));
      while (config.Next())
        if (config.Text(0) != run)
          throw std::runtime_error("the database holds more than one run: name the run to plan");
    }
    auto replay = hm::recording::TelemetryReplay::Open(
        {{hm::recording::ReplayMode::kTracks, database.filename().string(), run},
         database.parent_path(),
         argv[2],
         archive["resolved"],
         archive["launch"]["start-time-ns"].as<uint64_t>(),
         {}});
    if (!replay.ok())
      throw std::runtime_error(replay.status().ToString());
    const auto planned = (*replay)->PlanCamera(*settings);
    if (!planned.ok())
      throw std::runtime_error(planned.ToString());
    const auto plan = (*replay)->camera_plan();
    std::cout.precision(9);
    std::cout << "frame,left,top,width,height\n";
    for (size_t i = 0; i < plan.size(); ++i) {
      std::cout << i;
      if (plan[i])
        std::cout << ',' << plan[i]->left << ',' << plan[i]->top << ',' << plan[i]->width << ',' << plan[i]->height;
      else
        std::cout << ",,,,";
      std::cout << '\n';
    }
    return std::cout.good() ? 0 : 1;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
