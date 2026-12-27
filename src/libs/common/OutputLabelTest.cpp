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
    // The label's part of a published name: two dashes before a run's own label, and one before a planned run's.
    // A label that a run which did not plan was given keeps its two dashes, the word included.
    if (Published("", false) != "" || Published(" ", false) != "" ||
        Published("camera trial-2", false) != "--camera_trial_2" || Published("lookahead", false) != "--lookahead" ||
        Published("", true) != "-lookahead" || Published("camera trial-2", true) != "-lookahead_camera_trial_2" ||
        Published("lookahead", true) != "-lookahead" || Published("lookahead trial", true) != "-lookahead_trial")
      throw std::runtime_error("a label's part of a published name differs");
    // The pattern a reader takes that part by: each form above, and nothing else behind one dash.
    const std::regex part(std::string("^") + kPublishedPattern + "$");
    for (const std::string form :
         {"--camera_trial_2",
          "--lookahead",
          "--2",
          "-lookahead",
          "-lookahead_camera_trial_2",
          "-lookahead_Trial_2",
          "-lookahead_2"})
      if (!std::regex_match(form, part))
        throw std::runtime_error("a published label is not read: " + form);
    for (const std::string form :
         {"",
          "-",
          "--",
          "-camera_trial_2",
          "-lookaheads",
          "-lookahead_",
          "-Lookahead",
          "-lookahead-2",
          "--camera-trial",
          "---lookahead",
          "-17",
          "lookahead"})
      if (std::regex_match(form, part))
        throw std::runtime_error("something else is read as a published label: " + form);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
