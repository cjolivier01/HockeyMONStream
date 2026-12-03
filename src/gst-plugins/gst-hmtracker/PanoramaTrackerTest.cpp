// Replay the same primary frame sequence through the real AMD or NVIDIA
// element. Tracker-only frames have a separate detector snapshot on both.
#include <gst-nvevent.h>
#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gstnvdsmeta.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include "absl/cleanup/cleanup.h"
#include "hstream/src/libs/common/DetectionSnapshotMeta.h"
#include "hstream/src/libs/detection/PanoramaDetectionMeta.h"
#ifdef HM_TEST_NVDCF
#include <cuda_runtime_api.h>
#include <nvbufsurface.h>
#else
#include <gst/base/gstbasetransform.h>
#include "hstream/src/gst-plugins/gst-hmtracker/PanoramaTracker.h"
#endif

namespace {
constexpr int kWidth = 320, kHeight = 192, kComponent = 17;
constexpr float kLeft = 64, kTop = 48, kBoxWidth = 64, kBoxHeight = 80;
GstBuffer* NewBuffer() {
#ifdef HM_TEST_NVDCF
  NvBufSurfaceCreateParams params{};
  params.width = kWidth;
  params.height = kHeight;
  params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  params.layout = NVBUF_LAYOUT_PITCH;
  cudaDeviceProp device{};
  g_assert_cmpint(cudaGetDeviceProperties(&device, 0), ==, cudaSuccess);
  params.memType = device.integrated ? NVBUF_MEM_SURFACE_ARRAY : NVBUF_MEM_CUDA_DEVICE;
  NvBufSurface* surface = nullptr;
  g_assert_cmpint(NvBufSurfaceCreate(&surface, 1, &params), ==, 0);
  surface->numFilled = 1;
  std::vector<uint32_t> pixels(kWidth * kHeight, 0xff181818);
  for (int y = kTop; y < kTop + kBoxHeight; ++y)
    for (int x = kLeft; x < kLeft + kBoxWidth; ++x)
      pixels[y * kWidth + x] = ((x / 4 + y / 4) % 2) ? 0xff30d0e0 : 0xffe06020;
  auto& entry = surface->surfaceList[0];
  if (device.integrated) {
    // Jetson's default VIC transform consumes a native surface array. Upload
    // the fixture's synthetic texture to it before submitting the buffer.
    g_assert_cmpint(NvBufSurfaceMap(surface, 0, 0, NVBUF_MAP_WRITE), ==, 0);
    auto* data = static_cast<unsigned char*>(entry.mappedAddr.addr[0]);
    for (int y = 0; y < kHeight; ++y)
      std::memcpy(data + y * entry.pitch, pixels.data() + y * kWidth, kWidth * sizeof(uint32_t));
    g_assert_cmpint(NvBufSurfaceSyncForDevice(surface, 0, 0), ==, 0);
    g_assert_cmpint(NvBufSurfaceUnMap(surface, 0, 0), ==, 0);
  } else {
    g_assert_cmpint(
        cudaMemcpy2D(
            entry.dataPtr, entry.pitch, pixels.data(), kWidth * 4, kWidth * 4, kHeight, cudaMemcpyHostToDevice),
        ==,
        cudaSuccess);
  }
  return gst_buffer_new_wrapped_full(
      GST_MEMORY_FLAG_READONLY, surface, sizeof(*surface), 0, sizeof(*surface), surface, [](gpointer p) {
        NvBufSurfaceDestroy(static_cast<NvBufSurface*>(p));
      });
#else
  // A metadata-only element needs no surface allocation or GPU context.
  return gst_buffer_new();
#endif
}

NvDsFrameMeta* AddFrame(GstBuffer* buffer, unsigned number, int width, int height) {
  auto* batch = nvds_create_batch_meta(1);
  auto* source = nvds_acquire_frame_meta_from_pool(batch);
  source->batch_id = source->pad_index = 0;
  // nvtracker addresses its stream events by mux pad index. The physical
  // source ID used in the detector snapshot can be different.
  source->source_id = 7;
  source->frame_num = number;
  source->buf_pts = GST_BUFFER_PTS(buffer);
  source->num_surfaces_per_frame = 1;
  source->pipeline_width = source->source_frame_width = width;
  source->pipeline_height = source->source_frame_height = height;
  nvds_add_frame_meta_to_batch(batch, source);
  auto* meta =
      gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
  g_assert_nonnull(meta);
  meta->meta_type = NVDS_BATCH_GST_META;
  return source;
}

#ifndef HM_TEST_NVDCF
constexpr hm::tracking::TrackerConfig kConfig{.1f, .6f, .7f, .8f, .5f, .7f, true, 2, 2, 16, 4096};
#endif

GstElement* Tracker() {
#ifdef HM_TEST_NVDCF
  auto* tracker = gst_element_factory_make("nvtracker", nullptr);
  g_assert_nonnull(tracker);
  const char* root = g_getenv("HSTREAM_TEST_DEEPSTREAM_ROOT");
  g_assert_nonnull(root);
  const auto lib = std::string(root) + "/lib/libnvds_nvmultiobjecttracker.so";
  const auto profile = std::string(root) + "/samples/configs/deepstream-app/config_tracker_NvDCF_perf.yml";
  g_object_set(
      tracker,
      "tracker-width",
      kWidth,
      "tracker-height",
      kHeight,
      "ll-lib-file",
      lib.c_str(),
      "ll-config-file",
      profile.c_str(),
      "tracking-id-reset-mode",
      0u,
      nullptr);
  return tracker;
#else
  auto tracker = hm::program::CreatePanoramaTracker(kConfig, kComponent);
  if (!tracker.ok())
    g_error("%s", tracker.status().ToString().c_str());
  return *tracker;
#endif
}

#ifndef HM_TEST_NVDCF
void CompareProposalReplay() {
  using hm::detection::Proposal;
  auto native = hm::tracking::NativeTracker::Create(kConfig);
  g_assert_true(native.ok());
  auto* element = GST_BASE_TRANSFORM(Tracker());
  auto release = absl::MakeCleanup([&] { gst_object_unref(element); });
  auto* transform = GST_BASE_TRANSFORM_GET_CLASS(element);
  g_assert_true(transform->start(element));
  auto* caps = gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA,width=320,height=192,framerate=30/1");
  g_assert_true(transform->set_caps(element, caps, caps));
  auto release_caps = absl::MakeCleanup([&] { gst_caps_unref(caps); });
  const std::vector<std::string> labels{"skater"};
  for (unsigned number = 0; number < 4; ++number) {
    auto* buffer = NewBuffer();
    auto release_buffer = absl::MakeCleanup([&] { gst_buffer_unref(buffer); });
    // A repeated negotiation at the same dimensions preserves association.
    g_assert_true(transform->set_caps(element, caps, caps));
    auto* frame = AddFrame(buffer, number, kWidth, kHeight);
    const bool inferred = number != 2;
    std::vector<Proposal> boxes;
    if (inferred) {
      const float left = 30 + 2 * number, right = 170 - 3 * number;
      boxes = {
          {left, 20, left + 20, 60, .9f, 0, 4}, {90, 20, 110, 60, .9f, 0, 18}, {right, 20, right + 20, 60, .9f, 0, 21}};
      if (number == 3)
        std::reverse(boxes.begin(), boxes.end());
    }
    g_assert_true(
        hm::detection::AddPanoramaDetections(frame->base_meta.batch_meta, kComponent, labels, boxes, inferred).ok());
    if (inferred) {
      // A field-mask removal between inference and association must preserve
      // the relative tensor order of the two surviving same-class detections.
      boxes.erase(boxes.begin() + 1);
      auto* node = frame->obj_meta_list;
      while (node && static_cast<NvDsObjectMeta*>(node->data)->rect_params.left != 90)
        node = node->next;
      g_assert_nonnull(node);
      nvds_remove_obj_meta_from_frame(frame, static_cast<NvDsObjectMeta*>(node->data));
    }
    const auto expected = inferred ? (*native)->Update(number, boxes) : (*native)->PredictSkipped(number);
    g_assert_true(expected.ok());
    g_assert_cmpint(transform->transform_ip(element, buffer), ==, GST_FLOW_OK);
    g_assert_cmpuint(frame->num_obj_meta, ==, expected->size());
    if (number)
      g_assert_cmpuint(expected->size(), ==, 2);
    for (const auto& track : *expected) {
      auto* node = frame->obj_meta_list;
      while (node && static_cast<NvDsObjectMeta*>(node->data)->object_id != track.id)
        node = node->next;
      g_assert_nonnull(node);
      const auto* obj = static_cast<NvDsObjectMeta*>(node->data);
      const auto& box = obj->tracker_bbox_info.org_bbox_coords;
      g_assert_cmpfloat(box.left, ==, track.box.left);
      g_assert_cmpfloat(box.top, ==, track.box.top);
      g_assert_cmpfloat(box.width, ==, track.box.right - track.box.left);
      g_assert_cmpfloat(box.height, ==, track.box.bottom - track.box.top);
    }
  }
}
#endif

void Run(const char* format) {
  auto* graph = gst_pipeline_new(nullptr);
  auto* input = gst_element_factory_make("appsrc", nullptr);
  auto* output = gst_element_factory_make("appsink", nullptr);
  auto* tracker = Tracker();
  GstBuffer* retained = nullptr;
  auto stop = absl::MakeCleanup([&] {
    gst_element_set_state(graph, GST_STATE_NULL);
    gst_clear_buffer(&retained);
    gst_object_unref(graph);
  });
  auto* sinkpad = gst_element_get_static_pad(tracker, "sink");
  gst_pad_add_probe(
      sinkpad,
      GST_PAD_PROBE_TYPE_BUFFER,
      [](GstPad*, GstPadProbeInfo* info, gpointer data) {
        auto** retained = static_cast<GstBuffer**>(data);
        g_assert_null(*retained);
        *retained = gst_buffer_ref(GST_PAD_PROBE_INFO_BUFFER(info));
        return GST_PAD_PROBE_OK;
      },
      &retained,
      nullptr);
  gst_object_unref(sinkpad);
  gst_bin_add_many(GST_BIN(graph), input, tracker, output, nullptr);
  g_assert_true(gst_element_link_many(input, tracker, output, nullptr));
  int width = kWidth, height = kHeight;
  auto set_caps = [&] {
    auto* caps = gst_caps_from_string("video/x-raw(memory:NVMM),framerate=30/1");
    gst_caps_set_simple(
        caps, "format", G_TYPE_STRING, format, "width", G_TYPE_INT, width, "height", G_TYPE_INT, height, nullptr);
    gst_app_src_set_caps(GST_APP_SRC(input), caps);
    gst_caps_unref(caps);
  };
  set_caps();
  g_object_set(input, "format", GST_FORMAT_TIME, nullptr);
  g_object_set(output, "sync", FALSE, "async", FALSE, "enable-last-sample", FALSE, nullptr);
  g_assert_cmpint(gst_element_set_state(graph, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  unsigned ordinal = 0;
  auto frame = [&](unsigned number, bool inferred, bool detection, bool require_track, float left = kLeft) -> uint64_t {
    auto* buffer = NewBuffer();
    GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(ordinal++, GST_SECOND, 30);
    auto* source = AddFrame(buffer, number, width, height);
    auto* batch = source->base_meta.batch_meta;
    const std::vector<std::string> labels{"skater"};
    std::vector<hm::detection::Proposal> boxes;
    if (detection)
      boxes.push_back({left, kTop, left + kBoxWidth, kTop + kBoxHeight, .9f, 0, 0});
#ifndef HM_TEST_NVDCF
    if (detection && !number)
      boxes.push_back({20, 10, 25, 15, .01f, 0, 1});
#endif
    const auto status = hm::detection::AddPanoramaDetections(batch, kComponent, labels, boxes, inferred);
    g_assert_true(status.ok());
#ifndef HM_TEST_NVDCF
    // A low-score primary is dropped. Its secondary metadata must survive
    // without referencing the recycled primary object.
    NvDsObjectMeta* child = nullptr;
    if (detection && !number) {
      auto* rejected = static_cast<NvDsObjectMeta*>(source->obj_meta_list->data);
      if (rejected->confidence != .01f)
        rejected = static_cast<NvDsObjectMeta*>(source->obj_meta_list->next->data);
      g_assert_cmpfloat(rejected->confidence, ==, .01f);
      child = nvds_acquire_obj_meta_from_pool(batch);
      child->unique_component_id = kComponent + 1;
      nvds_add_obj_meta_to_frame(source, child, rejected);
    }
#endif
    g_assert_cmpint(gst_app_src_push_buffer(GST_APP_SRC(input), buffer), ==, GST_FLOW_OK);
    auto* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(output), 20 * GST_SECOND);
    if (!sample) {
      auto* bus = gst_element_get_bus(graph);
      auto* error = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR);
      if (error) {
        GError* detail = nullptr;
        gst_message_parse_error(error, &detail, nullptr);
        g_error("Tracker pipeline: %s", detail->message);
      }
      g_error("Tracker sample timed out");
    }
    auto release = absl::MakeCleanup([&] {
      gst_sample_unref(sample);
      gst_clear_buffer(&retained);
    });
    auto* out = gst_sample_get_buffer(sample);
#ifndef HM_TEST_NVDCF
    g_assert_true(out == retained);
#endif
    auto* result_batch = gst_buffer_get_nvds_batch_meta(out);
    auto* result = static_cast<NvDsFrameMeta*>(result_batch->frame_meta_list->data);
    g_assert_cmpint(result->frame_num, ==, number);
    g_assert_cmpint(result->bInferDone, ==, inferred);
    const auto* snapshot = hm::detection_snapshot::find_meta(result_batch, result);
    g_assert_nonnull(snapshot);
    g_assert_cmpuint(snapshot->detections.size(), ==, boxes.size());
#ifndef HM_TEST_NVDCF
    if (child) {
      g_assert_nonnull(g_list_find(result->obj_meta_list, child));
      g_assert_null(child->parent);
      // The test counts only tracker outputs below.
      nvds_remove_obj_meta_from_frame(result, child);
    }
#endif
    if (require_track)
      g_assert_cmpuint(result->num_obj_meta, ==, 1);
    if (!result->num_obj_meta)
      return UNTRACKED_OBJECT_ID;
    g_assert_cmpuint(result->num_obj_meta, ==, 1);
    auto* obj = static_cast<NvDsObjectMeta*>(result->obj_meta_list->data);
    g_assert_cmpuint(obj->object_id, !=, UNTRACKED_OBJECT_ID);
    g_assert_cmpint(obj->unique_component_id, ==, kComponent);
    g_assert_cmpint(obj->class_id, ==, 0);
    g_assert_cmpstr(obj->obj_label, ==, "skater");
    const auto& raw = obj->detector_bbox_info.org_bbox_coords;
    const auto& tracked = obj->tracker_bbox_info.org_bbox_coords;
    g_assert_cmpfloat(raw.width, ==, detection ? kBoxWidth : 0);
    g_assert_cmpfloat(obj->confidence, ==, detection ? .9f : -.1f);
    g_assert_cmpfloat(obj->tracker_confidence, >=, 0);
    g_assert_true(std::isfinite(obj->tracker_confidence));
    g_assert_cmpfloat(tracked.width, >, 0);
    g_assert_cmpfloat(obj->rect_params.width, >, 0);
#ifndef HM_TEST_NVDCF
    g_assert_cmpfloat(obj->tracker_confidence, ==, .9f);
    g_assert_cmpfloat(obj->rect_params.left, ==, left);
    g_assert_cmpfloat(obj->rect_params.width, ==, std::min(kBoxWidth, width - left));
    g_assert_cmpfloat(tracked.left, ==, left);
    g_assert_cmpfloat(tracked.top, ==, kTop);
    g_assert_cmpfloat(tracked.width, ==, kBoxWidth);
    g_assert_cmpfloat(tracked.height, ==, kBoxHeight);
#endif
    return obj->object_id;
  };
  auto steady = [&] {
    for (unsigned i = 0; i < 6; ++i)
      frame(i, true, true, false);
    return frame(6, true, true, true);
  };
  const auto initial = steady();
  g_assert_cmpuint(frame(7, false, false, true), ==, initial);
  // The pipeline flushes first. The explicit pad events retire tracking
  // history, even when the SDK's optional ID reset mode is disabled.
  g_assert_true(gst_element_send_event(tracker, gst_event_new_flush_start()));
  g_assert_true(gst_element_send_event(tracker, gst_event_new_flush_stop(TRUE)));
  GstSegment segment;
  gst_segment_init(&segment, GST_FORMAT_TIME);
  g_assert_true(gst_element_send_event(tracker, gst_event_new_segment(&segment)));
  g_assert_cmpuint(frame(8, false, false, true), ==, initial);
  g_assert_true(gst_element_send_event(tracker, gst_nvevent_new_pad_deleted(0)));
  g_assert_true(gst_element_send_event(tracker, gst_nvevent_new_pad_added(0)));
  g_assert_cmpuint(frame(0, false, false, false), ==, UNTRACKED_OBJECT_ID);
  for (unsigned i = 1; i < 7; ++i)
    frame(i, true, true, false);
  const auto restarted = frame(7, true, true, true);
  // The SDK perf profile can reuse a numeric ID after deleting its only
  // stream. Both backends have already shown an empty post-reset frame.
  g_assert_cmpuint(frame(8, false, false, true), ==, restarted);
#ifndef HM_TEST_NVDCF
  g_assert_cmpuint(initial, ==, 1);
  g_assert_cmpuint(restarted, ==, 2);
  // Traffic for the second pre-stitch camera cannot clear panorama pad zero.
  g_assert_true(gst_element_send_event(tracker, gst_nvevent_new_pad_deleted(1)));
  g_assert_true(gst_element_send_event(tracker, gst_nvevent_new_pad_added(1)));
  g_assert_cmpuint(frame(9, false, false, true), ==, restarted);
  g_assert_cmpuint(frame(10, true, false, false), ==, UNTRACKED_OBJECT_ID);
  g_assert_cmpuint(frame(11, false, false, false), ==, UNTRACKED_OBJECT_ID);
  // Pad-added alone also resets a live stream. A box crossing the right
  // edge keeps its raw geometry while the presentation rectangle is clipped.
  g_assert_true(gst_element_send_event(tracker, gst_nvevent_new_pad_added(0)));
  g_assert_cmpuint(frame(0, true, true, false, kWidth - 10), ==, UNTRACKED_OBJECT_ID);
  g_assert_cmpuint(frame(1, true, true, true, kWidth - 10), ==, 3);
  g_assert_cmpuint(frame(2, false, false, true, kWidth - 10), ==, 3);
  // The next skipped frame cannot project a track from the old pixel space.
  width *= 2;
  height *= 2;
  set_caps();
  g_assert_cmpuint(frame(3, false, false, false), ==, UNTRACKED_OBJECT_ID);
  g_assert_cmpuint(frame(4, true, true, false), ==, UNTRACKED_OBJECT_ID);
  g_assert_cmpuint(frame(5, true, true, true), ==, 4);
#endif
  g_print("First tracked identity %" G_GUINT64_FORMAT ", after seek %" G_GUINT64_FORMAT "\n", initial, restarted);
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
#ifndef HM_TEST_NVDCF
  CompareProposalReplay();
  Run("BGR10A2_LE");
  Run("RGB10A2_LE");
#endif
  Run("RGBA");
}
