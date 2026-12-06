#include "hstream/src/libs/program/ProgramRinkFraming.h"

#include <algorithm>
#include <string_view>

#include "hstream/src/libs/common/ConfigPath.h"

namespace hm::program {
namespace {
constexpr const char* kElement = "pipeline.ds-playtracker";
constexpr const char* kSettings = "pipeline.ds-playtracker.private-properties";
// The play tracker's names in this group. The last is the game's directory,
// which a run gives the play tracker itself, whatever a configuration holds.
constexpr std::string_view kNames[] = {
    "rink-camera-enable",
    "rink-camera-anticipate",
    "rink-camera-frame-goals",
    "rink-camera-adaptive-zoom",
    "rink-camera-game-directory"};
} // namespace

absl::StatusOr<std::optional<ProgramRinkFraming>> ResolveProgramRinkFraming(
    const config::ProgramConfiguration& config) {
  try {
    // The settings are the play tracker's private ones. The three maps a
    // name of this group could be written in are the element's own, its typed
    // `properties` and its `private-properties`. Each is a map where it is
    // there at all, as the NVIDIA application requires of the two groups: a
    // group that is some other value would hide what was written in it.
    const auto known = [](const std::string& name) {
      return std::find(std::begin(kNames), std::end(kNames), name) != std::end(kNames);
    };
    for (const std::string place :
         {std::string(kElement), std::string(kElement) + ".properties", std::string(kSettings)}) {
      const auto map = get_node(config.values, place);
      if (!map || !map->IsDefined())
        continue;
      if (!map->IsMap())
        return absl::InvalidArgumentError(place + " must be a map");
      const bool settings = place == kSettings;
      for (const auto& entry : *map) {
        if (!entry.first.IsScalar())
          continue;
        const auto key = entry.first.as<std::string>();
        auto dashed = key;
        std::replace(dashed.begin(), dashed.end(), '_', '-');
        if (dashed.rfind("rink-camera-", 0) != 0)
          continue;
        // The play tracker refuses a name of the group it does not know. A
        // misspelled adjustment could otherwise leave the run framing without it.
        if (!known(dashed))
          return absl::InvalidArgumentError(place + "." + key + " is not a rink-framing setting");
        // Under the typed properties, or beside them, a name would not reach
        // the play tracker. With underscores the play tracker would take it,
        // and this reader, which reads the names with dashes, would not.
        if (!settings)
          return absl::InvalidArgumentError(
              place + "." + key + " is not read there; set " + std::string(kSettings) + "." + dashed);
        if (dashed != key)
          return absl::InvalidArgumentError(place + "." + key + " must be spelled with dashes: " + dashed);
      }
    }
    // The baseline holds all four, so a missing one is a broken configuration.
    const auto flag = [&](const char* name) -> absl::StatusOr<bool> {
      const auto path = std::string(kSettings) + "." + name;
      const auto value = get_node(config.values, path);
      if (!value || !value->IsScalar())
        return absl::InvalidArgumentError("Effective baseline requires " + path);
      const auto& text = value->Scalar();
      if (text != "0" && text != "1" && text != "false" && text != "true")
        return absl::InvalidArgumentError(path + " must be 0, 1, false or true: " + text);
      return text == "1" || text == "true";
    };
    const auto enabled = flag("rink-camera-enable");
    const auto anticipate = flag("rink-camera-anticipate");
    const auto frame_goals = flag("rink-camera-frame-goals");
    const auto adaptive_zoom = flag("rink-camera-adaptive-zoom");
    for (const auto* value : {&enabled, &anticipate, &frame_goals, &adaptive_zoom})
      if (!value->ok())
        return value->status();
    if (!*enabled)
      return std::optional<ProgramRinkFraming>();
    if (!*anticipate && !*frame_goals && !*adaptive_zoom)
      return absl::FailedPreconditionError("Select a rink-framing adjustment or turn off rink-aware framing");
    return std::optional<ProgramRinkFraming>(ProgramRinkFraming{*anticipate, *frame_goals, *adaptive_zoom});
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid rink-framing settings: ") + error.what());
  }
}

absl::StatusOr<std::string> RinkFramingProperties(const ProgramRinkFraming& framing, const std::string& game) {
  if (game.empty() || game.find_first_of(std::string_view(";=\0", 3)) != std::string::npos)
    return absl::InvalidArgumentError(
        std::string("Rink-aware framing needs a game directory without ';', '=' or a NUL: ") + game.c_str());
  return ";rink-camera-enable=1;rink-camera-anticipate=" + std::to_string(int(framing.anticipate)) +
      ";rink-camera-frame-goals=" + std::to_string(int(framing.frame_goals)) +
      ";rink-camera-adaptive-zoom=" + std::to_string(int(framing.adaptive_zoom)) +
      ";rink-camera-game-directory=" + game;
}
} // namespace hm::program
