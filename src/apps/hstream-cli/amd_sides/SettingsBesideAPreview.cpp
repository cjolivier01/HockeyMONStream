// What a line with the render sink and the sink that discards is refused of unit 31b's settings
// (SettingsBesideAPreview.h).
// docs/gpu-backend-one-application-plan.md, units 31b and 31e.
#include "src/apps/hstream-cli/amd_sides/SettingsBesideAPreview.h"

#include <exception>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/program/ProgramRinkFraming.h"

namespace hm::application::amd {
namespace {
std::string Beside(const char* what, const char* key) {
  return std::string("a preview and the sink that discards beside ") + what + " (" + key + " with RENDER and FAKE)";
}
} // namespace

std::optional<std::string> SettingsNotPlayedBesideAPreview(
    const ProgramLaunch& launch,
    const std::set<std::string>& sinks) {
  // A preview alone or beside archives plays what a line without it plays of the four.
  if (sinks != std::set<std::string>{"FAKE", "RENDER"})
    return std::nullopt;
  const std::string refuses = "a Program launch the AMD launcher refuses: ";
  try {
    const auto framing = hm::program::ResolveProgramRinkFraming(launch.configuration);
    if (!framing.ok())
      return refuses + std::string(framing.status().message());
    if (*framing)
      return Beside(
          "a camera framed by the rink map", "pipeline.ds-playtracker.private-properties.rink-camera-enable");
    if (const auto interval = hm::get_node(launch.configuration.values, "pipeline.primary-gie.interval");
        interval && interval->as<int>() != 0)
      return Beside("a detector that passes frames by", "pipeline.primary-gie.interval");
  } catch (const std::exception& error) {
    return std::string("a Program launch whose settings do not read: ") + error.what();
  }
  return std::nullopt;
}

} // namespace hm::application::amd
