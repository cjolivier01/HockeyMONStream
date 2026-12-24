#include "hstream/src/gst-plugins/gst-videoprep/gstvideoprep.h"

#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gstnvdsbufferpool.h>

#include <atomic>
#include <filesystem>

// The production plugin resolves built-in algorithms before calling this
// same dynamic loader. Here each plugin-type is the path to a test DSO.
namespace hm::videoprep {
IDSCustomLibrary* VideoPrepLibrary_Factory::CreateCustomAlgoCtx(std::string library, GObject* element, int, size_t) {
  return DSCustomLibrary_Factory::CreateCustomAlgoCtx(std::move(library), element);
}
} // namespace hm::videoprep

namespace {
void Run(const char* module, const char* incompatible) {
  using namespace hm;
  GstElement* graph = gst_pipeline_new(nullptr);
  GstElement* source = gst_element_factory_make("appsrc", nullptr);
  GstElement* prep = GST_ELEMENT(g_object_new(videoprep::gst_videoprep_get_type(), nullptr));
  GstElement* sink = gst_element_factory_make("appsink", nullptr);
  g_object_set(source, "format", GST_FORMAT_TIME, nullptr);
  g_object_set(sink, "sync", FALSE, "enable-last-sample", FALSE, nullptr);
  gst_bin_add_many(GST_BIN(graph), source, prep, sink, nullptr);
  g_assert_true(gst_element_link_many(source, prep, sink, nullptr));

  // A missing DSO and a DSO exposing only the generic algorithm interface
  // must leave the same element able to accept a valid module afterwards.
  for (const auto& invalid : {std::string(module) + ".missing", std::string(incompatible)}) {
    g_object_set(prep, "plugin-type", invalid.c_str(), nullptr);
    g_assert_cmpint(gst_element_set_state(graph, GST_STATE_READY), ==, GST_STATE_CHANGE_FAILURE);
    gst_element_set_state(graph, GST_STATE_NULL);
  }
  g_object_set(prep, "plugin-type", module, "output-width", 32u, "output-height", 16u, nullptr);
  auto* caps = gst_caps_from_string(
      "video/x-raw(memory:NVMM),format=RGBA,width=32,height=16,framerate=30/1,pixel-aspect-ratio=1/1");
  gst_app_src_set_caps(GST_APP_SRC(source), caps);
  gst_app_sink_set_caps(GST_APP_SINK(sink), caps);
  auto* pool = gst_nvds_buffer_pool_new();
  auto* config = gst_buffer_pool_get_config(pool);
  gst_buffer_pool_config_set_params(config, caps, sizeof(NvBufSurface), 2, 2);
  gst_structure_set(
      config,
      "gpu-id",
      G_TYPE_UINT,
      0u,
      "memtype",
      G_TYPE_UINT,
      guint(NVBUF_MEM_CUDA_DEVICE),
      "batch-size",
      G_TYPE_UINT,
      1u,
      nullptr);
  g_assert_true(gst_buffer_pool_set_config(pool, config));
  g_assert_true(gst_buffer_pool_set_active(pool, TRUE));
  gst_caps_unref(caps);

  for (const auto stop : {GST_STATE_READY, GST_STATE_NULL}) {
    g_assert_cmpint(gst_element_set_state(graph, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
    GstBuffer* input = nullptr;
    GstBufferPoolAcquireParams acquire{};
    acquire.flags = GST_BUFFER_POOL_ACQUIRE_FLAG_DONTWAIT;
    g_assert_cmpint(gst_buffer_pool_acquire_buffer(pool, &input, &acquire), ==, GST_FLOW_OK);
    GstMapInfo info = GST_MAP_INFO_INIT;
    g_assert_true(gst_buffer_map(input, &info, GST_MAP_READ));
    auto* surface = reinterpret_cast<NvBufSurface*>(info.data);
    auto* pixels = surface->surfaceList[0].dataPtr;
    g_assert_cmpint(cudaMemset(pixels, 0, 4), ==, cudaSuccess);
    gst_buffer_unmap(input, &info);
    const auto pts = stop == GST_STATE_READY ? GST_SECOND : 2 * GST_SECOND;
    GST_BUFFER_PTS(input) = pts;
    GST_BUFFER_DURATION(input) = GST_SECOND / 30;
    auto* memory = gst_buffer_peek_memory(input, 0);
    g_assert_cmpint(gst_app_src_push_buffer(GST_APP_SRC(source), input), ==, GST_FLOW_OK);
    auto* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 5 * GST_SECOND);
    g_assert_nonnull(sample);
    auto* output = gst_sample_get_buffer(sample);
    g_assert_true(gst_buffer_peek_memory(output, 0) == memory);
    g_assert_cmpuint(GST_BUFFER_PTS(output), ==, pts);
    // Read one test pixel after the DSO's stream completed.
    uint32_t pixel = 0;
    g_assert_cmpint(cudaMemcpy(&pixel, pixels, sizeof(pixel), cudaMemcpyDeviceToHost), ==, cudaSuccess);
    g_assert_cmphex(pixel, ==, 0x5a5a5a5a);
    gst_sample_unref(sample);
    if (stop == GST_STATE_NULL) {
      g_assert_cmpint(gst_app_src_end_of_stream(GST_APP_SRC(source)), ==, GST_FLOW_OK);
      auto* bus = gst_element_get_bus(graph);
      auto* eos = gst_bus_timed_pop_filtered(bus, 5 * GST_SECOND, GstMessageType(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
      g_assert_nonnull(eos);
      g_assert_cmpint(GST_MESSAGE_TYPE(eos), ==, GST_MESSAGE_EOS);
      gst_message_unref(eos);
      gst_object_unref(bus);
    }
    g_assert_cmpint(gst_element_set_state(graph, stop), !=, GST_STATE_CHANGE_FAILURE);
  }
  // The CLI commits telemetry after the whole graph has reached NULL.
  g_object_set(prep, "finalize-telemetry", TRUE, nullptr);
  gboolean finalized = FALSE;
  g_object_get(prep, "last-property-set-ok", &finalized, nullptr);
  g_assert_true(finalized);
  gst_object_unref(graph);
  gst_buffer_pool_set_active(pool, FALSE);
  gst_object_unref(pool);
}

// An algorithm that has failed turns down the input that still arrives. The element releases
// what is turned down: kept, a buffer holds its source's pool buffers, and a source that waits
// for its own pool cannot be stopped.
//
// This case has no source element. The test thread gives the element's sink pad its stream's
// events and both inputs itself, so no other thread ever holds that pad's stream lock. A source
// whose push fails posts an error of its own and sends EOS, and that EOS waits in the sink,
// which has no buffer to preroll on, with the lock held.
void RunRefusal(const char* module) {
  using namespace hm;
  GstElement* graph = gst_pipeline_new(nullptr);
  GstElement* prep = GST_ELEMENT(g_object_new(videoprep::gst_videoprep_get_type(), nullptr));
  GstElement* sink = gst_element_factory_make("appsink", nullptr);
  g_object_set(sink, "sync", FALSE, "enable-last-sample", FALSE, nullptr);
  gst_bin_add_many(GST_BIN(graph), prep, sink, nullptr);
  g_assert_true(gst_element_link(prep, sink));
  g_object_set(prep, "plugin-type", module, "output-width", 32u, "output-height", 16u, nullptr);
  auto* caps = gst_caps_from_string(
      "video/x-raw(memory:NVMM),format=RGBA,width=32,height=16,framerate=30/1,pixel-aspect-ratio=1/1");
  gst_app_sink_set_caps(GST_APP_SINK(sink), caps);
  // No buffer reaches the sink, so the graph stays on its way to PAUSED. The element is there
  // when this call returns, with its pads active.
  g_assert_cmpint(gst_element_set_state(graph, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  GstPad* input_pad = gst_element_get_static_pad(prep, "sink");
  GstSegment segment;
  gst_segment_init(&segment, GST_FORMAT_TIME);
  g_assert_true(gst_pad_send_event(input_pad, gst_event_new_stream_start("refusal")));
  g_assert_true(gst_pad_send_event(input_pad, gst_event_new_caps(caps)));
  g_assert_true(gst_pad_send_event(input_pad, gst_event_new_segment(&segment)));
  gst_caps_unref(caps);
  // The fixture fails on anything but one in-place GPU surface, and this header describes none.
  const auto invalid = [](std::atomic<int>* released, GstClockTime pts) {
    const NvBufSurface none{};
    GstBuffer* input = gst_buffer_new_allocate(nullptr, sizeof(none), nullptr);
    gst_buffer_fill(input, 0, &none, sizeof(none));
    GST_BUFFER_PTS(input) = pts;
    GST_BUFFER_DURATION(input) = GST_SECOND / 30;
    gst_mini_object_weak_ref(
        GST_MINI_OBJECT_CAST(input),
        [](gpointer count, GstMiniObject*) { ++*static_cast<std::atomic<int>*>(count); },
        released);
    return input;
  };
  std::atomic<int> failed{0}, late{0};
  // The worker takes this input and fails on it. Where it has failed before the element reads
  // the input's flow, the failure is already this call's answer.
  const GstFlowReturn first = gst_pad_chain(input_pad, invalid(&failed, GST_SECOND));
  g_assert_true(first == GST_FLOW_OK || first == GST_FLOW_ERROR);
  auto* bus = gst_element_get_bus(graph);
  auto* error = gst_bus_timed_pop_filtered(bus, 5 * GST_SECOND, GST_MESSAGE_ERROR);
  g_assert_nonnull(error);
  g_assert_true(GST_MESSAGE_SRC(error) == GST_OBJECT(prep));
  gst_message_unref(error);
  gst_object_unref(bus);
  // The element refuses the next input, and the reference it was given is gone when the call
  // returns.
  g_assert_cmpint(gst_pad_chain(input_pad, invalid(&late, 2 * GST_SECOND)), ==, GST_FLOW_ERROR);
  gst_object_unref(input_pad);
  g_assert_cmpint(late, ==, 1);
  // The input that failed is the worker's to release.
  const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
  while (failed == 0 && g_get_monotonic_time() < deadline)
    g_usleep(1000);
  g_assert_cmpint(failed, ==, 1);
  g_assert_cmpint(gst_element_set_state(graph, GST_STATE_NULL), !=, GST_STATE_CHANGE_FAILURE);
  gst_object_unref(graph);
}

// The stitcher takes the scoreboard corners it leaves ungraded as belonging to the rotation in
// force when it is given them. The NVIDIA launch gives the rotation as the last of the private
// settings and the corners by the element's own property. So an element that starts gives its
// algorithm every private setting before its own corners, whichever of the two it was given
// first. The fixture refuses corners that do not name the rotation it was last given.
void RunSettingsOrder(const char* module) {
  using namespace hm;
  // What the element's own properties name after the private settings: nothing, a rotation or an
  // output epoch, which carries one.
  enum class Own { kNothing, kRotation, kEpoch };
  static constexpr char kEpoch[] = "13:authorization9.25";
  const auto starts = [module](bool corners_first, const char* corners, Own own = Own::kNothing) {
    GstElement* prep = GST_ELEMENT(g_object_new(videoprep::gst_videoprep_get_type(), nullptr));
    gst_object_ref_sink(prep);
    g_object_set(prep, "plugin-type", module, "output-width", 32u, "output-height", 16u, nullptr);
    if (corners_first)
      g_object_set(prep, "scoreboard-ungraded-polygon", corners, nullptr);
    g_object_set(prep, "plugin-private-config", "scale-factor=1;post-stitch-rotate-degrees=2.5", nullptr);
    if (own == Own::kRotation)
      g_object_set(prep, "post-stitch-rotate-degrees", 7.25, nullptr);
    if (own == Own::kEpoch)
      g_object_set(prep, "stitched-output-epoch", kEpoch, nullptr);
    if (!corners_first)
      g_object_set(prep, "scoreboard-ungraded-polygon", corners, nullptr);
    const bool started = gst_element_set_state(prep, GST_STATE_READY) != GST_STATE_CHANGE_FAILURE;
    gst_element_set_state(prep, GST_STATE_NULL);
    gst_object_unref(prep);
    return started;
  };
  for (const bool corners_first : {false, true}) {
    g_assert_true(starts(corners_first, "2.5"));
    // The fixture does tell them apart: corners that name another rotation stop the element.
    g_assert_false(starts(corners_first, "0"));
    // The element's own rotation, set after the private settings, replaces theirs, and so does its
    // own epoch. The algorithm is given either one before the element's corners, which have to
    // name it: the rotation as the six decimals the element writes, the epoch by its text.
    // Corners that name the private settings' rotation then stop the element.
    g_assert_true(starts(corners_first, "7.250000", Own::kRotation));
    g_assert_false(starts(corners_first, "2.5", Own::kRotation));
    g_assert_true(starts(corners_first, kEpoch, Own::kEpoch));
    g_assert_false(starts(corners_first, "2.5", Own::kEpoch));
  }
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  g_assert_cmpint(argc, ==, 3);
  Run(std::filesystem::absolute(argv[1]).c_str(), std::filesystem::absolute(argv[2]).c_str());
  RunRefusal(std::filesystem::absolute(argv[1]).c_str());
  RunSettingsOrder(std::filesystem::absolute(argv[1]).c_str());
}
