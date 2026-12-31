#pragma once

#include <gst/gst.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

#include "absl/status/statusor.h"
#include "hstream/src/gst-plugins/gst-rink-map/RinkMapOverlay.h"
#include "hstream/src/libs/program/VaProgramBridge.h"
#include "hstream/src/libs/stitching/PlaybackRinkMap.h"
#include "yaml-cpp/yaml.h"

// The game's reviewed rink map on the archives of an AMD launch (`output.rink-map`), in the one application.
//
// On NVIDIA the application's own lines put an element before each archive's encoder, which draws the map
// (OutputRinkMap.cpp, ConfigureOutputRinkMap). No AMD archive has an encoder in the graph: each branch of the
// sinks' bin ends where an output of the AMD launcher's takes its pictures (ArchiveSinks.h), so those lines
// find no encoder, return before they load a map and put nothing anywhere. On AMD the outputs draw, as the
// launcher's do: each archive's output is given the map and draws it on its own picture, at the size it is
// encoded at (program/VaProgramBridge.h, VaStitchedArchiveBranch.h).
//
// The map is loaded once for a build of an instance's sinks, on the thread that builds the graph, where the
// launcher loads its own: when the sinks are made, before anything flows. A map that cannot be loaded is no
// error: the launch says so in one line and its archives are written without the map, as the launcher's and
// NVIDIA's are. Where the same launch also draws the desktop's preview map, the preview's side takes this map
// from the sinks' element and loads none of its own (ArchiveRinkMapOf, unit 31e), as the launcher hands its
// archives' map to its preview: the launch loads the game's map once.
//
// The players on the map are the ones the play tracker freezes on each frame while its players bit is set.
// The application's own second function, hm::InstallOutputRinkMap (OutputRinkMap.h), does what that takes:
// it marks the pipeline, so that the application's lines for the preview's layers keep the bit, sets the bit,
// and adds its probe behind the play tracker. With no encoder in any branch it inserts nothing. The sinks'
// bin asks for it as it goes from NULL to READY, when every bin of the pipeline stands, and once a bin: the
// bin keeps a mark, and a bin that goes up again installs nothing more.
//
// One string of the shared file is written here, and no other: the record of a map that cannot be loaded
// (kRinkMapUnavailable). The shared function that says it returns before its load where no branch has an
// encoder, so on AMD nobody else says it.
// docs/gpu-backend-one-application-plan.md, unit 31b.
namespace hm::application::amd {

// The record of a map that cannot be loaded, as a format with the load's status in its message's place: the
// words of OutputRinkMap.cpp (ConfigureOutputRinkMap) and of the AMD launcher (AmdPipelineApp.cpp), on the
// standard error as both say them.
inline constexpr char kRinkMapUnavailable[] = "HSTREAM_OUTPUT_RINK_MAP status=unavailable message=%s\n";

// What the archives of an instance draw of the game's rink map.
struct ArchiveRinkMap {
  // `output.rink-map` as the launch resolved it.
  hm::rink_map::Settings settings{};
  // The game's prepared map: nothing where the map is off, and where it could not be loaded.
  std::shared_ptr<const hm::stitching::PlaybackRinkMap> map;
};

// How a game's map is prepared: stitching::LoadPlaybackRinkMap, or a test's own.
using RinkMapLoad =
    std::function<absl::StatusOr<std::shared_ptr<const hm::stitching::PlaybackRinkMap>>(const std::filesystem::path&)>;

// The directory of the launch's game as its resolved document names it: the one the configurator gives the
// stitcher for the game's saved calibration (`pipeline.hmstitcher.config-file`). The configurator writes
// that key over whatever a layer left there, for every pipeline that has the stitcher's section, with the
// stitcher on or off (Configurator::setup_stitcher_and_masks: the assignment is a statement of that
// section's own block, under no test of the stitcher), and the structural file has the section: in no
// stage of a launch is the key a layer's. A document without the key is asked the one the configurator
// gives the play tracker for the same map (`pipeline.ds-playtracker.private-properties.rink-camera-game-
// directory`, Configurator::materialize_playtracker_config), which it writes from the same directory, in
// the same function, but only for a play tracker that is on: on Program's line the two are one directory.
// The panorama's stage switches the play tracker off, and writes an archive in the stitched-only job
// (JobLaunch.h, unit 31g): there the play tracker's key is whatever a layer left in it, which is why the
// stitcher's is asked first. Nothing where the document names neither. amd_playing_sides_test holds the
// configurator's statements, and where the stitcher's stands.
std::optional<std::filesystem::path> RinkMapGameDirectory(const YAML::Node& document);

// The map for the archives of a launch whose resolved document is `document`. Where `output.rink-map` is off
// nothing is loaded. Where it is on, the game's map is loaded once with `load` (the launcher's load where
// none is handed); a load that fails, and a document that names no game, are said once on the standard error
// (kRinkMapUnavailable) and give no map. An error only where the settings do not resolve, in the resolver's
// words.
absl::StatusOr<std::shared_ptr<const ArchiveRinkMap>> LoadArchiveRinkMap(
    const YAML::Node& document,
    const RinkMapLoad& load = {});

// What an archive's output is given to draw: the map with the settings' size and place, as the launcher
// hands it to each of its archives. Nothing where there is no map.
std::optional<hm::program::VaBridgeRinkMap> RinkMapOfAnOutput(const std::shared_ptr<const ArchiveRinkMap>& map);

// How the players' half is installed into the pipeline: the application's hm::InstallOutputRinkMap for the
// context the sinks belong to, or a test's own.
using RinkMapInstall = std::function<absl::Status(const hm::rink_map::Configuration&)>;

// The application's install for the context whose pipeline holds `member`, the address of the sinks' record
// (ResolvedDocument.h, ContextOf): asked when the bin goes up, it is a failed precondition where no context
// of the stage holds the address.
RinkMapInstall TheRinkMapInstall(const void* member);

// Keeps the launch's map with the element of its sinks, for the install and for whoever else draws the
// game's map in the same launch: with the element, and forgotten with it. Nothing is kept for no element and
// for no map. `device` is the launch's. Says whether a map was kept.
bool KeepArchiveRinkMap(
    GstElement* sinks,
    const std::shared_ptr<const ArchiveRinkMap>& map,
    int device,
    RinkMapInstall install);

// The sinks' bin goes from NULL to READY: where a map was kept with it, the players' half is installed, once
// a bin. True where there was nothing to install, where it was installed, and where it had been. False
// where the install failed: the failure is an error of the element's, said here, and the bin does not go up.
bool InstallArchiveRinkMap(GstElement* sinks);

// The map that was kept with the element of an instance's sinks: for another drawer of the game's map in the
// same launch, the desktop's preview map (Preview.cpp, unit 31e), which takes this one where there is one and
// loads none of its own, as the AMD launcher hands its archives' map to its preview. Nothing for an element
// that keeps none.
std::shared_ptr<const hm::stitching::PlaybackRinkMap> ArchiveRinkMapOf(GstElement* sinks);

} // namespace hm::application::amd
