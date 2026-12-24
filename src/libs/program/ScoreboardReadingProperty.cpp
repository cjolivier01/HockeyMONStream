#include "hstream/src/libs/program/ScoreboardReadingProperty.h"

#include <yaml-cpp/yaml.h>
#include "absl/strings/escaping.h"

namespace hm::program {
std::string EncodeReadingProperty(const scoreboard::ReadingSettings& settings) {
  YAML::Node payload;
  payload["display"] = static_cast<int>(settings.display);
  payload["per_second"] = settings.per_second;
  payload["profile"] = settings.profile;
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
    result.display = static_cast<scoreboard::DisplayMode>(payload["display"].as<int>());
    result.profile = payload["profile"].as<std::string>();
    using Mode = scoreboard::DisplayMode;
    switch (result.display) {
      case Mode::kGenerated:
      case Mode::kBoth:
        if (result.profile.empty())
          return absl::InvalidArgumentError("Generated scoreboard requires a layout");
        break;
      case Mode::kReal:
      case Mode::kNone:
        break;
      default:
        return absl::InvalidArgumentError("Unknown scoreboard display mode");
    }
    return result;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}
} // namespace hm::program
