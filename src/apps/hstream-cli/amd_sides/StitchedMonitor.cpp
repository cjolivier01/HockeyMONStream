// The stitched monitor of the one application on AMD (StitchedMonitor.h).
// docs/gpu-backend-one-application-plan.md, unit 29b.
#include "src/apps/hstream-cli/amd_sides/StitchedMonitor.h"

#include <gst/video/video.h>

#include "src/apps/hstream-cli/amd_sides/PreviewChannel.h"
#include "src/apps/hstream-cli/deepstream_app.h"

namespace hm::application::amd {
namespace {
const PreviewChannelName kProgramsChannel{PreviewPicture::kProgram, 0};
const PreviewChannelName kMonitorsChannel{PreviewPicture::kMonitor, 0};

// Whether `element` is the element of the stitched monitor's channel.
bool IsMonitor(GstElement* element) {
  const auto channel = element ? ChannelOfPreviewElement(element) : std::nullopt;
  return channel && channel->picture == PreviewPicture::kMonitor;
}
} // namespace

bool InstanceStreamIsThePanorama(const NvDsConfig& config) {
  // The flags the application builds its graph by (create_common_elements of deepstream_app.cpp): each of
  // these stages is in the graph where its section is enabled, and nowhere else.
  return config.hmsticher_config.enable && !config.primary_gie_config.enable && !config.dsfieldmask_config.enable &&
      !config.tracker_config.enable && !config.dsplaytracker_config.enable && !config.hmplaycropper_config.enable;
}

PreviewChannelName RenderSinksChannel(const NvDsConfig& config) {
  return InstanceStreamIsThePanorama(config) ? kMonitorsChannel : kProgramsChannel;
}

bool IsRenderSinksChannel(GstElement* channel) {
  const auto name = channel ? ChannelOfPreviewElement(channel) : std::nullopt;
  return name && (name->picture == PreviewPicture::kProgram || name->picture == PreviewPicture::kMonitor);
}

std::string RenderSinksChannelText(GstElement* channel) {
  return PreviewChannelText(IsMonitor(channel) ? kMonitorsChannel : kProgramsChannel);
}

std::string RenderSinksOutputWords(const PreviewChannelName& channel) {
  return channel.picture == PreviewPicture::kMonitor ? "The preview of " + PreviewChannelText(channel)
                                                     : std::string("Program's preview");
}

absl::StatusOr<RenderSinksPicture> RenderSinksPictureOf(
    const PreviewChannelName& render,
    GstElement* channel,
    int program_width,
    int program_height) {
  if (render.picture != PreviewPicture::kMonitor)
    return RenderSinksPicture{render, program_width, program_height};
  // The panorama is found from the monitor's own channel: an instance whose render sink is the monitor and
  // that holds another channel's element, or none, has no channel for it.
  if (!IsMonitor(channel))
    return absl::InternalError(RenderSinksOutputWords(render) + " has no channel");
  // The channel's element is the bin of the render sink's branch, a child of the instance's sinks. The
  // outputs open while the first picture stands at the sinks' pad `sink`, behind its caps: the caps are the
  // pad's by then, and have not reached the branch, which stands behind the sinks' queue.
  GstObject* sinks = gst_element_get_parent(channel);
  GstPad* pad = sinks && GST_IS_ELEMENT(sinks) ? gst_element_get_static_pad(GST_ELEMENT(sinks), "sink") : nullptr;
  GstCaps* caps = pad ? gst_pad_get_current_caps(pad) : nullptr;
  GstVideoInfo panorama;
  gst_video_info_init(&panorama);
  const bool picture = caps && gst_video_info_from_caps(&panorama, caps);
  const bool entered = pad != nullptr, described = caps != nullptr;
  if (caps)
    gst_caps_unref(caps);
  if (pad)
    gst_object_unref(pad);
  if (sinks)
    gst_object_unref(sinks);
  if (!entered)
    return absl::FailedPreconditionError("The stitched monitor stands in no sinks that hand it the panorama");
  if (!described)
    return absl::FailedPreconditionError("The panorama came to the sinks without its caps");
  if (!picture)
    return absl::InvalidArgumentError("The panorama came to the sinks with caps that are no picture's");
  return RenderSinksPicture{kMonitorsChannel, GST_VIDEO_INFO_WIDTH(&panorama), GST_VIDEO_INFO_HEIGHT(&panorama)};
}

absl::StatusOr<std::unique_ptr<hm::program::VaProgramBridge>> OpenStitchedMonitor(
    GstElement* handoff,
    const hm::program::VaProgramSinkConfig& sink,
    gpu::RgbResizeFilter filter,
    std::pair<int, int> panorama,
    std::optional<hm::program::VaBridgeAudio> audio,
    hm::program::VaProgramBridge::FrameCompleted completed,
    bool rink_map) {
  // The launcher's monitor is given no rink map, and a launch that only stitches prepares none.
  if (rink_map)
    return absl::InvalidArgumentError("The stitched monitor draws no rink map");
  return hm::program::VaProgramBridge::CreateStitchedMonitor(
      handoff, sink, filter, panorama, std::move(audio), std::move(completed));
}

} // namespace hm::application::amd
