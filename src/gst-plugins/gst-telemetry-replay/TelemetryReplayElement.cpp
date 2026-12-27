#include "hstream/src/gst-plugins/gst-telemetry-replay/TelemetryReplayElement.h"

#include <gst/base/gstbasetransform.h>
#include <gst/video/video.h>
#include <gstnvdsmeta.h>
#include <opencv2/imgcodecs.hpp>

#include <algorithm>
#include <utility>

#include "absl/cleanup/cleanup.h"
#include "hstream/src/gst-plugins/gst-fieldmask/fieldmask_payload.h"
#include "hstream/src/libs/common/DetectionSnapshotMeta.h"
#include "hstream/src/libs/common/PlannedCameraMeta.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

namespace {
struct State {
  std::shared_ptr<hm::recording::TelemetryReplay> recording;
  hm::gst::TelemetryReplayStage stage;
  int component_id;
  GstVideoInfo caps{};
  bool clock_ready = false;
  bool end_sent = false;
  cv::Mat checked_mask;

  absl::Status Process(GstBuffer* buffer) {
    auto* batch = gst_buffer_get_nvds_batch_meta(buffer);
    if (!batch || batch->num_frames_in_batch != 1 || !batch->frame_meta_list || batch->frame_meta_list->next ||
        !batch->frame_meta_list->data)
      return absl::InvalidArgumentError("Telemetry replay requires one stitched panorama frame");
    nvds_acquire_meta_lock(batch);
    auto unlock = absl::MakeCleanup([&] { nvds_release_meta_lock(batch); });
    auto* frame = static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data);
    const auto* generation = hm::stitching::find_stitched_output_generation_meta(frame);
    if (!generation || generation->generation() != recording->output_generation())
      return absl::FailedPreconditionError("Historical observations do not match this frame's stitching calibration");
    if (!caps.finfo || frame->batch_id != 0 || !GST_CLOCK_TIME_IS_VALID(frame->buf_pts) || !frame->source_frame_width ||
        !frame->source_frame_height)
      return absl::InvalidArgumentError("Telemetry replay received invalid panorama geometry or time");
    if (!clock_ready) {
      const auto status =
          recording->ConfigureClock(caps.fps_n, caps.fps_d, frame->source_frame_width, frame->source_frame_height);
      if (!status.ok())
        return status;
      clock_ready = true;
    }
    // The outer time-limit stop drains queued video asynchronously. End this
    // replacement stage at the selected boundary before reading another row.
    if (const auto end = recording->end_pts_ns(); end && frame->buf_pts >= *end)
      return absl::OutOfRangeError("Historical telemetry range complete");
    const auto sample = recording->Read(frame->buf_pts);
    if (!sample.ok())
      return sample.status();
    const bool tracks = stage == hm::gst::TelemetryReplayStage::kTracking;
    if (tracks) {
      const auto* payload = hm::fieldmask::FieldMaskPayload::get_payload<hm::fieldmask::FieldMaskPayload>(frame);
      if (!payload || payload->mask().empty())
        return absl::FailedPreconditionError("Historical tracks require the current rink mask");
      const auto& mask = payload->mask();
      if (checked_mask.data != mask.data) {
        // The immutable CPU calibration mask is already held by field masking.
        // This check runs once per mask and never accesses a video surface.
        std::vector<unsigned char> png;
        if (!cv::imencode(".png", mask, png))
          return absl::InternalError("Cannot verify the current rink mask");
        gchar* digest = g_compute_checksum_for_data(G_CHECKSUM_SHA256, png.data(), png.size());
        const bool same = digest && recording->mask_sha256() == digest;
        g_free(digest);
        if (!same)
          return absl::FailedPreconditionError(
              "Historical tracks were filtered with another rink mask; reuse detections instead");
        checked_mask = mask;
      }
      if (!hm::detection_snapshot::find_meta(batch, frame))
        return absl::FailedPreconditionError("Track replay requires its historical detection stage");
    } else if (frame->obj_meta_list || hm::detection_snapshot::find_meta(batch, frame)) {
      return absl::FailedPreconditionError("Detection replay replaces inference; incoming detections are not allowed");
    }
    if (tracks)
      while (frame->obj_meta_list)
        nvds_remove_obj_meta_from_frame(frame, static_cast<NvDsObjectMeta*>(frame->obj_meta_list->data));
    const auto& objects = tracks ? sample->tracks : sample->detections;
    const float scale_x = float(caps.width) / frame->source_frame_width;
    const float scale_y = float(caps.height) / frame->source_frame_height;
    // The SDK prepends objects. Restore the exact archived metadata order.
    for (auto it = objects.rbegin(); it != objects.rend(); ++it) {
      auto* object = nvds_acquire_obj_meta_from_pool(batch);
      if (!object)
        return absl::ResourceExhaustedError("Cannot allocate historical object metadata");
      const auto& box = *it;
      const NvBbox_Coords coordinates{box.left * scale_x, box.top * scale_y, box.width * scale_x, box.height * scale_y};
      object->unique_component_id = component_id;
      object->class_id = box.class_id;
      object->object_id = tracks ? box.id : UNTRACKED_OBJECT_ID;
      object->confidence = box.score;
      object->tracker_confidence = tracks ? box.score : -0.1f;
      g_strlcpy(object->obj_label, recording->labels().at(box.class_id).c_str(), sizeof(object->obj_label));
      object->rect_params.left = coordinates.left;
      object->rect_params.top = coordinates.top;
      object->rect_params.width = coordinates.width;
      object->rect_params.height = coordinates.height;
      if (tracks)
        object->tracker_bbox_info.org_bbox_coords = coordinates;
      else
        object->detector_bbox_info.org_bbox_coords = coordinates;
      nvds_add_obj_meta_to_frame(frame, object, nullptr);
    }
    frame->bInferDone = sample->inferred;
    if (!tracks && !hm::detection_snapshot::add_meta(batch, component_id))
      return absl::ResourceExhaustedError("Cannot preserve historical detector metadata");
    // A recording whose camera was planned gives each frame its Program frame, for the play tracker downstream.
    // The plan is in the recording's stitched pixels, which ConfigureClock held to this frame's source size.
    if (tracks && sample->camera &&
        !hm::planned_camera::add_meta(
            batch, frame, {sample->camera->left, sample->camera->top, sample->camera->width, sample->camera->height}))
      return absl::ResourceExhaustedError("Cannot attach the planned camera to its frame");
    return absl::OkStatus();
  }
};

