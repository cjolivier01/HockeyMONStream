#include "hstream/src/libs/program/VaStereoSourceBin.h"

#include <sstream>

#include "hstream/src/apps/apps-common/HStreamLosslessMux.h"

namespace hm::program {
absl::StatusOr<std::unique_ptr<VaStereoSourceBin>> VaStereoSourceBin::Create(const VaStereoSourceConfig& config) {
  if (!config.queued_pairs || !config.converter_buffers)
    return absl::InvalidArgumentError("The stereo source queue and converter pools must each hold at least one frame");
  for (const auto& camera : config.cameras) {
    if (camera.display_width <= 0 || camera.display_height <= 0)
      return absl::InvalidArgumentError("The stereo source requires positive calibrated camera dimensions");
  }
  if (!register_hstream_lossless_nvstreammux())
    return absl::FailedPreconditionError("Cannot register the lossless stereo mux");

  std::ostringstream description;
  for (unsigned camera = 0; camera < 2; ++camera) {
    description << "appsrc name=camera" << camera << " ! dsxvideoconvert gpu-id=" << config.gpu_id
                << " output-buffers=" << config.converter_buffers << " ! mux.sink_" << camera << " ";
  }
  description << "hstreamlosslessmux name=mux batch-size=2 sync-inputs=false";
  GError* error = nullptr;
  Bin bin(gst_parse_bin_from_description(description.str().c_str(), TRUE, &error), gst_object_unref);
  if (error) {
    const auto status = absl::FailedPreconditionError(error->message);
    g_error_free(error);
    return status;
  }
  if (!bin)
    return absl::InternalError("Could not construct the stereo source bin");
  gst_object_ref_sink(bin.get());

  const Bin left(gst_bin_get_by_name(GST_BIN(bin.get()), "camera0"), gst_object_unref);
  const Bin right(gst_bin_get_by_name(GST_BIN(bin.get()), "camera1"), gst_object_unref);
  const Bin mux(gst_bin_get_by_name(GST_BIN(bin.get()), "mux"), gst_object_unref);
  std::unique_ptr<GstPad, decltype(&gst_object_unref)> first(
      gst_element_get_static_pad(mux.get(), "sink_0"), gst_object_unref);
  const auto input = [&](unsigned camera) {
    const auto& settings = config.cameras[camera];
    return gpu::VaCameraSourceInput(camera, settings.correction, settings.display_width, settings.display_height);
  };
  auto pump = gpu::VaStereoSourcePump::Create(
      {left.get(), right.get()}, first.get(), {input(0), input(1)}, config.queued_pairs);
  if (!pump.ok())
    return pump.status();
  return std::unique_ptr<VaStereoSourceBin>(new VaStereoSourceBin(std::move(bin), std::move(*pump)));
}
} // namespace hm::program
