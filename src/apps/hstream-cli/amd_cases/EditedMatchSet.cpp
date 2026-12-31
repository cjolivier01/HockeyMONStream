// amd_edited_match_set SOURCE DESTINATION
//
// An edited match set made without the desktop, for the calibration's cases (AmdCalibrationCases.py): what
// the match editor's Save makes of a solved game's automatic matches (StitchingExperimentBackend.cpp,
// CreateEditedStitchingExperimentWorkspace), with the stitching library's own reader and writer.
//
// SOURCE is a game whose saved calibration names the snapshot of its automatic matches
// (`hstream_ui.stitching_calibration.match_snapshot`, kept where a solve is asked for its inspection).
// The set is loaded with its images verified; the last match is taken out of every frame pair that has more
// than sixteen, as an operator removes one; the result is published into SOURCE as an edited set of that
// snapshot, sharing its input bundle; and the edited set is copied with its inputs into DESTINATION, the game
// that is solved from it. Prints the edited set's fingerprint, which DESTINATION's settings then name
// (`stitching.manual_control_points`).
#include <filesystem>
#include <iostream>
#include <string>

#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/stitching/CalibrationMatches.h"
#include "yaml-cpp/yaml.h"

namespace {

int Failed(const std::string& why) {
  std::cerr << "amd_edited_match_set: " << why << "\n";
  return 1;
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::cerr << "usage: amd_edited_match_set SOURCE DESTINATION\n";
    return 2;
  }
  const std::filesystem::path source = argv[1], destination = argv[2];
  try {
    const YAML::Node settings = YAML::LoadFile(hm::game_storage::StatePath(source, "config.yaml").string());
    const YAML::Node desktop = settings["hstream_ui"];
    const YAML::Node calibration = desktop.IsDefined() && desktop.IsMap() ? desktop["stitching_calibration"] : desktop;
    const std::string snapshot = calibration.IsDefined() && calibration.IsMap()
        ? calibration["match_snapshot"].as<std::string>("")
        : std::string();
    if (snapshot.empty())
      return Failed("the game's saved calibration names no snapshot of its matches");
    const auto original = hm::stitching::LoadCalibrationMatches(source, snapshot);
    if (!original.ok())
      return Failed(std::string(original.status().message()));
    if (original->manual)
      return Failed("the game's snapshot is an edited set already");
    hm::stitching::CalibrationMatchSet edited = *original;
    edited.fingerprint.clear();
    edited.manual = true;
    edited.automatic_fingerprint = original->fingerprint;
    size_t removed = 0;
    for (auto& frame : edited.frames) {
      // A pair keeps enough matches for the solve: only one that has some to spare gives one up.
      if (frame.matches.size() > 16) {
        frame.matches.pop_back();
        ++removed;
      }
    }
    if (removed == 0)
      return Failed("no frame pair of the snapshot has a match to spare");
    const auto fingerprint = hm::stitching::PublishCalibrationMatches(source, edited);
    if (!fingerprint.ok())
      return Failed(std::string(fingerprint.status().message()));
    if (const absl::Status copied = hm::stitching::CopyCalibrationMatches(source, destination, *fingerprint);
        !copied.ok())
      return Failed(std::string(copied.message()));
    std::cout << *fingerprint << "\n";
  } catch (const std::exception& error) {
    return Failed(error.what());
  }
  return 0;
}
