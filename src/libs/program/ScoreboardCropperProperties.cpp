#include "hstream/src/libs/program/ScoreboardCropperProperties.h"

#include <iomanip>
#include <sstream>

#include "absl/strings/escaping.h"
#include "hstream/src/libs/program/ProgramScoreboardConfig.h"

namespace hm::program {
absl::StatusOr<ScoreboardCropperProperties> ResolveScoreboardCropperProperties(
    const config::ProgramConfiguration& config,
    const std::filesystem::path& game,
    int output_width,
    int output_height) {
  const auto scoreboard = ResolveProgramScoreboardConfig(config, output_width, output_height);
  if (!scoreboard.ok())
    return scoreboard.status();
  if (!*scoreboard)
    return ScoreboardCropperProperties{";show-scoreboard=0", false, {}};
  const auto& settings = **scoreboard;
  const char* position = settings.position == scoreboard::Position::kUpperRight ? "upper-right"
      : settings.position == scoreboard::Position::kUpperCenter                 ? "upper-center"
                                                                                : "upper-left";
  std::ostringstream text;
  text << ";show-scoreboard=1;scoreboard-projected-width=" << settings.projected_width
       << ";scoreboard-projected-height=" << settings.projected_height << ";scoreboard-scale=" << settings.scale
       << ";scoreboard-position=" << position << ";scoreboard-flip-horizontal=" << settings.flip.horizontal
       << ";scoreboard-flip-vertical=" << settings.flip.vertical;
  if (settings.camera_region) {
    try {
      const auto source = config.values["rink"]["scoreboard"];
      YAML::Node prepared;
      prepared["camera"] = YAML::Clone(source["camera"]);
      prepared["resize_filter"] = source["resize_filter"];
      prepared["sharpen_amount"] = source["sharpen_amount"];
      prepared["game_directory"] = game.string();
      auto encoded = absl::Base64Escape(YAML::Dump(prepared));
      // The property list splits at '='. The cropper restores the padding.
      while (!encoded.empty() && encoded.back() == '=')
        encoded.pop_back();
      text << ";scoreboard-camera=" << encoded;
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError(std::string("Invalid scoreboard camera configuration: ") + error.what());
    }
    return ScoreboardCropperProperties{text.str(), true, {}};
  }
  text << ";scoreboard-perspective-polygon=" << std::setprecision(9);
  const char* separator = "";
  for (const auto& point : settings.polygon)
    for (const float coordinate : point) {
      text << separator << coordinate;
      separator = ",";
    }
  return ScoreboardCropperProperties{text.str(), false, settings.generation};
}
} // namespace hm::program
