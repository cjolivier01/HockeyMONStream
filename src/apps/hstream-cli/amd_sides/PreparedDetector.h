#pragma once

#include <cstddef>
#include <functional>
#include <optional>

#include <gst/gst.h>

#include "absl/status/statusor.h"
#include "hstream/src/libs/gpu/migraphx/MigraphxCacheConfig.h"
#include "src/apps/hstream-cli/amd_sides/DetectorRequest.h"

// The detector of an AMD launch, between the places the application asks for it. Model preparation makes
// it, so that the compile is the launch's `models` stage and a detector the AMD build cannot run ends the
// launch before a graph exists, and keeps it here. The builder of the detector's bin is given it.
// There is one slot: an AMD stage has one pipeline.
//
// The slot keeps the detector while its bin has it, by a reference of its own beside the bin's. The
// application builds a pipeline again without preparing its models again (a calibration that runs in the
// launch's own graph, a seek that replaces the whole pipeline): the first pipeline is destroyed, the kept
// detector is then free, in no bin and in NULL, and the builder of the next pipeline's bin is given the
// same element. Nothing is made for it, and the model cache is asked once in a pass that prepares a
// detector, which is once a launch today (model preparation is asked once in each pass of a stage), as
// the AMD launcher asks it. The element keeps its compiled model and its HIP stream through NULL: it
// frees them with its last reference alone (gst-hminfer/PanoramaInfer.cpp).
//
// A builder that finds no detector kept for its request, or finds the kept one in a bin that still
// stands, makes one itself: with the model cache a parse, a hash and a load; without it a compile, on the
// thread that builds the graph. What a builder makes for itself is not kept.
//
// The application releases what was prepared twice a pass (ModelPreparation.h, ReleasePreparedModels):
// once its first pipeline has its models, before it plays, and when the pass ends, behind the pipelines'
// destruction. A release lets go of a kept detector only where it is free. So the first lets go of a
// detector no bin took and keeps one that stands in the first graph, and the last finds it free and lets
// it go, and the model with it. A detector that is still kept when the process ends is left as it is:
// nothing of the slot touches GStreamer or the device then.
//
// The slot may be asked from the main thread and from the worker that builds a pipeline again; whether
// the kept detector is free is asked under the slot's lock, and a detector that was handed to a builder
// is no other builder's until the first has housed it (DetectorHoused).
// docs/gpu-backend-one-application-plan.md, units 25 and 25b.
namespace hm::application::amd {

// Makes the element of a request's detector: the launch's (PanoramaDetectorMaker), or a test's.
using DetectorMaker = std::function<absl::StatusOr<GstElement*>(const DetectorRequest&)>;

// Keeps `detector`, which was made from `request`. The slot holds a reference of its own: the element's
// floating one where it has one, one more where it has none. A detector kept before is let go of: its
// bin's reference, where a bin has it, is then its last.
void KeepDetector(const DetectorRequest& request, GstElement* detector);

// The detector kept for `request`, and the slot's reference to it, which is the caller's from here on;
// the slot is then empty. Null where nothing is kept, and where what is kept was made from another
// request: that detector stays kept. No builder asks this: it is how a test looks into the slot.
GstElement* TakeDetector(const DetectorRequest& request);

// The detector kept for `request` where it is free, with a reference of the caller's beside the slot's
// own, which stays: the detector is still kept, and is being housed until DetectorHoused says otherwise.
// Free is: in no bin (it has no parent) and in NULL, with no change of state under way. Null where
// nothing is kept, where what is kept was made from another request, where a bin has it, and where
// another builder was handed it and has not housed it yet.
GstElement* ShareDetector(const DetectorRequest& request);

// A builder's word that it is done with the detector it was given: the element stands in its bin, or
// the builder gave up and let its reference go. Nothing for an element that is not the kept one.
void DetectorHoused(GstElement* detector);

// Lets go of a kept detector that is free (ShareDetector has what free is); the element frees its model
// with its last reference. A kept detector that a bin has, or that a builder is housing, stays kept.
// Nothing where none is kept.
void ReleaseDetector();

// The ONNX model the detector kept for `request` says it runs (hm::program::DescribePanoramaInfer). The
// slot stays as it is: nothing is taken. An error where nothing is kept for the request, and the
// describer's own where what is kept is no panorama detector.
absl::StatusOr<std::filesystem::path> KeptDetectorModel(const DetectorRequest& request);

// The detector of `request` for the bin that is being built, with a reference that is the caller's and
// is not floating: the kept one where it is free (ShareDetector), and then nothing is made and nothing
// said; else one `make` makes now. That it makes one is said first, in one line on stderr: no start-up
// stage announces that work and no stop interrupts it. The caller says DetectorHoused once it has housed
// what it was given.
absl::StatusOr<GstElement*> DetectorFor(const DetectorRequest& request, const DetectorMaker& make);

// Asks `make` for `request`'s detector with the format state of the process's text streams kept: the flags
// and the precision of std::cout, std::cerr and std::clog are what they were before when this returns,
// whatever `make` returns or throws. The SDK's compile of a model leaves std::cout in fixed notation with
// two decimals, and a model that is loaded from the model cache leaves the stream as it was: every number
// the process wrote to that stream afterwards with no notation of its own, the stitching library's records
// of a prompt's answer among them, was written one way behind a compile and another behind a load
// (`pitch=0.50000000000000000`, `pitch=0.5`). What a launch prints does not depend on whether its cache
// had an entry: the launch's maker makes its detector through this (PanoramaDetectorMaker), and a test asks
// a stand-in through it. The state is the process's: what another thread sets on one of the three streams
// while the detector is made is put back with the rest. One thread of the launch runs beside the compile,
// the one that makes the recording's reader ahead (unit 24c, ReaderAhead.h), and by reading it writes none
// of the three streams. The AMD launcher keeps no such state; its later numbers behind a compile are in
// fixed notation (unit 30m's second part).
absl::StatusOr<GstElement*> MakeWithStreamFormatsKept(const DetectorMaker& make, const DetectorRequest& request);

// The launch's VA plugin, required as the AMD launcher requires it (unit 25b). The model cache names a
// compiled detector by a key that holds every SDK library the process has loaded when the cache is asked
// (gpu/migraphx/MigraphxCache.cpp), a library whose name begins `libLLVM` among them. Mesa's VA driver
// brings one, and the driver comes with GStreamer's VA plugin, whose registration opens the VA display of
// every device it finds. The AMD launcher requires that plugin as the first thing once GStreamer has
// started, so it asks the cache with that library loaded in every launch. The one application's cameras
// require the plugin where they are made, which is after the launch's models are prepared: a cache asked
// before that was asked for a key the launcher never has, so the detector was compiled a second time, kept
// beside the launcher's, and the two programs ran two compiles of one model. Requiring the plugin before
// the cache is asked gives the cache the launcher's key. It is the launcher's own call
// (hm::gpu::RequireAmdGstPlugin), for the plugin file the start-up selected (StartUpRecord.h), and fails in
// that call's words; the cameras' requirement afterwards finds the plugin loaded, and nothing is let go:
// the launcher keeps the plugin for the process.
absl::Status RequireVaPlugin();

// The launch's maker: the request's inference file, read as ReadDetectorInference reads it, compiled for
// the request's device by the AMD launcher's own CreatePanoramaInfer, within `maximum_io_bytes` of the
// device's memory for the model's input and output and through `cache` where the launch has one, which is
// then asked with the launch's VA plugin loaded (RequireVaPlugin); a launch without a cache asks none and
// requires nothing here. What the launcher refuses of an inference file is refused here in the launcher's
// words. The text streams' format state is kept over all of it (MakeWithStreamFormatsKept).
DetectorMaker PanoramaDetectorMaker(
    size_t maximum_io_bytes,
    std::optional<hm::gpu::MigraphxCacheConfig> cache,
    std::function<bool()> cancelled);

} // namespace hm::application::amd
