#include "hstream/src/gst-plugins/gst-hminfer/PanoramaInfer.h"

#include <gst/base/gstbasetransform.h>
#include <gst/video/video.h>
#include <gstnvdsmeta.h>

#include "absl/cleanup/cleanup.h"
#include "hstream/src/libs/detection/PanoramaDetectionMeta.h"
#include "hstream/src/libs/gpu/Image.h"
#include "hstream/src/libs/gpu/vaapi/PackedHipSurface.h"
#include "hstream/src/libs/program/AmdVideoStages.h"
#include "hstream/src/libs/program/HipDetectorConfig.h"

namespace {
std::optional<hm::gpu::PixelFormat> PackedFormat(GstVideoFormat format) {
  using hm::gpu::PixelFormat;
  switch (format) {
    case GST_VIDEO_FORMAT_RGBA:
      return PixelFormat::kRgba8;
    case GST_VIDEO_FORMAT_RGB10A2_LE:
      return PixelFormat::kRgb10A2;
    case GST_VIDEO_FORMAT_BGR10A2_LE:
      return PixelFormat::kBgr10A2;
    default:
      return std::nullopt;
  }
}
struct State {
  std::unique_ptr<hm::program::AmdDetector> detector;
  hm::program::StreamingDetectorSettings settings;
  int device;
  unsigned remaining = 0;
  GstVideoInfo negotiated{};

  absl::Status Process(GstBuffer* input) {
    auto* batch = gst_buffer_get_nvds_batch_meta(input);
    if (!batch || batch->num_frames_in_batch != 1 || !batch->frame_meta_list || batch->frame_meta_list->next ||
        !batch->frame_meta_list->data)
      return absl::InvalidArgumentError("hminfer requires a single stitched panorama frame");
    const auto* frame = static_cast<const NvDsFrameMeta*>(batch->frame_meta_list->data);
    if (!negotiated.finfo || frame->batch_id != 0 ||
        frame->source_frame_width != static_cast<unsigned>(negotiated.width) ||
        frame->source_frame_height != static_cast<unsigned>(negotiated.height) ||
        frame->pipeline_width != frame->source_frame_width || frame->pipeline_height != frame->source_frame_height)
      return absl::InvalidArgumentError("Panorama frame metadata disagrees with negotiated geometry");
    if (gst_buffer_n_memory(input) != 1 || gst_buffer_get_size(input) != sizeof(NvBufSurface))
      return absl::InvalidArgumentError("Invalid panorama surface descriptor size");
    GstMapInfo descriptor = GST_MAP_INFO_INIT;
    if (!gst_buffer_map(input, &descriptor, GST_MAP_READ))
      return absl::InvalidArgumentError("Cannot map the panorama surface descriptor");
    auto unmap = absl::MakeCleanup([&] { gst_buffer_unmap(input, &descriptor); });
    const auto& surface = *reinterpret_cast<const NvBufSurface*>(descriptor.data);
    if (surface.gpuId != static_cast<unsigned>(device) || surface.numFilled != 1)
      return absl::InvalidArgumentError("Panorama requires one filled surface on the detector GPU");
    auto rgb = hm::gpu::DescribePackedHipSurface(surface);
    if (!rgb.ok())
      return rgb.status();
    const auto format = PackedFormat(GST_VIDEO_INFO_FORMAT(&negotiated));
    if (rgb->width != negotiated.width || rgb->height != negotiated.height || rgb->format != format)
      return absl::InvalidArgumentError("Panorama surface disagrees with negotiated geometry or format");
    const hm::gpu::Image image{rgb->data, nullptr, rgb->pitch, 0, rgb->width, rgb->height, rgb->format};
    if (!hm::gpu::ValidateImage(image))
      return absl::InvalidArgumentError("Invalid packed panorama alignment or address extent");
    if (remaining) {
      --remaining;
      return hm::detection::AddPanoramaDetections(batch, settings.component_id, settings.labels, {}, false);
    }
    auto detections = detector->Process(image, device);
    if (!detections.ok())
      return detections.status();
    remaining = settings.interval;
    return hm::detection::AddPanoramaDetections(batch, settings.component_id, settings.labels, *detections, true);
  }
};

struct HmInfer {
  GstBaseTransform parent;
  State* state;
};
struct HmInferClass {
  GstBaseTransformClass parent;
};
G_DEFINE_TYPE(HmInfer, hm_infer, GST_TYPE_BASE_TRANSFORM)

void hm_infer_class_init(HmInferClass* klass) {
  auto* object = G_OBJECT_CLASS(klass);
  object->finalize = [](GObject* obj) {
    delete reinterpret_cast<HmInfer*>(obj)->state;
    G_OBJECT_CLASS(hm_infer_parent_class)->finalize(obj);
  };
  auto* element = GST_ELEMENT_CLASS(klass);
  gst_element_class_set_static_metadata(
      element,
      "Panorama primary inference",
      "Filter/Video",
      "Detect objects on a GPU-resident panorama",
      "HockeyMONStream");
  static GstStaticPadTemplate sink = GST_STATIC_PAD_TEMPLATE(
      "sink",
      GST_PAD_SINK,
      GST_PAD_ALWAYS,
      GST_STATIC_CAPS("video/x-raw(memory:NVMM), format=(string){RGBA, RGB10A2_LE, BGR10A2_LE}"));
  static GstStaticPadTemplate src = GST_STATIC_PAD_TEMPLATE(
      "src",
      GST_PAD_SRC,
      GST_PAD_ALWAYS,
      GST_STATIC_CAPS("video/x-raw(memory:NVMM), format=(string){RGBA, RGB10A2_LE, BGR10A2_LE}"));
  gst_element_class_add_static_pad_template(element, &sink);
  gst_element_class_add_static_pad_template(element, &src);
  auto* transform = GST_BASE_TRANSFORM_CLASS(klass);
  transform->transform_ip_on_passthrough = TRUE;
  transform->start = [](GstBaseTransform* base) -> gboolean {
    auto* self = reinterpret_cast<HmInfer*>(base);
    if (!self->state) {
      GST_ELEMENT_ERROR(self, CORE, STATE_CHANGE, ("hminfer requires a prepared model"), (nullptr));
      return FALSE;
    }
    self->state->remaining = 0;
    gst_video_info_init(&self->state->negotiated);
    return TRUE;
  };
  transform->set_caps = [](GstBaseTransform* base, GstCaps* input, GstCaps* output) -> gboolean {
    auto* state = reinterpret_cast<HmInfer*>(base)->state;
    GstVideoInfo info{};
    if (!state || !gst_caps_is_equal(input, output) || !gst_caps_is_fixed(input) ||
        !gst_caps_features_contains(gst_caps_get_features(input, 0), "memory:NVMM") ||
        !gst_video_info_from_caps(&info, input) || info.interlace_mode != GST_VIDEO_INTERLACE_MODE_PROGRESSIVE ||
        !PackedFormat(GST_VIDEO_INFO_FORMAT(&info)))
      return FALSE;
    state->negotiated = info;
    return TRUE;
  };
  transform->sink_event = [](GstBaseTransform* base, GstEvent* event) -> gboolean {
    auto* state = reinterpret_cast<HmInfer*>(base)->state;
    if (GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_STOP && state)
      state->remaining = 0;
    return GST_BASE_TRANSFORM_CLASS(hm_infer_parent_class)->sink_event(base, event);
  };
  transform->transform_ip = [](GstBaseTransform* base, GstBuffer* input) -> GstFlowReturn {
    auto* self = reinterpret_cast<HmInfer*>(base);
    try {
      const auto status = self->state->Process(input);
      if (status.ok())
        return GST_FLOW_OK;
      GST_ELEMENT_ERROR(self, STREAM, FAILED, ("%s", status.ToString().c_str()), (nullptr));
    } catch (const std::exception& error) {
      GST_ELEMENT_ERROR(self, STREAM, FAILED, ("%s", error.what()), (nullptr));
    }
    return GST_FLOW_ERROR;
  };
}
void hm_infer_init(HmInfer* self) {
  gst_base_transform_set_passthrough(GST_BASE_TRANSFORM(self), TRUE);
}
} // namespace

