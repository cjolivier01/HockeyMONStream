// The game's rink map on the archives of an AMD launch (ArchiveRinkMap.h).
// docs/gpu-backend-one-application-plan.md, unit 31b.
#include "src/apps/hstream-cli/amd_sides/ArchiveRinkMap.h"

#include <string>
#include <utility>

#include "src/apps/hstream-cli/OutputRinkMap.h"
#include "src/apps/hstream-cli/amd_sides/ResolvedDocument.h"
#include "src/apps/hstream-cli/deepstream_app.h"

namespace hm::application::amd {
namespace {
// The name an element of the sinks keeps the launch's map under, and the one it is marked with once the
// players' half is installed.
constexpr char kKept[] = "hstream-amd-archive-rink-map";
constexpr char kInstalled[] = "hstream-amd-archive-rink-map-installed";

// What is kept with the element.
struct Kept {
  std::shared_ptr<const ArchiveRinkMap> map;
  int device;
  RinkMapInstall install;
};

void SayUnavailable(const std::string& why) {
  g_printerr(kRinkMapUnavailable, why.c_str());
}
} // namespace

std::optional<std::filesystem::path> RinkMapGameDirectory(const YAML::Node& document) {
  // A name, which a map, a list and a null have none of. A document that has no such setting, or whose
  // sections are no maps, has no node to ask: asking throws, and that names no game either.
  // The stitcher's first: the configurator writes it for every stage, with the stitcher on or off, the
  // panorama's among them, whose play tracker is off and whose archive is the stitched-only job's (unit 31g).
  try {
    const std::string directory = document["pipeline"]["hmstitcher"]["config-file"].Scalar();
    if (!directory.empty())
      return std::filesystem::path(directory);
  } catch (const YAML::Exception&) {
  }
  try {
    const std::string directory =
        document["pipeline"]["ds-playtracker"]["private-properties"]["rink-camera-game-directory"].Scalar();
    if (!directory.empty())
      return std::filesystem::path(directory);
  } catch (const YAML::Exception&) {
  }
  return std::nullopt;
}

absl::StatusOr<std::shared_ptr<const ArchiveRinkMap>> LoadArchiveRinkMap(
    const YAML::Node& document,
    const RinkMapLoad& load) {
  const auto settings = hm::rink_map::ResolveSettings(document);
  if (!settings.ok())
    return settings.status();
  auto archives = std::make_shared<ArchiveRinkMap>();
  archives->settings = *settings;
  if (!settings->enabled)
    return std::shared_ptr<const ArchiveRinkMap>(std::move(archives));
  const auto game = RinkMapGameDirectory(document);
  if (!game) {
    SayUnavailable("The launch's settings name no game directory for its rink map");
    return std::shared_ptr<const ArchiveRinkMap>(std::move(archives));
  }
  // One load, with no stop, as the launcher's: it is start-up work of a second or so.
  auto prepared = load ? load(*game) : hm::stitching::LoadPlaybackRinkMap(*game);
  if (prepared.ok() && *prepared)
    archives->map = std::move(*prepared);
  else
    SayUnavailable(
        prepared.ok() ? std::string("The game's rink map was loaded as nothing") : prepared.status().ToString());
  return std::shared_ptr<const ArchiveRinkMap>(std::move(archives));
}

std::optional<hm::program::VaBridgeRinkMap> RinkMapOfAnOutput(const std::shared_ptr<const ArchiveRinkMap>& map) {
  if (!map || !map->map)
    return std::nullopt;
  hm::program::VaBridgeRinkMap drawn;
  drawn.map = map->map;
  drawn.options = map->settings.options;
  return drawn;
}

RinkMapInstall TheRinkMapInstall(const void* member) {
  return [member](const hm::rink_map::Configuration& configuration) -> absl::Status {
    HmApp* const context = ContextOf(member);
    if (!context)
      return absl::FailedPreconditionError("The rink map's players were asked for outside the pipeline of a stage");
    return hm::InstallOutputRinkMap(*context, configuration);
  };
}

bool KeepArchiveRinkMap(
    GstElement* sinks,
    const std::shared_ptr<const ArchiveRinkMap>& map,
    int device,
    RinkMapInstall install) {
  if (!sinks || !map || !map->map)
    return false;
  g_object_set_data_full(G_OBJECT(sinks), kKept, new Kept{map, device, std::move(install)}, [](gpointer kept) {
    delete static_cast<Kept*>(kept);
  });
  return true;
}

bool InstallArchiveRinkMap(GstElement* sinks) {
  if (!sinks)
    return true;
  const Kept* const kept = static_cast<const Kept*>(g_object_get_data(G_OBJECT(sinks), kKept));
  // Once a bin: a bin that goes up again has its mark, and a second probe would do the first one's work twice.
  if (!kept || g_object_get_data(G_OBJECT(sinks), kInstalled))
    return true;
  const absl::Status installed = kept->install
      ? kept->install({kept->map->settings, kept->map->map, kept->device})
      : absl::FailedPreconditionError("The rink map was kept without its install");
  if (!installed.ok()) {
    GST_ELEMENT_ERROR(
        sinks,
        LIBRARY,
        INIT,
        ("The rink map's players could not be installed: %s", std::string(installed.message()).c_str()),
        (nullptr));
    return false;
  }
  g_object_set_data(G_OBJECT(sinks), kInstalled, GINT_TO_POINTER(1));
  return true;
}

std::shared_ptr<const hm::stitching::PlaybackRinkMap> ArchiveRinkMapOf(GstElement* sinks) {
  if (!sinks)
    return nullptr;
  const Kept* const kept = static_cast<const Kept*>(g_object_get_data(G_OBJECT(sinks), kKept));
  return kept ? kept->map->map : nullptr;
}

} // namespace hm::application::amd
