#include "hstream/src/libs/program/ScoreboardReadingProperty.h"

#include <yaml-cpp/yaml.h>
#include "absl/strings/escaping.h"
#include "absl/strings/str_cat.h"

namespace hm::program {
std::string EncodeReadingProperty(const scoreboard::ReadingSettings& settings) {
  YAML::Node payload;
  payload["display"] = static_cast<int>(settings.display);
  payload["per_second"] = settings.per_second;
  payload["log"] = settings.log_readings;
  payload["record"] = settings.record_timeline;
  payload["profile"] = settings.profile;
  payload["layout_key"] = settings.layout_key;
  if (settings.alignment)
    payload["bounds"] = *settings.alignment;
  if (settings.teams) {
    const auto put = [&](const char* side, const scoreboard::TeamLabel& label) {
      payload["teams"][side]["name"] = label.name;
      payload["teams"][side]["color"] = absl::StrCat("#", absl::Hex(label.rgb, absl::kZeroPad6));
      payload["teams"][side]["icon"] = label.icon ? label.icon->encoded : "";
    };
    put("home", settings.teams->home);
    put("away", settings.teams->away);
  }
  auto encoded = absl::Base64Escape(YAML::Dump(payload));
  while (!encoded.empty() && encoded.back() == '=')
    encoded.pop_back();
  return encoded;
}
absl::StatusOr<scoreboard::ReadingSettings> DecodeReadingProperty(const std::string& property) {
  std::string text;
  if (!absl::Base64Unescape(property, &text))
    return absl::InvalidArgumentError("Invalid native scoreboard readings property");
  try {
    const auto payload = YAML::Load(text);
    scoreboard::ReadingSettings result;
    result.per_second = payload["per_second"].as<uint64_t>();
    result.log_readings = payload["log"].as<bool>();
    result.record_timeline = payload["record"].as<bool>();
    result.display = static_cast<scoreboard::DisplayMode>(payload["display"].as<int>());
    result.profile = payload["profile"].as<std::string>();
    result.layout_key = payload["layout_key"].as<std::string>("");
    if (payload["bounds"])
      result.alignment = payload["bounds"].as<scoreboard::LayoutBox>();
    using Mode = scoreboard::DisplayMode;
    switch (result.display) {
      case Mode::kGenerated:
      case Mode::kBoth: {
        if (result.profile.empty())
          return absl::InvalidArgumentError("Generated scoreboard requires a layout");
        auto teams = scoreboard::ReadScoreboardTeams(payload["teams"]);
        if (!teams.ok())
          return teams.status();
        result.teams = std::move(*teams);
        break;
      }
      case Mode::kReal:
      case Mode::kNone:
        break;
      default:
        return absl::InvalidArgumentError("Unknown scoreboard display mode");
    }
    // A browser seek can build a new cropper from the launch property without
    // resolving the game configuration again. Preserve the run's edited boxes.
    const auto edited = result.LoadEditorLayout();
    if (!edited.ok())
      return edited.status();
    return result;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}
} // namespace hm::program
