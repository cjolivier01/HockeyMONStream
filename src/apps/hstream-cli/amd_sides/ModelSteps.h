#pragma once

#include <yaml-cpp/yaml.h>

#include <filesystem>
#include <optional>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "src/apps/hstream-cli/amd_sides/DetectorRequest.h"
#include "src/apps/hstream-cli/amd_sides/LauncherStitcher.h"
#include "src/apps/hstream-cli/amd_sides/MiopenCache.h"
#include "src/apps/hstream-cli/amd_sides/PreparedDetector.h"
#include "src/apps/hstream-cli/amd_sides/ProgramSize.h"

// The steps of model preparation for AMD, in the one application (Models.cpp, ModelPreparation.h). The
// application asks PrepareModels for every pipeline once its configuration is complete and before it makes
// the pipeline's graph; each step is a function of its own here, asked in this order:
//
//   1. OneDevice                 every section the graph has names the launch's device
//   2. NoOtherModel              no section but the detector's runs a model: one that does is refused by
//                                its name
//      DropSwitchedOffRecording  where the launch records nothing by the AMD launcher's rule (a desktop's
//                                that switched its recording off): the telemetry directory is taken out
//                                of the play tracker's section (RecordingLaunch.h)
//   3. FitProgramSize            where the cropper is on: Program's size as AMD renders it is written into
//                                the cropper's section (ProgramSize.h)
//      GiveStitcherTheLaunchers  where the stitcher is on: its output buffers as the AMD launcher has them,
//                                and its workspace where a layer names the launcher's key for it, are
//                                written into the stitcher's section, for a launch whose layers the
//                                start-up read (LauncherStitcher.h)
//   4. DetectorOf                the launch's detector, where its section is on: the section read as a
//                                request
//   and for a launch that has a detector:
//   5. ReadsEveryFrame           the detector passes no frame by: an interval is refused by name
//   6. RequireMiopenKernelCache  the directory MIOpen keeps its kernels in is one it can write
//                                (MiopenCache.h)
//   7. CompileDetector           the detector is made, which is the compile, and kept for the builder of
//                                its bin. The launch's maker requires the launch's VA plugin before it
//                                asks the model cache, as the AMD launcher has it loaded when it asks
//                                (PreparedDetector.h, RequireVaPlugin)
//   8. WritePreparedDetector     its section is written for the application's parser (DetectorRequest.h)
//   and for every launch:
//   9. LoadGraphPlugins          this build's graph plugins are loaded, by file
//
// The order is the application's need. A launch that is refused by what its document says is refused
// before anything is compiled or loaded: every step that reads the document comes before the compile, and
// the kernel cache is looked at before the compile because a detector whose MIOpen cannot keep its kernels
// runs and is wrong. What the AMD launcher's own detector refuses of an inference file it refuses inside
// the compile's call, which the launch's maker makes with the VA plugin loaded. The
// detector's section is written only once its detector is kept, so the builder of its bin is never handed
// a section whose detector was not made. What is written into the document is written before the
// application parses it, which is right after the call. And the plugins are there before the first thing
// the application does with the graph, which is to ask whether its converter's factory is registered
// (create_pipeline in deepstream_app.cpp, video_converter_element_factory_available), ahead of the
// sources, the stitcher and the sinks.
// docs/gpu-backend-one-application-plan.md, units 23 to 25 and 25b.
namespace hm::application::amd::models {

// One device (unit 24). An AMD launch runs on the device `runtime.amd.gpu_id` names: the cameras decode on
// its render node, and a stage that is handed a surface of another device refuses it. The application's
// builders give each element its own section's `gpu-id`, so a section the graph has must name `device`:
// the sources and the sinks that are enabled, the mux, the stitcher where it is enabled, and Program's
// stages where each is enabled (unit 25): the detector, the field mask, the tracker, the play tracker and
// the cropper, whose bin also hands its number to the converter before it. A unit that adds a stage to
// the graph adds its section to the table beside this function. Refused with both numbers.
absl::Status OneDevice(const YAML::Node& pipeline, int device);

// No section of the pipeline but the detector's runs a model: an enabled inference section other than
// `primary-gie` itself (a secondary one, or one whose name only begins as the detector's does), the player
// analytics with a feature on, or the tracker with its appearance model on where the launch tracks for
// itself (`recorded_tracks` is false). The first that does is refused by its name: AMD prepares the
// detector's model and no other.
absl::Status NoOtherModel(const YAML::Node& pipeline, bool recorded_tracks);

// The launch's detector (unit 25): the `primary-gie` section read as a request (DetectorRequest.h), in
// model preparation's name, where the section's flag is on, as the application's parser and OneDevice read
// it; none where the pipeline has no such section or its flag is off: the application then builds no
// detector's bin. (NVIDIA's preparation also stages the model of a section that has no flag, whose bin is
// never built.) `config_directory` is where the section's file names start.
absl::StatusOr<std::optional<DetectorRequest>> DetectorOf(
    const YAML::Node& pipeline,
    const std::filesystem::path& config_directory);

// The detector reads every frame (unit 25). The detector the launch is given is the AMD launcher's shared
// graph's, which passes frames by where its inference file's `interval` says so, the request's in its
// place where the section has one; the tracker then carries its tracks over the frames passed by. No run
// of the one application has played that, and the launcher this application is held to reads every
// frame and ends a launch whose inference file names an interval. So one that is not 0 is refused by
// name, the section's by its key and the file's by the file, until a unit plays it. The start-up refuses
// the section's key before the game is claimed (the launcher's admission); the file's is read here, where
// the file is.
absl::Status ReadsEveryFrame(const DetectorRequest& request);

// The detector of `request` made by `make`, which for a launch is the compile, through the launch's model
// cache and under the launch's stop, and kept for the builder of its bin (PreparedDetector.h). A maker
// that fails, or that makes no element, keeps nothing: what was kept before stays.
absl::Status CompileDetector(const DetectorRequest& request, const DetectorMaker& make);

// This build's two graph plugins, the camera converter's and the stitcher's, loaded by file with the AMD
// launcher's own loader (program/AmdGraphPlugins.h), which also checks that the factories are those
// files' own. They are loaded and never put on the path the registry's scanner reads: on a host that has
// NVIDIA's plugins installed the scanner would load both backends' converters, which register the same
// type names, into its one process, and it does not return from that. GStreamer has started when this is
// asked. Asking again loads nothing more.
absl::Status LoadGraphPlugins();

} // namespace hm::application::amd::models
