#pragma once

#include <gst/gst.h>

#include <functional>

#include "absl/status/status.h"
#include "src/apps/hstream-cli/amd_sides/PreviewSettings.h"

// Where the channels of an AMD launch's preview are attached to the application's graph, which stands and
// has not started: the application's own route graph (apps-common/PreviewRouteGraph.h) attaches each
// channel's one element, as it attaches NVIDIA's six a channel.
//
// Stitched's channel takes the tracked panorama: behind the element the application's builder names as the
// tracked preview's source, the play tracker's bin where the graph has one, through a tee of the name
// NVIDIA's builder gives its own, `stitched_tracking_gpu_preview_tee`. The picture goes on to what stood
// behind that element, and to the channel.
//
// A camera's channel takes the pair of camera pictures as the stitcher is given them: behind the sources'
// element, through a tee of the side's own, `source_gpu_preview_tee`. The first camera's attachment makes
// the tee, and each further camera's channel is one more branch of it.
//
// Program's channel is not attached here: it is the render sink's branch of the sinks' bin.
//
// An attachment puts no queue before what stood behind a tap. What stands there is the stitcher's bin or the
// cropper's, each of which begins with a queue of its own, so the tee goes on to its next branch while the
// sinks behind them wait for the graph to play; NVIDIA's builder adds none there either. A channel has its
// own queue inside.
//
// An attachment is whole or nothing. One that fails leaves the graph as it was: no tee, the links that
// stood, and the channel's element gone. `publish` is asked last, when every link stands, and what it
// returns decides the same: it registers the channel's route and records the channel.
//
// A seek replaces the sources' element and leaves the graph standing. The cameras' tee stands outside that
// element, so the cameras' channels stand in the graph through a seek and are found there again
// (StandingPreviewChannel).
// docs/gpu-backend-one-application-plan.md, unit 28.
namespace hm::application::amd {

inline constexpr char kStitchedPreviewTee[] = "stitched_tracking_gpu_preview_tee";
inline constexpr char kCameraPreviewTee[] = "source_gpu_preview_tee";

// Attaches Stitched's channel behind `tracked`, an element of `pipeline` whose pad `src` the tracked
// panorama leaves by. `channel` is taken, whatever comes of the attachment. An error names the channel and
// says what the route graph says.
absl::Status AttachStitchedPreview(
    GstElement* pipeline,
    GstElement* tracked,
    GstElement* channel,
    const std::function<bool()>& publish);

// Attaches a camera's channel behind `sources`, the sources' element of `pipeline`: at the side's tee where
// it stands already, and behind a new one where it does not. `channel` is taken, whatever comes of the
// attachment.
absl::Status AttachCameraPreview(
    GstElement* pipeline,
    GstElement* sources,
    GstElement* channel,
    const std::function<bool()>& publish);

// The channel's element that stands in `pipeline`, with a reference of the caller's; nothing where none
// does.
GstElement* StandingPreviewChannel(GstElement* pipeline, const PreviewChannelName& channel);

} // namespace hm::application::amd
