#pragma once

#include <cstddef>
#include <functional>
#include <optional>

#include <gst/gst.h>

#include "absl/status/statusor.h"
#include "hstream/src/libs/gpu/migraphx/MigraphxCacheConfig.h"
#include "src/apps/hstream-cli/amd_sides/DetectorRequest.h"

// The detector of an AMD launch, between the two places the application asks for it. Model preparation
// makes it, so that the compile is the launch's `models` stage and a detector the AMD build cannot run
// ends the launch before a graph exists, and keeps it here. The builder of the detector's bin takes it.
// There is one slot: an AMD stage has one pipeline.
//
// A builder that finds no detector kept for its request makes one itself. The application builds a
// pipeline again without preparing its models again (a calibration's restart, a seek that replaces the
// whole pipeline), and such a builder is where the detector then comes from: with the model cache a parse,
// a hash and a load; without it a compile, on the thread that builds the graph.
//
// The slot may be asked from the main thread and from the worker that builds a pipeline again.
// docs/gpu-backend-one-application-plan.md, unit 25.
namespace hm::application::amd {

// Makes the element of a request's detector: the launch's (PanoramaDetectorMaker), or a test's.
using DetectorMaker = std::function<absl::StatusOr<GstElement*>(const DetectorRequest&)>;

// Keeps `detector`, which was made from `request`, until the builder of its bin takes it. The slot holds
// a reference of its own: the element's floating one where it has one, one more where it has none. A
// detector kept before is let go.
void KeepDetector(const DetectorRequest& request, GstElement* detector);

// The detector kept for `request`, and the slot's reference to it, which is the caller's from here on;
// the slot is then empty. Null where nothing is kept, and where what is kept was made from another
// request: that detector stays kept.
GstElement* TakeDetector(const DetectorRequest& request);

// Lets go of a kept detector; the element frees its model with its last reference. Nothing where none
// is kept.
void ReleaseDetector();

// The ONNX model the detector kept for `request` says it runs (hm::program::DescribePanoramaInfer). The
// slot stays as it is: nothing is taken. An error where nothing is kept for the request, and the
// describer's own where what is kept is no panorama detector.
absl::StatusOr<std::filesystem::path> KeptDetectorModel(const DetectorRequest& request);

// The detector of `request` for the bin that is being built, with a reference that is the caller's and
// is not floating: the kept one, or one `make` makes now where none is kept for this request. That it
// makes one is said first, in one line on stderr: no start-up stage announces that work and no stop
// interrupts it.
absl::StatusOr<GstElement*> DetectorFor(const DetectorRequest& request, const DetectorMaker& make);

// The launch's maker: the request's inference file, read as ReadDetectorInference reads it, compiled for
// the request's device by the AMD launcher's own CreatePanoramaInfer, within `maximum_io_bytes` of the
// device's memory for the model's input and output and through `cache` where the launch has one. What
// the launcher refuses of an inference file is refused here in the launcher's words.
DetectorMaker PanoramaDetectorMaker(
    size_t maximum_io_bytes,
    std::optional<hm::gpu::MigraphxCacheConfig> cache,
    std::function<bool()> cancelled);

} // namespace hm::application::amd
