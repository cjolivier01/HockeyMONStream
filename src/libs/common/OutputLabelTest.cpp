#include "hstream/src/libs/common/OutputLabel.h"

#include <iostream>
#include <vector>

int main() {
  using namespace hm::output_label;
  try {
    if (Normalize("  camera  trial-2 ") != "camera_trial_2" || Normalize(" ") != "")
      throw std::runtime_error("label normalization differs");
    for (const auto& bad :
         std::vector<std::string>{"../escape", "a/b", "a\\b", "a\nb", "é", "--", std::string(65, 'a')}) {
      bool rejected = false;
      try {
        Normalize(bad);
      } catch (const std::invalid_argument&) {
        rejected = true;
      }
      if (!rejected)
        throw std::runtime_error("unsafe label accepted");
    }
    for (const auto& source : {"game.mp4", "game--old.mp4", "game--trial.mp4"})
      if (WorkingPath(source, "trial") != "game--trial.mp4")
        throw std::runtime_error("label placement or idempotence differs");
    if (WorkingPath("/tmp/game-17.mp4", "trial") != "/tmp/game--trial-17.mp4")
      throw std::runtime_error("generation must remain last");
    // A run that planned its camera: the word alone, or ahead of the run's own label, and once.
    if (Planned("") != "lookahead" || Planned(" ") != "lookahead" ||
        Planned("camera trial-2") != "lookahead_camera_trial_2" || Planned("lookahead") != "lookahead" ||
        Planned("lookahead trial") != "lookahead_trial" || Planned("Lookahead") != "lookahead_Lookahead" ||
        Planned("lookaheads") != "lookahead_lookaheads" ||
        Planned("my lookahead trial") != "lookahead_my_lookahead_trial")
      throw std::runtime_error("a planned run's label differs");
    // The run's own label keeps its 64 characters under the word, and is refused past them as without it.
    if (Planned(std::string(64, 'a')) != "lookahead_" + std::string(64, 'a'))
      throw std::runtime_error("a planned run's label must keep the run's own");
    bool refused = false;
    try {
      Planned(std::string(65, 'a'));
    } catch (const std::invalid_argument&) {
      refused = true;
    }
    if (!refused)
      throw std::runtime_error("a planned run's own label must fit like any other");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
