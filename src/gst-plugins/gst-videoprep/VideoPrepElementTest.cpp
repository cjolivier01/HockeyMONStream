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
void RunRefusal(const char* module) {
  using namespace hm;
  GstElement* graph = gst_pipeline_new(nullptr);
  GstElement* source = gst_element_factory_make("appsrc", nullptr);
  GstElement* prep = GST_ELEMENT(g_object_new(videoprep::gst_videoprep_get_type(), nullptr));
  GstElement* sink = gst_element_factory_make("appsink", nullptr);
  g_object_set(source, "format", GST_FORMAT_TIME, nullptr);
  g_object_set(sink, "sync", FALSE, "enable-last-sample", FALSE, nullptr);
  gst_bin_add_many(GST_BIN(graph), source, prep, sink, nullptr);
  g_assert_true(gst_element_link_many(source, prep, sink, nullptr));
  g_object_set(prep, "plugin-type", module, "output-width", 32u, "output-height", 16u, nullptr);
  auto* caps = gst_caps_from_string(
      "video/x-raw(memory:NVMM),format=RGBA,width=32,height=16,framerate=30/1,pixel-aspect-ratio=1/1");
  gst_app_src_set_caps(GST_APP_SRC(source), caps);
  gst_app_sink_set_caps(GST_APP_SINK(sink), caps);
  gst_caps_unref(caps);
  g_assert_cmpint(gst_element_set_state(graph, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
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
  g_assert_cmpint(gst_app_src_push_buffer(GST_APP_SRC(source), invalid(&failed, GST_SECOND)), ==, GST_FLOW_OK);
  // The element reports the failure itself. The source may report one of its own beside it, when
  // the worker failed before the first buffer's flow was read.
  auto* bus = gst_element_get_bus(graph);
  bool reported = false;
  for (const gint64 until = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
       !reported && g_get_monotonic_time() < until;) {
    if (auto* error = gst_bus_timed_pop_filtered(bus, 100 * GST_MSECOND, GST_MESSAGE_ERROR)) {
      reported = GST_MESSAGE_SRC(error) == GST_OBJECT(prep);
      gst_message_unref(error);
    }
  }
  g_assert_true(reported);
  gst_object_unref(bus);
  // The next input goes to the element's own pad, so that it arrives whether or not the source
  // has stopped. The element refuses it, and the reference it was given is gone when it returns.
  GstPad* input_pad = gst_element_get_static_pad(prep, "sink");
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
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  g_assert_cmpint(argc, ==, 3);
  Run(std::filesystem::absolute(argv[1]).c_str(), std::filesystem::absolute(argv[2]).c_str());
  RunRefusal(std::filesystem::absolute(argv[1]).c_str());
}
