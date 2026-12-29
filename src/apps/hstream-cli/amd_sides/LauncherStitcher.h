#pragma once

#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "yaml-cpp/yaml.h"

// The stitcher's output buffers and its workspace on AMD: the AMD launcher's.
//
// The application's configurator resolves `runtime.gpu_memory_profile` for the launch's device, as on
// NVIDIA. A card of at most 8 GiB gets the low profile, which gives the stitcher one output buffer and the
// compact workspace wherever no layer above the baseline names them; a larger card keeps the structural
// file's two buffers and gets no compact workspace. The AMD launcher has no such profile. Its stitcher has
// `pipeline.hmstitcher.num-output-buffers` as the launch's layers resolve it, which is the structural file's
// two unless a layer names the key, and the compact workspace where `runtime.amd.compact_stitch_workspace`
// says so, which the baseline does (program/StreamingProgram.cpp, ConfigurePlaybackStitcher). The
// profile's one buffer made Program slower than the launcher's on a card of 8 GiB, and a card that reports
// more ran without the workspace the launcher gives it.
//
// So on AMD the one application's stitcher has the launcher's answer for both, and a value a layer names
// for the stitcher itself wins, as everywhere:
//   - the output buffers are what the launcher's reading of the launch's layers gives: a layer's number
//     where a layer names `pipeline.hmstitcher.num-output-buffers`, else the structural file's. That is
//     another number than the configurator's only where the memory profile lowered it;
//   - the workspace is the stitcher's own property where a layer above the baseline names it
//     (`pipeline.hmstitcher.private-properties.compact-workspace`, or `compact_workspace`), and else the
//     launcher's key, `runtime.amd.compact_stitch_workspace`.
//
// Which layer names what is the start-up's to read: the resolved document model preparation is handed has
// no layers, and in it a count the profile lowered is not told from a count a layer named. So the reading
// of a launch as the launcher would resolve it (ProgramLaunch.h, ResolveProgramLaunch) keeps the launcher's
// answer, and model preparation writes it into the stitcher's section before the application parses it
// (ModelSteps.h). A launch the start-up opens is the last one it resolved. Where nothing is kept, as in
// the program built to capture the configurator's document, whose launches pass no such reading, the
// section stays as the configurator wrote it.
//
// Nothing else of the memory profile is changed: the cropper's pool, the sources' and the detector's
// settings stay the configurator's.
// docs/gpu-backend-one-application-plan.md, unit 25b.
namespace hm::application::amd {

// What the AMD launcher gives its stitcher for a launch, by the launch's layers.
struct LauncherStitcher {
  // `pipeline.hmstitcher.num-output-buffers` as the launcher reads it from its resolved configuration.
  unsigned output_buffers = 0;
  // `runtime.amd.compact_stitch_workspace`.
  bool compact_workspace = false;
  // A layer above the baseline names the stitcher's own property for the workspace, in either spelling:
  // what the stitcher's section says of the workspace then stands.
  bool workspace_named = false;
};

// The launcher's answer for a launch as its loader resolves it (hm::config::ResolveProgramConfiguration:
// the values, and the leaves the account's settings, the game's and the launch's name). An error where the
// launcher itself could not read one of the two: an output buffer count that is not there or is no
// number, a workspace key that is not there or is no switch.
absl::StatusOr<LauncherStitcher> ReadLauncherStitcher(const hm::config::ProgramConfiguration& configuration);

// Keeps the answer for the launch's model preparation; a reading that failed keeps none, and forgets one
// kept before. The start-up's reading of a launch keeps it, on the main thread; a test hands its own.
void KeepLauncherStitcher(const absl::StatusOr<LauncherStitcher>& stitcher);

// The answer kept for the launch; none where no launch was read.
std::optional<LauncherStitcher> KeptLauncherStitcher();

// Model preparation's step (ModelSteps.h): writes the launcher's answer into `pipeline.hmstitcher`, a
// section that is a map. `num-output-buffers` takes the launcher's number where it holds another, or
// none; `private-properties.compact-workspace` is written as the launcher's key says, as the text `true`
// or `false`, where no layer names the property and the section does not say the same already.
// `document` is the launch's resolved document, read for the memory profile's name alone.
//
// It says what it took in place of what, one line for each of the two on stderr, and returns those lines;
// nothing is written, said or returned where `launcher` holds nothing, where the section is no map, or
// where the section says what the launcher's stitcher has.
std::vector<std::string> GiveStitcherTheLaunchers(
    const YAML::Node& document,
    YAML::Node pipeline,
    const std::optional<LauncherStitcher>& launcher);

} // namespace hm::application::amd
