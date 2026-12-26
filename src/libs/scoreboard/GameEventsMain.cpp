// Prints what a run's scoreboard timeline says happened: one JSON line for each goal and each penalty and two for
// each period, its start and its end, in the order of the game, and then one for each stretch of play. It reads the
// file and the baseline, and no video.
#include <cstdio>
#include <iostream>
#include <string>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/scoreboard/GameTimeline.h"
#include "yaml-cpp/yaml.h"

int main(int argc, char** argv) {
  if (argc != 2 || std::string(argv[1]) == "--help" || std::string(argv[1]) == "-h") {
    std::cerr << "Usage: hstream-game-events GAME_scoreboard-N.jsonl\n"
                 "Prints the goals, penalties, periods and stretches of play a scoreboard timeline holds.\n";
    return argc == 2 ? 0 : 2;
  }
  const auto baseline = hm::baseline_config::load();
  if (!baseline.ok()) {
    std::cerr << baseline.status().ToString() << "\n";
    return 1;
  }
  const auto settings = hm::scoreboard::ResolveGameEventSettings(baseline->values);
  if (!settings.ok()) {
    std::cerr << settings.status().ToString() << "\n";
    return 1;
  }
  const auto timeline = hm::scoreboard::ReadTimeline(argv[1], hm::scoreboard::kMaximumTimelineBytes);
  if (!timeline.ok()) {
    std::cerr << timeline.status().ToString() << "\n";
    return 1;
  }
  // The two names the baseline gives the generated scoreboard's teams. It has no compiled-in fallback: a name that
  // is missing, null or empty is refused by its key, as Highlights refuses it.
  const auto team_name = [&](const char* side, std::string* name) {
    try {
      const auto node = baseline->values["rink"]["scoreboard"]["teams"][side]["name"];
      if (node.IsDefined() && node.IsScalar() && !node.Scalar().empty()) {
        *name = node.Scalar();
        return true;
      }
    } catch (const YAML::Exception&) {
    }
    std::cerr << "rink.scoreboard.teams." << side << ".name of the baseline must be a team's name\n";
    return false;
  };
  std::string home, away;
  if (!team_name("home", &home) || !team_name("away", &away))
    return 1;
  const auto events = hm::scoreboard::DeriveGameEvents(*timeline, *settings);
  if (!events.ok()) {
    std::cerr << events.status().ToString() << "\n";
    return 1;
  }
  for (const auto& event : events->events)
    std::cout << hm::scoreboard::EventJsonLine(event, home, away) << "\n";
  for (const auto& play : events->play)
    std::cout << "{\"schema\":\"hstream-game-play-v1\",\"begin_ns\":" << play.begin_ns << ",\"end_ns\":" << play.end_ns
              << "}\n";
  return std::cout.good() ? 0 : 1;
}
