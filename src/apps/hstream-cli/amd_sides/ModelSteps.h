#pragma once

#include <yaml-cpp/yaml.h>

#include "absl/status/status.h"

// The steps of model preparation for AMD, in the one application (Models.cpp, ModelPreparation.h). The
// application asks PrepareModels for every pipeline once its configuration is complete and before it makes
// the pipeline's graph; each step is a function of its own here, asked in this order:
//
//   1. OneDevice          every section the graph has names the launch's device
//   2. NoModel            no section runs a model: one that does is refused by its name (until unit 25)
//   3. LoadGraphPlugins   this build's graph plugins are loaded, by file
//
// The order is the application's need: a launch that is refused is refused before anything is loaded, and
// the plugins are there before the first thing the application does with the graph, which is to ask
// whether its converter's factory is registered (create_pipeline in deepstream_app.cpp,
// video_converter_element_factory_available), ahead of the sources, the stitcher and the sinks.
// docs/gpu-backend-one-application-plan.md, units 23 and 24.
namespace hm::application::amd::models {

// One device (unit 24). An AMD launch runs on the device `runtime.amd.gpu_id` names: the cameras decode on
// its render node, and a stage that is handed a surface of another device refuses it. The application's
// builders give each element its own section's `gpu-id`, so a section the graph has must name `device`:
// the sources and the sinks that are enabled, the mux, and the stitcher where it is enabled. A unit that
// adds a stage to the graph adds its section to the table beside this function. Refused with both numbers.
absl::Status OneDevice(const YAML::Node& pipeline, int device);

// No section of the pipeline runs a model: an enabled inference section, the player analytics with a
// feature on, or the tracker with its appearance model on where the launch tracks for itself
// (`recorded_tracks` is false). The first that does is refused by its name.
absl::Status NoModel(const YAML::Node& pipeline, bool recorded_tracks);

// This build's two graph plugins, the camera converter's and the stitcher's, loaded by file with the AMD
// launcher's own loader (program/AmdGraphPlugins.h), which also checks that the factories are those
// files' own. They are loaded and never put on the path the registry's scanner reads: on a host that has
// NVIDIA's plugins installed the scanner would load both backends' converters, which register the same
// type names, into its one process, and it does not return from that. GStreamer has started when this is
// asked. Asking again loads nothing more.
absl::Status LoadGraphPlugins();

} // namespace hm::application::amd::models
