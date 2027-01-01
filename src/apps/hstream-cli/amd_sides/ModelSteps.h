#pragma once

#include <yaml-cpp/yaml.h>

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "src/apps/hstream-cli/ModelPreparation.h"
#include "src/apps/hstream-cli/amd_sides/DetectorInterval.h"
#include "src/apps/hstream-cli/amd_sides/DetectorRequest.h"
#include "src/apps/hstream-cli/amd_sides/LauncherStitcher.h"
#include "src/apps/hstream-cli/amd_sides/MiopenCache.h"
#include "src/apps/hstream-cli/amd_sides/PreparedDetector.h"
#include "src/apps/hstream-cli/amd_sides/ProgramSize.h"
#include "src/apps/hstream-cli/amd_sides/ReaderAhead.h"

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
//   5. IntervalIsTheSections     the detector's interval is its section's: one that only the inference
//                                file names is refused by name (DetectorInterval.h)
//   6. RequireMiopenKernelCache  the directory MIOpen keeps its kernels in is one it can write
//                                (MiopenCache.h)
//  6b. ahead::Begin              the recording's reader is begun on a thread of the process's own: its
//                                cameras are opened and put where the launch's first source will begin,
//                                beside step 7 (ReaderAhead.h, unit 24c). For a line the start-up kept a
//                                start of, which is Program's playback line and a job's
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
//
// The reader is begun where the time is: the compile, or the model cache's load in its place, is the
// seconds of this stage, and a launch's first source spent most of what stood between its pipeline's start
// and its first pair opening and placing its cameras behind it. It is begun behind every step that refuses
// by the document, so a launch that one of the steps 1 to 6 refuses opens no camera. A launch that is
// refused inside the compile's call (the launcher's own detector's refusals, no room for the model, a stop)
// or behind it has had its cameras' opening begun: the opening under way runs whole, and what was opened is
// ended before the refusal is returned. Its beginning requires the launch's VA
// plugin on the thread that asks, before the reader's thread exists, which is what step 7's maker requires
// before it asks the model cache: the cache is asked with the libraries it was asked with before, and the
// compiled detector's key does not move (PreparedDetector.h, RequireVaPlugin). What a reader's cameras load
// beyond that plugin is GStreamer's own four, none of which the key names; this build's graph plugins stay
// step 9's. Where step 7, 8 or 9 fails, what step 6b began ends before the preparation returns. And the
// step says nothing: a launch that goes on prints what it printed.
// docs/gpu-backend-one-application-plan.md, units 23 to 25, 24c and 25b.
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

// What model preparation makes a launch's things with (unit 24c): the launch's own are the device's, and a
// test gives stand-ins, so that the steps' order and their ends are held without a device.
struct Makers {
  // The maker of the launch's detector, from the launch's bound on a model's input and output, its model
  // cache and its stop (PanoramaDetectorMaker).
  std::function<DetectorMaker(size_t, std::optional<hm::gpu::MigraphxCacheConfig>, std::function<bool()>)> detector;
  // What opens the cameras of the reader that step 6b begins (ahead::OpenCameras). None: no reader is begun.
  ahead::Opener reader;
};

// The launch's makers.
Makers LaunchMakers();

// Model preparation with `makers`: every step above, in its order. PrepareModels (ModelPreparation.h) is
// this with the launch's makers.
absl::Status Prepare(
    YAML::Node pipeline,
    const std::filesystem::path& config_directory,
    const hm::application::ModelPreparation& preparation,
    const Makers& makers);

} // namespace hm::application::amd::models
