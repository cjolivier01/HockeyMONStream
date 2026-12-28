#pragma once

#include "absl/status/statusor.h"
#include "yaml-cpp/yaml.h"

// How an AMD side of the one application reads the launch's resolved document: what the configurator made
// of the layers (the baseline, the account's defaults, the game's settings, the launch's options and its
// overlay) for the pipeline the application is configuring or running. `runtime.amd`, which has no
// counterpart on NVIDIA and so no seam's function, is read through this one function and its resolver
// (hm::program::ResolveAmdProgramSettings), and so is any other setting a side needs that no seam hands
// it. A side reads no file and no layer again.
//
// The document is the application's own: HmApp::configurator().config() of the one context of the stage
// the application is on. The application gives its preview object the stages' contexts when it makes it
// (ApplicationPreview.h), which is how NVIDIA's preview side reads a context's resolved memory profile.
// AMD's preview side keeps what it is given, and this function answers from it.
// docs/gpu-backend-one-application-plan.md, unit 23.
namespace hm::application::amd {

// The resolved document of the stage the application is on. The node is a handle on the application's
// document, not a copy: read it.
//
// An error where the application has no preview object (it makes one before it configures anything, and
// it is gone with the application), where the stage has no context, and where it has more than one: an
// AMD stage has one pipeline, as the AMD launcher takes one application file.
//
// Asked on the thread that configures the stage or builds its graph, as the preview side's own reading
// of a context is.
absl::StatusOr<YAML::Node> ResolvedDocument();

} // namespace hm::application::amd
