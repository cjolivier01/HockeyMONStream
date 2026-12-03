#include "hstream/src/gst-plugins/gst-hmtracker/PanoramaTracker.h"

#include <gst-nvevent.h>
#include <gst/base/gstbasetransform.h>
#include <gst/video/video.h>
#include <gstnvdsmeta.h>

#include <algorithm>
#include <cstring>
#include <optional>
#include <unordered_map>

#include "absl/cleanup/cleanup.h"

namespace {
struct State {
  std::unique_ptr<hm::tracking::NativeTracker> tracker;
  int component_id;
  size_t maximum_tracks;
  GstVideoInfo info{};
  std::optional<guint> pad;
  std::unordered_map<uint64_t, std::string> labels;

  void Reset() {
    tracker->Reset();
    pad.reset();
    labels.clear();
  }

  absl::Status Process(GstBuffer* buffer) {
    auto* batch = gst_buffer_get_nvds_batch_meta(buffer);
    if (!batch)
      return absl::InvalidArgumentError("hmtracker requires batch metadata");
    nvds_acquire_meta_lock(batch);
    auto unlock = absl::MakeCleanup([&] { nvds_release_meta_lock(batch); });
    if (batch->num_frames_in_batch != 1 || !batch->frame_meta_list || batch->frame_meta_list->next ||
        !batch->frame_meta_list->data)
      return absl::InvalidArgumentError("hmtracker requires one panorama frame");
    auto* frame = static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data);
    if (!info.finfo || frame->batch_id != 0 || frame->frame_num < 0 || (pad && *pad != frame->pad_index) ||
        frame->pipeline_width != static_cast<unsigned>(info.width) ||
        frame->pipeline_height != static_cast<unsigned>(info.height))
      return absl::InvalidArgumentError("Invalid panorama dimensions, frame number or tracker pad");
    std::vector<NvDsObjectMeta*> objects;
    std::vector<NvDsObjectMeta*> children;
    std::vector<hm::detection::Proposal> boxes;
    // nvds_add_obj_meta_to_frame prepends. Read the surviving detections in
    // publication order so track creation and assignment ties match Update.
    for (auto* node = g_list_last(frame->obj_meta_list); node; node = node->prev) {
      auto* obj = static_cast<NvDsObjectMeta*>(node->data);
      if (!obj)
        return absl::InvalidArgumentError("Missing object metadata");
      if (obj->unique_component_id != component_id) {
        if (obj->parent && obj->parent->unique_component_id == component_id)
          children.push_back(obj);
        continue;
      }
      if (!frame->bInferDone || obj->parent || obj->object_id != UNTRACKED_OBJECT_ID)
        return absl::InvalidArgumentError("Expected untracked primary detections on an inferred frame");
      if (boxes.size() >= maximum_tracks)
        return absl::ResourceExhaustedError("Too many primary detections");
      const auto& r = obj->rect_params;
      boxes.push_back(
          {r.left,
           r.top,
           r.left + r.width,
           r.top + r.height,
           obj->confidence,
           obj->class_id,
           static_cast<uint32_t>(objects.size())});
      objects.push_back(obj);
    }
    auto tracks =
        frame->bInferDone ? tracker->Update(frame->frame_num, boxes) : tracker->PredictSkipped(frame->frame_num);
    if (!tracks.ok())
      return tracks.status();
    pad = frame->pad_index;
    if (frame->bInferDone)
      labels.clear();
    for (const auto& track : *tracks) {
      const auto& b = track.box;
      NvDsObjectMeta* obj = nullptr;
      if (frame->bInferDone) {
        obj = objects[b.source_index];
        labels.emplace(track.id, std::string(obj->obj_label, strnlen(obj->obj_label, sizeof(obj->obj_label))));
      }
      const float left = std::max(0.f, b.left), top = std::max(0.f, b.top);
      const float right = std::min(float(info.width), b.right), bottom = std::min(float(info.height), b.bottom);
      if (left >= right || top >= bottom)
        continue;
      if (obj) {
        objects[b.source_index] = nullptr;
      } else {
        obj = nvds_acquire_obj_meta_from_pool(batch);
        if (!obj)
          return absl::ResourceExhaustedError("Cannot acquire predicted object metadata");
        obj->class_id = b.class_id;
        obj->unique_component_id = component_id;
        g_strlcpy(obj->obj_label, labels.at(track.id).c_str(), sizeof(obj->obj_label));
        obj->confidence = -0.1f; // SDK marker for a tracker-only object.
        obj->detector_bbox_info.org_bbox_coords = {};
        nvds_add_obj_meta_to_frame(frame, obj, nullptr);
      }
      obj->object_id = track.id;
      // The geometric tracker has no appearance score. Use the last measured
      // confidence, including on predictions consumed by the camera policy.
      obj->tracker_confidence = b.confidence;
      obj->tracker_bbox_info.org_bbox_coords = {b.left, b.top, b.right - b.left, b.bottom - b.top};
      auto& rect = obj->rect_params;
      rect.left = left;
      rect.top = top;
      rect.width = right - left;
      rect.height = bottom - top;
    }
    // The SDK returns removed records to its pool. Keep secondary metadata
    // alive without a pointer into a primary record about to be recycled.
    for (auto* child : children)
      if (child->parent->object_id == UNTRACKED_OBJECT_ID)
        child->parent = nullptr;
    for (auto* obj : objects)
      if (obj)
        nvds_remove_obj_meta_from_frame(frame, obj);
    return absl::OkStatus();
  }
};