namespace hm::program {
absl::StatusOr<GstElement*> CreatePanoramaInfer(
    const std::filesystem::path& inference_file,
    const YAML::Node& inference,
    int device,
    size_t maximum_io_bytes,
    std::optional<gpu::MigraphxCacheConfig> cache,
    std::optional<detection::TileInferenceSettings> tiling,
    const std::function<bool()>& cancelled) {
  static const bool registered = gst_plugin_register_static(
      GST_VERSION_MAJOR,
      GST_VERSION_MINOR,
      "hstreaminfer",
      "HockeyMONStream panorama primary detection",
      [](GstPlugin* plugin) { return gst_element_register(plugin, "hminfer", GST_RANK_NONE, hm_infer_get_type()); },
      "1.0",
      "GPL",
      "HockeyMONStream",
      "HockeyMONStream",
      "https://github.com/cjolivier01/HockeyMONStream");
  if (!registered)
    return absl::UnavailableError("Cannot register the panorama inference element");
  auto settings = PrepareStreamingDetector(inference_file, inference, cancelled, tiling);
  if (!settings.ok())
    return settings.status();
  auto config = MakeHipDetectorConfig(settings->model, device, maximum_io_bytes, std::move(cache), tiling);
  config.primary_gie = true;
  auto detector = AmdDetector::Create(config);
  if (!detector.ok())
    return detector.status();
  if (cancelled && cancelled())
    return absl::CancelledError("Panorama detector preparation cancelled");
  auto state = std::make_unique<State>(State{std::move(*detector), std::move(*settings), device});
  auto* element = gst_element_factory_make("hminfer", nullptr);
  if (!element || G_OBJECT_TYPE(element) != hm_infer_get_type()) {
    if (element)
      gst_object_unref(element);
    return absl::UnavailableError("The active hminfer factory must provide the prepared panorama detector");
  }
  reinterpret_cast<HmInfer*>(element)->state = state.release();
  return element;
}

absl::StatusOr<PanoramaInferModel> DescribePanoramaInfer(GstElement* infer) {
  if (!infer || G_OBJECT_TYPE(infer) != hm_infer_get_type() || !reinterpret_cast<HmInfer*>(infer)->state)
    return absl::InvalidArgumentError("Not a prepared panorama detector element");
  const auto& state = *reinterpret_cast<HmInfer*>(infer)->state;
  return PanoramaInferModel{state.settings.model.onnx, state.settings.component_id, state.detector->program_key()};
}
} // namespace hm::program
