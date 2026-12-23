#include "hstream/src/libs/program/ScoreboardCropperProperties.h"

#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

#include "absl/strings/escaping.h"
#include "hstream/src/libs/program/ProgramScoreboardConfig.h"

namespace hm::program {
absl::StatusOr<ScoreboardCropperProperties> ResolveScoreboardCropperProperties(
    const config::ProgramConfiguration& config,
    const std::filesystem::path& game,
    int output_width,
    int output_height) {
  const auto scoreboard =
      ResolveProgramScoreboardConfig(config, output_width, output_height, ScoreboardSizes::kSharedCropper);
  if (!scoreboard.ok())
    return scoreboard.status();
  if (!*scoreboard)
    return ScoreboardCropperProperties{";show-scoreboard=0", false, {}};
  const auto& settings = **scoreboard;
  const char* position = settings.position == scoreboard::Position::kUpperRight ? "upper-right"
      : settings.position == scoreboard::Position::kUpperCenter                 ? "upper-center"
                                                                                : "upper-left";
  // The sizes go as configured. The scale goes as the number it parsed to, in
  // decimal: the cropper reads it with a stream extraction, which does not
  // take every form the resolver's parse does.
  std::ostringstream text;
  text.imbue(std::locale::classic());
  text << ";show-scoreboard=1;scoreboard-projected-width=" << settings.projected_width
       << ";scoreboard-projected-height=" << settings.projected_height
       << ";scoreboard-scale=" << std::setprecision(std::numeric_limits<double>::max_digits10) << settings.scale
       << ";scoreboard-position=" << position << ";scoreboard-flip-horizontal=" << settings.flip.horizontal
       << ";scoreboard-flip-vertical=" << settings.flip.vertical;
  if (settings.camera_region) {
    try {
      const auto source = config.values["rink"]["scoreboard"];
      YAML::Node prepared;
      prepared["camera"] = YAML::Clone(source["camera"]);
      // The resolver admitted the one filter and the one sharpening the AMD
      // scoreboard has. They go as that, not as they were spelled: the
      // cropper's parse does not take every spelling of zero the resolver does.
      prepared["resize_filter"] = "bilinear";
      prepared["sharpen_amount"] = 0.0;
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
  // Corners nobody has chosen: the cropper is given none. It reads the game's
  // saved configuration, and asks the operator where that has none either.
  if (settings.corners == ScoreboardCorners::kUnselected)
    return ScoreboardCropperProperties{text.str(), false, {}, true};
  // The four zeros keep the overlay on with nothing to draw, as they do for
  // the NVIDIA application: corners the operator chooses later in the run are
  // drawn with the placement above.
  text << ";scoreboard-perspective-polygon=" << std::setprecision(9);
  const char* separator = "";
  for (const auto& point : settings.polygon)
    for (const float coordinate : point) {
      text << separator << coordinate;
      separator = ",";
    }
  return ScoreboardCropperProperties{text.str(), false, settings.generation};
}

std::string ScoreboardCameraTimelineValue(uint64_t start_ns, int fps_n, int fps_d, uint64_t pairs_on) {
  // The ceiling of start * fps_n / (fps_d * one second), without overflow.
  const auto second = static_cast<unsigned __int128>(fps_d) * 1'000'000'000u;
  const auto frame = static_cast<uint64_t>((static_cast<unsigned __int128>(start_ns) * fps_n + second - 1) / second);
  return std::to_string(frame + pairs_on) + "," + std::to_string(fps_n) + "," + std::to_string(fps_d);
}
std::string ScoreboardCameraTimeline(uint64_t start_ns, int fps_n, int fps_d) {
  return ";scoreboard-camera-timeline=" + ScoreboardCameraTimelineValue(start_ns, fps_n, fps_d);
}
} // namespace hm::program
