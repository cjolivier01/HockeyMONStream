// Where the channels of an AMD launch's preview are attached (PreviewAttach.h).
// docs/gpu-backend-one-application-plan.md, unit 28.
#include "src/apps/hstream-cli/amd_sides/PreviewAttach.h"

#include <string>

#include "hstream/src/apps/apps-common/PreviewRouteGraph.h"
#include "src/apps/hstream-cli/amd_sides/PreviewChannel.h"

namespace hm::application::amd {
namespace {

// The channel's name for an error: the desktop's, or the element's where it is no channel.
std::string NameOf(GstElement* channel) {
  if (const auto name = ChannelOfPreviewElement(channel))
    return PreviewChannelText(*name);
  return channel ? GST_OBJECT_NAME(channel) : "nothing";
}

// One attachment through the application's route graph, which takes the element whatever comes of it.
absl::Status Attach(hm::preview::RouteTap tap, GstElement* channel, const std::function<bool()>& publish) {
  const std::string name = NameOf(channel);
  if (!channel)
    return absl::InvalidArgumentError("A preview was to be attached without its channel");
  std::string error;
  auto attachment = hm::preview::RouteAttachment::Create(std::move(tap), {channel}, nullptr, &error);
  if (!attachment)
    return absl::InternalError("Could not attach the preview of " + name + ": " + error);
  const std::function<bool()> taken = publish ? publish : std::function<bool()>([] { return true; });
  if (!attachment->Commit(taken))
    return absl::InternalError("Could not attach the preview of " + name + ": its route was not taken");
  return absl::OkStatus();
}

// A channel that is not attached is given up: the route graph is not asked, so nothing has taken it.
absl::Status GiveUp(GstElement* channel, const std::string& why) {
  const std::string name = NameOf(channel);
  if (channel)
    gst_object_unref(gst_object_ref_sink(channel));
  return absl::InvalidArgumentError("Could not attach the preview of " + name + ": " + why);
}
} // namespace

absl::Status AttachStitchedPreview(
    GstElement* pipeline,
    GstElement* tracked,
    GstElement* channel,
    const std::function<bool()>& publish) {
  if (!pipeline || !tracked)
    return GiveUp(channel, "the graph has no element the tracked panorama leaves");
  return Attach(
      {hm::preview::RouteTap::Kind::kAfterElement, pipeline, tracked, nullptr, nullptr, kStitchedPreviewTee},
      channel,
      publish);
}

absl::Status AttachCameraPreview(
    GstElement* pipeline,
    GstElement* sources,
    GstElement* channel,
    const std::function<bool()>& publish) {
  if (!pipeline || !sources)
    return GiveUp(channel, "the graph has no sources");
  // The tee an earlier camera's attachment made, where one did: this camera's channel is one more branch.
  GstElement* tee = GST_IS_BIN(pipeline) ? gst_bin_get_by_name(GST_BIN(pipeline), kCameraPreviewTee) : nullptr;
  if (tee) {
    const absl::Status attached =
        Attach({hm::preview::RouteTap::Kind::kExistingTee, pipeline, tee, nullptr, nullptr, {}}, channel, publish);
    gst_object_unref(tee);
    return attached;
  }
  return Attach(
      {hm::preview::RouteTap::Kind::kAfterElement, pipeline, sources, nullptr, nullptr, kCameraPreviewTee},
      channel,
      publish);
}

GstElement* StandingPreviewChannel(GstElement* pipeline, const PreviewChannelName& channel) {
  // The render sink's channel, Program's or the stitched monitor's (unit 29b), is the sinks' branch: none
  // is attached here, whatever stands by its name.
  if (!pipeline || !GST_IS_BIN(pipeline) || channel.picture == PreviewPicture::kProgram ||
      channel.picture == PreviewPicture::kMonitor)
    return nullptr;
  const std::string name = PreviewChannelText(channel) + "_gpu_preview_sink";
  GstElement* element = gst_bin_get_by_name(GST_BIN(pipeline), name.c_str());
  if (!element)
    return nullptr;
  const auto found = ChannelOfPreviewElement(element);
  if (found && found->picture == channel.picture && found->camera == channel.camera)
    return element;
  gst_object_unref(element);
  return nullptr;
}

} // namespace hm::application::amd
