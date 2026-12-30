// What a line with the render sink is refused of unit 31b's four settings (SettingsBesideAPreview.h).
// docs/gpu-backend-one-application-plan.md, unit 31b.
#include "src/apps/hstream-cli/amd_sides/SettingsBesideAPreview.h"

#include <exception>

#include "hstream/src/gst-plugins/gst-rink-map/RinkMapOverlay.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/program/ProgramRinkFraming.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveBitrate.h"

namespace hm::application::amd {
namespace {
// The sinks that write an archive, by the names the line's option takes: the Program archive, the 4K copy,
// the mobile copy and the stitched archive. Each draws the rink map.
constexpr const char* kArchives[] = {
    "ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE", "ENCODE_PROGRAM_MOBILE_FILE", "ENCODE_STITCHED_FILE"};

std::string Beside(const char* what, const char* key) {
  return std::string("a preview beside ") + what + " (" + key + " with the render sink)";
}
} // namespace

std::optional<std::string> SettingsNotPlayedBesideAPreview(
    const ProgramLaunch& launch,
    const std::set<std::string>& sinks) {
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
    const auto rink_map = hm::rink_map::ResolveSettings(launch.configuration.values);
    if (!rink_map.ok())
      return refuses + std::string(rink_map.status().message());
    bool archives = false;
    for (const char* sink : kArchives)
      archives = archives || sinks.count(sink) != 0;
    if (rink_map->enabled && archives)
      return Beside("the rink map on an archive", "output.rink-map.enable");
    const auto decided = AskLaunchersBitrates(launch, sinks);
    if (!decided.ok())
      return refuses + std::string(decided.status().message());
    if (decided->program || decided->copy)
      return Beside("an archive at the launcher's bitrate key", kLaunchersBitrateKey);
  } catch (const std::exception& error) {
    return std::string("a Program launch whose settings do not read: ") + error.what();
  }
  return std::nullopt;
}

} // namespace hm::application::amd