struct HmTracker {
  GstBaseTransform parent;
  State* state;
};
struct HmTrackerClass {
  GstBaseTransformClass parent;
};
G_DEFINE_TYPE(HmTracker, hm_tracker, GST_TYPE_BASE_TRANSFORM)

void hm_tracker_class_init(HmTrackerClass* klass) {
  G_OBJECT_CLASS(klass)->finalize = [](GObject* object) {
    delete reinterpret_cast<HmTracker*>(object)->state;
    G_OBJECT_CLASS(hm_tracker_parent_class)->finalize(object);
  };
  auto* element = GST_ELEMENT_CLASS(klass);
  gst_element_class_set_static_metadata(
      element,
      "Panorama object tracker",
      "Filter/Video",
      "Track primary panorama detections in batch metadata",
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
    auto* self = reinterpret_cast<HmTracker*>(base);
    if (!self->state) {
      GST_ELEMENT_ERROR(self, CORE, STATE_CHANGE, ("hmtracker requires prepared tracking settings"), (nullptr));
      return FALSE;
    }
    self->state->Reset();
    gst_video_info_init(&self->state->info);
    return TRUE;
  };
  transform->set_caps = [](GstBaseTransform* base, GstCaps* input, GstCaps* output) -> gboolean {
    auto* state = reinterpret_cast<HmTracker*>(base)->state;
    GstVideoInfo info{};
    if (!state || !gst_caps_is_equal(input, output) || !gst_caps_is_fixed(input) ||
        !gst_caps_features_contains(gst_caps_get_features(input, 0), "memory:NVMM") ||
        !gst_video_info_from_caps(&info, input) || info.interlace_mode != GST_VIDEO_INTERLACE_MODE_PROGRESSIVE ||
        (GST_VIDEO_INFO_FORMAT(&info) != GST_VIDEO_FORMAT_RGBA &&
         GST_VIDEO_INFO_FORMAT(&info) != GST_VIDEO_FORMAT_RGB10A2_LE &&
         GST_VIDEO_INFO_FORMAT(&info) != GST_VIDEO_FORMAT_BGR10A2_LE))
      return FALSE;
    if (state->info.finfo && (state->info.width != info.width || state->info.height != info.height))
      state->Reset();
    state->info = info;
    return TRUE;
  };
  transform->sink_event = [](GstBaseTransform* base, GstEvent* event) -> gboolean {
    auto* state = reinterpret_cast<HmTracker*>(base)->state;
    const auto type = static_cast<GstNvEventType>(GST_EVENT_TYPE(event));
    if (state && (type == GST_NVEVENT_PAD_ADDED || type == GST_NVEVENT_PAD_DELETED)) {
      guint id = G_MAXUINT;
      if (type == GST_NVEVENT_PAD_ADDED)
        gst_nvevent_parse_pad_added(event, &id);
      else
        gst_nvevent_parse_pad_deleted(event, &id);
      if (state->pad && *state->pad == id)
        state->Reset();
    }
    return GST_BASE_TRANSFORM_CLASS(hm_tracker_parent_class)->sink_event(base, event);
  };
  transform->transform_ip = [](GstBaseTransform* base, GstBuffer* buffer) -> GstFlowReturn {
    auto* self = reinterpret_cast<HmTracker*>(base);
    try {
      const auto status = self->state->Process(buffer);
      if (status.ok())
        return GST_FLOW_OK;
      GST_ELEMENT_ERROR(self, STREAM, FAILED, ("%s", status.ToString().c_str()), (nullptr));
    } catch (const std::exception& e) {
      GST_ELEMENT_ERROR(self, STREAM, FAILED, ("%s", e.what()), (nullptr));
    }
    return GST_FLOW_ERROR;
  };
}
void hm_tracker_init(HmTracker* self) {
  gst_base_transform_set_passthrough(GST_BASE_TRANSFORM(self), TRUE);
}
} // namespace

namespace hm::program {
absl::StatusOr<GstElement*> CreatePanoramaTracker(const tracking::TrackerConfig& config, int primary_component_id) {
  if (primary_component_id <= 0)
    return absl::InvalidArgumentError("Primary detector ID must be positive");
  auto tracker = tracking::NativeTracker::Create(config);
  if (!tracker.ok())
    return tracker.status();
  static const bool registered = gst_plugin_register_static(
      GST_VERSION_MAJOR,
      GST_VERSION_MINOR,
      "hstreamtracker",
      "HockeyMONStream panorama tracker",
      [](GstPlugin* plugin) { return gst_element_register(plugin, "hmtracker", GST_RANK_NONE, hm_tracker_get_type()); },
      "1.0",
      "GPL",
      "HockeyMONStream",
      "HockeyMONStream",
      "https://github.com/cjolivier01/HockeyMONStream");
  if (!registered)
    return absl::UnavailableError("Cannot register hmtracker");
  auto state = std::make_unique<State>(State{std::move(*tracker), primary_component_id, config.maximum_tracks});
  auto* element = gst_element_factory_make("hmtracker", nullptr);
  if (!element || G_OBJECT_TYPE(element) != hm_tracker_get_type()) {
    if (element)
      gst_object_unref(element);
    return absl::UnavailableError("Expected the prepared HStream tracker factory");
  }
  reinterpret_cast<HmTracker*>(element)->state = state.release();
  return element;
}
} // namespace hm::program
