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
  hm::tracking::TrackerConfig config{.1f, .6f, .7f, .8f, .5f, .7f, true, 2, 2, 16, 4096};
  auto tracker = hm::program::CreatePanoramaTracker(config, kComponent);
  if (!tracker.ok())
    g_error("%s", tracker.status().ToString().c_str());
  return *tracker;
#endif
}

void Run() {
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
  auto* caps = gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA,width=320,height=192,framerate=30/1");
  g_object_set(input, "format", GST_FORMAT_TIME, "caps", caps, nullptr);
  gst_caps_unref(caps);
  g_object_set(output, "sync", FALSE, "async", FALSE, "enable-last-sample", FALSE, nullptr);
  g_assert_cmpint(gst_element_set_state(graph, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  unsigned ordinal = 0;
  auto frame = [&](unsigned number, bool inferred, bool detection, bool require_track, float left = kLeft) -> uint64_t {
    auto* buffer = NewBuffer();
    GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(ordinal++, GST_SECOND, 30);
    auto* batch = nvds_create_batch_meta(1);
    auto* source = nvds_acquire_frame_meta_from_pool(batch);
    source->batch_id = source->pad_index = 0;
    // nvtracker addresses its stream events by mux pad index. The physical
    // source ID used in the detector snapshot can be different.
    source->source_id = 7;
    source->frame_num = number;
    source->buf_pts = GST_BUFFER_PTS(buffer);
    source->num_surfaces_per_frame = 1;
    source->pipeline_width = source->source_frame_width = kWidth;
    source->pipeline_height = source->source_frame_height = kHeight;
    nvds_add_frame_meta_to_batch(batch, source);
    auto* meta =
        gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
    g_assert_nonnull(meta);
    meta->meta_type = NVDS_BATCH_GST_META;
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
    g_assert_cmpfloat(obj->rect_params.width, ==, std::min(kBoxWidth, kWidth - left));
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
#endif
  g_print("First tracked identity %" G_GUINT64_FORMAT ", after seek %" G_GUINT64_FORMAT "\n", initial, restarted);
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  Run();
}
