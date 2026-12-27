#include "hstream/src/libs/common/OutputLabel.h"

#include <array>
#include <iostream>
#include <vector>

int main() {
  using namespace hm::output_label;
  try {
    if (Normalize("  camera  trial-2 ") != "camera_trial_2" || Normalize(" ") != "" || Normalize("1 2") != "1_2" ||
        Normalize("2nd") != "2nd")
      throw std::runtime_error("label normalization differs");
    // A number alone is refused: behind one dash it would read as the run's.
    for (const auto& bad : std::vector<std::string>{
             "../escape", "a/b", "a\\b", "a\nb", "é", "--", std::string(65, 'a'), "2", "007", " 12 ", "-3-"}) {
      bool rejected = false;
      try {
        Normalize(bad);
      } catch (const std::invalid_argument&) {
        rejected = true;
      }
      if (!rejected)
        throw std::runtime_error("unsafe label accepted");
    }
    // A working path takes the label once, ahead of its number, and behind `-with-audio` wherever that stands. A
    // label of another run is not known by its form: it stays part of the name.
    for (const auto& [source, label, expected] : std::vector<std::array<std::string, 3>>{
             {"game.mp4", "trial", "game-trial.mp4"},
             {"game-trial.mp4", "trial", "game-trial.mp4"},
             {"/tmp/game-17.mp4", "trial", "/tmp/game-trial-17.mp4"},
             {"/tmp/game-trial-17.mp4", "trial", "/tmp/game-trial-17.mp4"},
             {"x-trial-with-audio.mp4", "trial", "x-with-audio-trial.mp4"},
             {"x-with-audio-trial.mp4", "trial", "x-with-audio-trial.mp4"},
             {"x-with-audio-7.mkv", "trial", "x-with-audio-trial-7.mkv"},
             {"x-with-audio.mp4", "audio", "x-with-audio-audio.mp4"},
             {"x-with-audio-audio.mp4", "audio", "x-with-audio-audio.mp4"},
             {"game-old.mp4", "trial", "game-old-trial.mp4"},
             {"game--old.mp4", "trial", "game--old-trial.mp4"},
             {"game.mp4", " ", "game.mp4"}})
      if (WorkingPath(source, label) != expected)
        throw std::runtime_error("label placement or idempotence differs: " + source + " with " + label);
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
    // The label's part of a published name: one dash before a run's own label and before a planned run's. So a
    // run that did not plan and was given the word as its label is named as a planned one.
    if (Published("", false) != "" || Published(" ", false) != "" ||
        Published("camera trial-2", false) != "-camera_trial_2" || Published("lookahead", false) != "-lookahead" ||
        Published("", true) != "-lookahead" || Published("camera trial-2", true) != "-lookahead_camera_trial_2" ||
        Published("lookahead", true) != "-lookahead" || Published("lookahead trial", true) != "-lookahead_trial" ||
        Published(std::string(64, 'a'), true) != "-lookahead_" + std::string(64, 'a'))
      throw std::runtime_error("a label's part of a published name differs");
    // The pattern a reader takes that part by: a dash and one word that is not a number.
    const std::regex part(std::string("^") + kPublishedPattern + "$");
    for (const std::string form :
         {"-camera_trial_2",
          "-lookahead",
          "-lookahead_camera_trial_2",
          "-Lookahead",
          "-a",
          "-2nd",
          "-1_2",
          "-x9",
          "-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"})
      if (!std::regex_match(form, part))
        throw std::runtime_error("a published label is not read: " + form);
    for (const std::string form :
         {"",
          "-",
          "--",
          "--camera_trial_2",
          "--lookahead",
          "---lookahead",
          "-17",
          "-007",
          "-camera-trial",
          "-lookahead-2",
          "-a b",
          "-a.b",
          "lookahead",
          "_lookahead"})
      if (std::regex_match(form, part))
        throw std::runtime_error("something else is read as a published label: " + form);
    // What `Normalize` gives is what the pattern reads, and a number it would refuse is not read as a label.
    for (const std::string text : {"camera trial-2", "2nd", "1 2", "a", "Lookahead", "lookahead trial 2"})
      if (!std::regex_match("-" + Normalize(text), part))
        throw std::runtime_error("a label that is written is not read: " + text);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
