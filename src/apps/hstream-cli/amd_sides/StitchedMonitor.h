#pragma once

#include <gst/gst.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "absl/status/statusor.h"
#include "hstream/src/libs/gpu/ColorConvert.h"
#include "hstream/src/libs/program/VaProgramBridge.h"
#include "src/apps/hstream-cli/amd_sides/PreviewSettings.h"

struct NvDsConfig;

// The stitched monitor of the one application on AMD: stitched playback under a window.
//
// A launch that only stitches (`--stitching-calibration-only`) builds the application's graph without the
// stages that take the panorama for Program: the detector, the field mask, the tracker, the play tracker and
// the cropper are off, and what an instance hands its sinks is the panorama as the stitcher makes it. The
// render sink of such an instance cannot be Program's preview, because the launch has no Program: it is the
// stitched monitor, the AMD launcher's own (program::VaProgramBridge::CreateStitchedMonitor), which shows
// the whole panorama with the brand mark, keeps the run's pace where the launch asks for normal speed, and
// plays one camera's recorded track.
//
// It is the render sink's output as Program's preview is (PreviewBranch.h): one more output of the instance's
// sinks, behind the branch the sinks' bin makes for the render sink, lent to that branch's channel while it
// stands, paused and sought by its lender. What differs is told here and asked where a channel's kind is
// asked (PreviewPicture::kMonitor):
//
//   its name: under the desktop's channels it is `stitched`, the launch's Stitched channel, and such a
//   launch has no other: Stitched's own preview takes the tracked panorama, which this stage does not make;
//
//   its picture: the panorama, whose size nothing knows before the first one comes, so it is read from the
//   caps the sinks' pad has when the outputs open;
//
//   what it draws: the layers as Stitched's does, and no rink map: the launcher's monitor is given none,
//   and the launch prepares none;
//
//   its words: where the sinks' bin or the channel says that the output failed, it is `The preview of
//   stitched`, not Program's preview.
//
// A camera's channel stands behind the sources on this stage as on Program's.
// docs/gpu-backend-one-application-plan.md, unit 29b.
namespace hm::application::amd {

// Whether the stream an instance of this configuration hands its sinks is the panorama: its stitcher is on,
// and every stage that takes the panorama for Program is off: the detector, the field mask, the tracker,
// the play tracker and the cropper. That is the stage a launch that only stitches configures, and the
// stitching benchmark's, which has no render sink and so asks for no monitor.
//
// No for Program's graph, and no for a configuration in which only some of those stages are off, a
// Program configuration whose cropper a layer switched off among them: the application's start-up opens no
// such launch (a Program launch is one the AMD launcher's admission takes, which wants the cropper, the
// play tracker and the field mask on), so nothing built is asked about one.
bool InstanceStreamIsThePanorama(const NvDsConfig& config);

// The channel the render sink's branch of an instance of this configuration is: the stitched monitor's
// where the instance's stream is the panorama, and Program's otherwise.
PreviewChannelName RenderSinksChannel(const NvDsConfig& config);

// Whether `channel` is the element of a render sink's channel: Program's, or the stitched monitor's. Such a
// channel's output is lent by the instance's sinks, which pause it and begin its seek. No for Stitched's or
// a camera's channel, and for an element that is no channel.
bool IsRenderSinksChannel(GstElement* channel);

// The desktop's name of the render sink's channel whose element `channel` is: `stitched` for the stitched
// monitor's, `program` for Program's and for an element that is no channel.
std::string RenderSinksChannelText(GstElement* channel);

// What the render sink's output of `channel` is called where a sentence says that it failed: `Program's
// preview`, and for the stitched monitor `The preview of stitched`.
std::string RenderSinksOutputWords(const PreviewChannelName& channel);

// What the render sink's output shows.
struct RenderSinksPicture {
  // Program's channel, or the stitched monitor's.
  PreviewChannelName channel{};
  // The picture's size as the instance's sinks are handed it.
  int width = 0, height = 0;
};

// What the render sink's output of an instance shows, asked when the outputs of the instance's sinks open,
// which is while the first picture stands at the sinks' pad. `render` is the channel the instance's render
// sink is, and `channel` the element of that channel, the bin of the render sink's branch.
//
// Program's channel shows Program's picture, whose size the cropper's settings name (`program_width`,
// `program_height`); the element is not asked for it. The stitched monitor's shows the panorama, whose
// size is read from the caps of the pad `sink` of the element the channel's element stands in, the
// instance's sinks: the first picture is the first panorama, and nothing knows its size before.
//
// An error for the stitched monitor where `channel` is not the element of its channel, where that element
// stands in no element with the pad, where the pad has no caps yet, and where the caps are no picture's.
absl::StatusOr<RenderSinksPicture> RenderSinksPictureOf(
    const PreviewChannelName& render,
    GstElement* channel,
    int program_width,
    int program_height);

// Opens the launcher's stitched monitor for the element `handoff` its branch ends in: the whole panorama
// of this size with the brand mark, fitted to the sink's own picture, with the recorded track where the
// launch has sound. `rink_map` is whether the output was given a rink map to draw, which the monitor is
// not: refused as an invalid argument. What the launcher's output refuses is refused in its words.
absl::StatusOr<std::unique_ptr<hm::program::VaProgramBridge>> OpenStitchedMonitor(
    GstElement* handoff,
    const hm::program::VaProgramSinkConfig& sink,
    gpu::RgbResizeFilter filter,
    std::pair<int, int> panorama,
    std::optional<hm::program::VaBridgeAudio> audio,
    hm::program::VaProgramBridge::FrameCompleted completed,
    bool rink_map);

} // namespace hm::application::amd
