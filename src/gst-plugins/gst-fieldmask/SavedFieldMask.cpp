#include "SavedFieldMask.h"

#include <gst/base/gstbasetransform.h>
#include <gst/video/video.h>
#include <gstnvdsmeta.h>

#include <cmath>
#include <memory>

#include "PlayedMaskReader.h"
#include "dsfieldmask_lib.h"
#include "hstream/src/libs/common/GameStorage.h"

namespace {

struct HmFieldMask {
  GstBaseTransform parent;
  DsFieldMaskInitParams* settings;
  DsFieldMaskCtx* context;
  GstVideoInfo video;
};
struct HmFieldMaskClass {
  GstBaseTransformClass parent;
};
G_DEFINE_TYPE(HmFieldMask, hm_field_mask, GST_TYPE_BASE_TRANSFORM)

absl::Status Process(HmFieldMask* self, GstBuffer* buffer) {
  auto* batch = gst_buffer_get_nvds_batch_meta(buffer);
  if (!self->context || !self->video.finfo || !batch || batch->num_frames_in_batch != 1 || !batch->frame_meta_list ||
      batch->frame_meta_list->next || !batch->frame_meta_list->data)
    return absl::InvalidArgumentError("Rink pruning requires one negotiated stitched panorama");
  auto* frame = static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data);
  if (frame->base_meta.batch_meta != batch || frame->batch_id != 0 ||
      frame->source_frame_width != static_cast<guint>(self->video.width) ||
      frame->source_frame_height != static_cast<guint>(self->video.height) ||
      frame->pipeline_width != frame->source_frame_width || frame->pipeline_height != frame->source_frame_height)
    return absl::InvalidArgumentError("Rink pruning requires frame geometry matching the negotiated panorama");
  // Saved-mask pruning uses the CPU calibration image and the SDK object list.
  // It needs neither a mapping of the batch descriptor nor access to GPU pixels.
  return hm::fieldmask::ProcessPlayedFrame(frame, self->context);
}

void hm_field_mask_class_init(HmFieldMaskClass* klass) {
  auto* element = GST_ELEMENT_CLASS(klass);
  gst_element_class_set_static_metadata(
      element,
      "Saved panorama rink mask",
      "Filter/Video",
      "Prune detections and attach the rink geometry",
      "HockeyMONStream");
  static GstStaticPadTemplate sink = GST_STATIC_PAD_TEMPLATE(
      "sink",
      GST_PAD_SINK,
      GST_PAD_ALWAYS,
      GST_STATIC_CAPS("video/x-raw(memory:NVMM), format=(string){ RGBA, RGB10A2_LE, BGR10A2_LE }"));
  static GstStaticPadTemplate src = GST_STATIC_PAD_TEMPLATE(
      "src",
      GST_PAD_SRC,
      GST_PAD_ALWAYS,
      GST_STATIC_CAPS("video/x-raw(memory:NVMM), format=(string){ RGBA, RGB10A2_LE, BGR10A2_LE }"));
  gst_element_class_add_static_pad_template(element, &sink);
  gst_element_class_add_static_pad_template(element, &src);

  auto* transform = GST_BASE_TRANSFORM_CLASS(klass);
  transform->transform_ip_on_passthrough = TRUE;
  transform->start = [](GstBaseTransform* base) -> gboolean {
    auto* self = reinterpret_cast<HmFieldMask*>(base);
    if (!self->settings) {
      GST_ELEMENT_ERROR(self, CORE, STATE_CHANGE, ("hmfieldmask needs a configured saved rink mask"), (nullptr));
      return FALSE;
    }
    try {
      self->context = DsFieldMaskCtxInit(self->settings);
      gst_video_info_init(&self->video);
      return TRUE;
    } catch (const std::exception& e) {
      GST_ELEMENT_ERROR(self, RESOURCE, FAILED, ("%s", e.what()), (nullptr));
      return FALSE;
    }
  };
  transform->stop = [](GstBaseTransform* base) -> gboolean {
    auto* self = reinterpret_cast<HmFieldMask*>(base);
    DsFieldMaskCtxDeinit(self->context);
    self->context = nullptr;
    return TRUE;
  };
  transform->set_caps = [](GstBaseTransform* base, GstCaps* in, GstCaps* out) -> gboolean {
    auto* self = reinterpret_cast<HmFieldMask*>(base);
    GstVideoInfo info{};
    if (!gst_caps_is_fixed(in) || !gst_caps_is_equal(in, out) ||
        !gst_caps_features_contains(gst_caps_get_features(in, 0), "memory:NVMM") ||
        !gst_video_info_from_caps(&info, in) || info.interlace_mode != GST_VIDEO_INTERLACE_MODE_PROGRESSIVE)
      return FALSE;
    self->video = info;
    return TRUE;
  };
  transform->transform_ip = [](GstBaseTransform* base, GstBuffer* buffer) -> GstFlowReturn {
    try {
      const auto status = Process(reinterpret_cast<HmFieldMask*>(base), buffer);
      if (status.ok())
        return GST_FLOW_OK;
      GST_ELEMENT_ERROR(base, STREAM, FAILED, ("%s", status.ToString().c_str()), (nullptr));
    } catch (const std::exception& e) {
      GST_ELEMENT_ERROR(base, STREAM, FAILED, ("%s", e.what()), (nullptr));
    }
    return GST_FLOW_ERROR;
  };
  G_OBJECT_CLASS(klass)->finalize = [](GObject* object) {
    auto* self = reinterpret_cast<HmFieldMask*>(object);
    DsFieldMaskCtxDeinit(self->context);
    delete self->settings;
    G_OBJECT_CLASS(hm_field_mask_parent_class)->finalize(object);
  };
}