struct HmTelemetryReplay {
  GstBaseTransform parent;
  State* state;
};
struct HmTelemetryReplayClass {
  GstBaseTransformClass parent;
};
G_DEFINE_TYPE(HmTelemetryReplay, hm_telemetry_replay, GST_TYPE_BASE_TRANSFORM)

void hm_telemetry_replay_class_init(HmTelemetryReplayClass* klass) {
  G_OBJECT_CLASS(klass)->finalize = [](GObject* object) {
    delete reinterpret_cast<HmTelemetryReplay*>(object)->state;
    G_OBJECT_CLASS(hm_telemetry_replay_parent_class)->finalize(object);
  };
  auto* element = GST_ELEMENT_CLASS(klass);
  gst_element_class_set_static_metadata(
      element,
      "Historical detections and tracks",
      "Filter/Metadata",
      "Replace inference or tracking with validated telemetry without touching video",
      "HockeyMONStream");
  static GstStaticPadTemplate sink =
      GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS("video/x-raw(memory:NVMM)"));
  static GstStaticPadTemplate src =
      GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS("video/x-raw(memory:NVMM)"));
  gst_element_class_add_static_pad_template(element, &sink);
  gst_element_class_add_static_pad_template(element, &src);
  auto* transform = GST_BASE_TRANSFORM_CLASS(klass);
  transform->transform_ip_on_passthrough = TRUE;
  transform->start = [](GstBaseTransform* base) -> gboolean {
    auto* self = reinterpret_cast<HmTelemetryReplay*>(base);
    if (!self->state) {
      GST_ELEMENT_ERROR(self, RESOURCE, SETTINGS, ("Telemetry replay has no validated recording"), (nullptr));
      return FALSE;
    }
    self->state->clock_ready = false;
    self->state->end_sent = false;
    self->state->checked_mask.release();
    return TRUE;
  };
  transform->set_caps = [](GstBaseTransform* base, GstCaps* input, GstCaps* output) -> gboolean {
    auto* state = reinterpret_cast<HmTelemetryReplay*>(base)->state;
    return state && gst_caps_is_equal(input, output) && gst_caps_is_fixed(input) &&
        gst_video_info_from_caps(&state->caps, input) && state->caps.fps_n > 0 && state->caps.fps_d > 0;
  };
  transform->sink_event = [](GstBaseTransform* base, GstEvent* event) -> gboolean {
    auto* self = reinterpret_cast<HmTelemetryReplay*>(base);
    if (GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_STOP && self->state)
      self->state->clock_ready = false;
    return GST_BASE_TRANSFORM_CLASS(hm_telemetry_replay_parent_class)->sink_event(base, event);
  };
  transform->transform_ip = [](GstBaseTransform* base, GstBuffer* buffer) -> GstFlowReturn {
    auto* self = reinterpret_cast<HmTelemetryReplay*>(base);
    try {
      const auto status = self->state->Process(buffer);
      if (status.ok())
        return GST_FLOW_OK;
      if (absl::IsOutOfRange(status)) {
        if (!self->state->end_sent) {
          self->state->end_sent = true;
          gst_element_post_message(
              GST_ELEMENT(self),
              gst_message_new_application(
                  GST_OBJECT(self), gst_structure_new_empty("hstream-telemetry-range-complete")));
        }
        // Keep accepting the source's ordered EOS while the application drains
        // every branch. An early EOS here would strand audio/preview branches.
        return GST_BASE_TRANSFORM_FLOW_DROPPED;
      }
      GST_ELEMENT_ERROR(self, STREAM, FAILED, ("%s", status.ToString().c_str()), (nullptr));
    } catch (const std::exception& error) {
      GST_ELEMENT_ERROR(self, STREAM, FAILED, ("%s", error.what()), (nullptr));
    }
    return GST_FLOW_ERROR;
  };
}
void hm_telemetry_replay_init(HmTelemetryReplay* self) {
  self->state = nullptr;
  gst_base_transform_set_in_place(GST_BASE_TRANSFORM(self), TRUE);
  gst_base_transform_set_passthrough(GST_BASE_TRANSFORM(self), TRUE);
}
} // namespace

namespace hm::gst {
absl::StatusOr<GstElement*> CreateTelemetryReplayElement(
    std::shared_ptr<recording::TelemetryReplay> recording,
    TelemetryReplayStage stage,
    int component_id,
    const char* name) {
  if (!recording || component_id <= 0 ||
      (stage == TelemetryReplayStage::kTracking && recording->mode() != recording::ReplayMode::kTracks))
    return absl::InvalidArgumentError("Invalid historical metadata stage");
  static const bool registered =
      gst_element_register(nullptr, "hmtelemetryreplay", GST_RANK_NONE, hm_telemetry_replay_get_type());
  if (!registered)
    return absl::InternalError("Cannot register telemetry replay plugin");
  auto* element = gst_element_factory_make("hmtelemetryreplay", name);
  if (!element)
    return absl::InternalError("Cannot create telemetry replay plugin");
  reinterpret_cast<HmTelemetryReplay*>(element)->state = new State{std::move(recording), stage, component_id};
  return element;
}
} // namespace hm::gst
