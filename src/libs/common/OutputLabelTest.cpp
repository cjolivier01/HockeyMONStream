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
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
