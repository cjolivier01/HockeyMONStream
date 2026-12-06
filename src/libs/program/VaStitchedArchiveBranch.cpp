#include "hstream/src/libs/program/VaStitchedArchiveBranch.h"

#include "hstream/src/apps/apps-common/EncoderDimensionFit.h"
#include "hstream/src/apps/apps-common/HStreamBatchDemux.h"
#include "hstream/src/libs/gpu/vaapi/VaElement.h"
#include "hstream/src/libs/program/ProgramHandoffSink.h"

namespace hm::program {
namespace {
using Pad = std::unique_ptr<GstPad, decltype(&gst_object_unref)>;
using Caps = std::unique_ptr<GstCaps, decltype(&gst_caps_unref)>;

bool Bounds(const GstStructure* structure, const char* field, guint& low, guint& high) {
  const auto* value = gst_structure_get_value(structure, field);
  if (!value)
    return false;
  int minimum, maximum;
  if (GST_VALUE_HOLDS_INT_RANGE(value) && gst_value_get_int_range_step(value) == 1) {
    minimum = gst_value_get_int_range_min(value);
    maximum = gst_value_get_int_range_max(value);
  } else if (G_VALUE_HOLDS_INT(value)) {
    minimum = maximum = g_value_get_int(value);
  } else {
    return false;
  }
  if (minimum < 1 || maximum < minimum)
    return false;
  low = minimum;
  high = maximum;
  return true;
}
} // namespace

absl::StatusOr<std::pair<int, int>> VaStitchedArchiveBranch::OutputSize(
    int device,
    GstVideoFormat format,
    int width,
    int height) {
  if (!gst_is_initialized() || width < 2 || height < 2 ||
      (format != GST_VIDEO_FORMAT_NV12 && format != GST_VIDEO_FORMAT_P010_10LE))
    return absl::InvalidArgumentError("Stitched HEVC requires a positive canvas and NV12 or P010");
  auto render = gpu::VaOutputPool::RenderNodeForDevice(device);
  if (!render.ok())
    return render.status();
  Bin encoder(gpu::MakeVaElement("h265enc", *render), gst_object_unref);
  if (!encoder)
    return absl::UnavailableError("No VA HEVC encoder on the selected HIP device");
  Pad pad(gst_element_get_static_pad(encoder.get(), "sink"), gst_object_unref);
  Caps filter(
      gst_caps_new_simple(
          "video/x-raw",
          "format",
          G_TYPE_STRING,
          "DMA_DRM",
          "drm-format",
          G_TYPE_STRING,
          format == GST_VIDEO_FORMAT_NV12 ? "NV12" : "P010",
          nullptr),
      gst_caps_unref);
  gst_caps_set_features(filter.get(), 0, gst_caps_features_new("memory:DMABuf", nullptr));
  Caps supported(pad ? gst_pad_query_caps(pad.get(), filter.get()) : nullptr, gst_caps_unref);
  std::optional<std::pair<guint, guint>> largest;
  for (guint i = 0; supported && i < gst_caps_get_size(supported.get()); ++i) {
    const auto* section = gst_caps_get_structure(supported.get(), i);
    EncoderDimensionLimits limits;
    if (!Bounds(section, "width", limits.min_width, limits.max_width) ||
        !Bounds(section, "height", limits.min_height, limits.max_height))
      continue;
    const auto fit = fit_encoder_dimensions(width, height, limits);
    if (fit && (!largest || guint64(fit->first) * fit->second > guint64(largest->first) * largest->second))
      largest = fit;
  }
  if (!largest)
    return absl::InvalidArgumentError("The selected VA HEVC encoder cannot fit this panorama and linear format");
  return std::make_pair(static_cast<int>(largest->first), static_cast<int>(largest->second));
}

absl::StatusOr<unsigned> VaStitchedArchiveBranch::MaximumBitrateKbps(int device) {
  if (!gst_is_initialized())
    return absl::FailedPreconditionError("GStreamer is not initialized");
  auto render = gpu::VaOutputPool::RenderNodeForDevice(device);
  if (!render.ok())
    return render.status();
  Bin encoder(gpu::MakeVaElement("h265enc", *render), gst_object_unref);
  if (!encoder)
    return absl::UnavailableError("No VA HEVC encoder on the selected HIP device");
  // The property the sink sets, in the encoder's own unit.
  auto* property = g_object_class_find_property(G_OBJECT_GET_CLASS(encoder.get()), "bitrate");
  if (!property || !G_IS_PARAM_SPEC_UINT(property) || !G_PARAM_SPEC_UINT(property)->maximum)
    return absl::UnavailableError("The selected VA HEVC encoder does not state its highest bitrate");
  return G_PARAM_SPEC_UINT(property)->maximum;
}

absl::StatusOr<std::unique_ptr<VaStitchedArchiveBranch>> VaStitchedArchiveBranch::Create(
    const VaProgramSinkConfig& panorama,
    std::optional<VaBridgeAudio> audio,
    guint queue_frames,
    guint max_pending_events,
    ArchiveInterpolation interpolation,
    VaProgramBridge::FrameCompleted completed,
    std::optional<VaBridgeRinkMap> rink_map) {
  if (!queue_frames || !max_pending_events || !panorama.video.finfo || panorama.kind != VaProgramSinkKind::kHevcMp4)
    return absl::InvalidArgumentError("The stitched archive needs a hardware HEVC sink and positive queue bounds");
  const auto format = GST_VIDEO_INFO_FORMAT(&panorama.video);
  const auto fit = OutputSize(panorama.device, format, panorama.video.width, panorama.video.height);
  if (!fit.ok())
    return fit.status();
  auto output = panorama;
  // Recompute plane offsets, strides and allocation size for the fitted surface.
  if (!gst_video_info_set_format(&output.video, format, fit->first, fit->second))
    return absl::InvalidArgumentError("Cannot describe the fitted archive surface");
  output.video.fps_n = panorama.video.fps_n;
  output.video.fps_d = panorama.video.fps_d;
  // The native archive caps use square pixels for the fitted panorama.
  output.video.interlace_mode = panorama.video.interlace_mode;
  output.video.colorimetry = panorama.video.colorimetry;
  output.video.chroma_site = panorama.video.chroma_site;

  if (!register_hstream_batch_demux())
    return absl::FailedPreconditionError("Cannot register the stitched archive demux");
  Bin bin(gst_bin_new(nullptr), gst_object_unref);
  gst_object_ref_sink(bin.get());
  auto* queue = gst_element_factory_make("queue", nullptr);
  if (!queue)
    return absl::UnavailableError("Cannot create the stitched archive queue");
  gst_bin_add(GST_BIN(bin.get()), queue);
  g_object_set(queue, "max-size-buffers", queue_frames, "max-size-time", guint64(0), "max-size-bytes", 0U, nullptr);
  auto* demux = gst_element_factory_make("hstreambatchdemux", nullptr);
  if (!demux)
    return absl::UnavailableError("Cannot create the stitched archive demux");
  gst_bin_add(GST_BIN(bin.get()), demux);
  auto* handoff = NewProgramHandoffSink(max_pending_events);
  gst_bin_add(GST_BIN(bin.get()), handoff);
  Pad entry(gst_element_get_static_pad(queue, "sink"), gst_object_unref);
  Pad picture(gst_element_request_pad_simple(demux, "src_0"), gst_object_unref);
  Pad sink(gst_element_get_static_pad(handoff, "sink"), gst_object_unref);
  if (!gst_element_link(queue, demux) || !picture || gst_pad_link(picture.get(), sink.get()) != GST_PAD_LINK_OK ||
      !gst_element_add_pad(bin.get(), gst_ghost_pad_new("sink", entry.get())))
    return absl::FailedPreconditionError("Cannot link the stitched archive branch");
  auto bridge = VaProgramBridge::CreateStitchedArchive(
      handoff,
      output,
      std::move(audio),
      {panorama.video.width, panorama.video.height},
      interpolation,
      std::move(completed),
      std::move(rink_map));
  if (!bridge.ok())
    return bridge.status();
  return std::unique_ptr<VaStitchedArchiveBranch>(new VaStitchedArchiveBranch(std::move(bin), std::move(*bridge)));
}
} // namespace hm::program
