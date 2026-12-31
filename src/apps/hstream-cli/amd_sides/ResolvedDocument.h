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
// When the document is the resolved one. The function answers from the moment the stage has its context,
// which the application gives it before the configurator has run, and what the node holds then is what
// the configurator has written so far. It is the resolved document from the application's call of model
// preparation on (hm::application::PrepareModels): the application's last writes into the document come
// before that call and none follows it in configureInstances, so that call and every side asked after it,
// the builders of the stage's graph among them, read the document the launch runs with. A side asked earlier may not.
//
// An error where the application has no preview object, where the stage has no context, and where it has
// more than one: an AMD stage has one pipeline, as the AMD launcher takes one application file.
//
// Which thread. The application's main thread, which configures a stage and builds its graph. A seek builds
// the graph again on its worker (ApplicationPreview.h), where the sources' side asks ContextOf. Nothing is locked:
// the object the function answers from is named by a plain pointer, set when the application makes its preview
// object (before it configures anything) and cleared when that object is destroyed (with the application,
// after its last stage). A second object made while the first lives takes the name, and gives none back.
absl::StatusOr<YAML::Node> ResolvedDocument();

} // namespace hm::application::amd

class HmApp;

namespace hm::application::amd {

// The context a part of a pipeline belongs to. A builder of a seam is handed one of the pipeline's bins
// and that bin's own settings, and nothing of the application around it: the sources' builder is not told
// which stitcher its cameras feed, the tracker's is not told the detector whose objects it tracks. Each
// of those bins is a member of a context's pipeline (`_AppCtx::pipeline`), so its address says which
// context it is being made for: this answers the context of the stage the application is on whose
// pipeline holds `member`, the address of anything inside that pipeline (a bin's struct, a field of one,
// an entry of an instance's bins). Its configuration is then `->config`, and its document
// `->configurator().config()`.
//
// Null for an address no context of the stage holds, and where the application has no preview object.
// It answers for a stage of several contexts too. Asked on the thread that builds the graph, as
// ResolvedDocument is. (docs/gpu-backend-one-application-plan.md, unit 24.)
HmApp* ContextOf(const void* member);

// Whether the stage the application is on has ended well as far as its contexts say: none of them holds a
// result other than 0 (`_AppCtx::return_value`, which the application sets where a pipeline fails and
// reads for its exit status). True where the application has no preview object and where the stage has
// no context: nothing there says that a run failed. Asked when a pipeline is destroyed, which the
// application does on the stage's own thread while the stage is still the one it is on.
bool StageEndedWell();

} // namespace hm::application::amd