void hm_field_mask_init(HmFieldMask* self) {
  gst_base_transform_set_passthrough(GST_BASE_TRANSFORM(self), TRUE);
}

} // namespace

namespace hm::program {

absl::StatusOr<GstElement*> CreateSavedFieldMask(
    const std::filesystem::path& game,
    float raise_center_by_height,
    float lower_bottom_by_height,
    const std::string& expected_mask_fingerprint) {
  if (game.empty() || !std::isfinite(raise_center_by_height) || !std::isfinite(lower_bottom_by_height))
    return absl::InvalidArgumentError("Rink pruning requires a game directory and finite box offsets");
  auto settings = std::make_unique<DsFieldMaskInitParams>();
  settings->detection_mask_file = game_storage::StatePath(game, "rink_mask_0.png").string();
  settings->raise_bbox_center_by_height_ratio = raise_center_by_height;
  settings->lower_bbox_bottom_by_height_ratio = lower_bottom_by_height;
  settings->require_existing_mask = true;
  settings->expected_mask_fingerprint = expected_mask_fingerprint;
  static const bool registered = gst_plugin_register_static(
      GST_VERSION_MAJOR,
      GST_VERSION_MINOR,
      "hstreamfieldmask",
      "Saved panorama rink mask",
      [](GstPlugin* plugin) {
        return gst_element_register(plugin, "hmfieldmask", GST_RANK_NONE, hm_field_mask_get_type());
      },
      "1.0",
      "GPL",
      "HockeyMONStream",
      "HockeyMONStream",
      "https://github.com/cjolivier01/HockeyMONStream");
  if (!registered)
    return absl::UnavailableError("Cannot register the saved panorama rink mask");
  auto* element = gst_element_factory_make("hmfieldmask", nullptr);
  if (!element || G_OBJECT_TYPE(element) != hm_field_mask_get_type()) {
    if (element)
      gst_object_unref(element);
    return absl::UnavailableError("The active hmfieldmask factory must provide the saved panorama rink mask");
  }
  reinterpret_cast<HmFieldMask*>(element)->settings = settings.release();
  return element;
}

} // namespace hm::program
