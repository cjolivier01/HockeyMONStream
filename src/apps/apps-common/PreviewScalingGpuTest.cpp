#include "hstream/src/apps/apps-common/NativePreviewResolution.h"
#include "hstream/src/apps/apps-common/PreviewGpuSurface.h"
#include "hstream/src/apps/apps-common/SelectedPreviewStream.h"

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {
void Check(bool ok, const std::string& message) {
  if (!ok) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}
void Exercise(bool browser, unsigned width, unsigned height, int flip, bool reduce) {
  auto* graph = gst_pipeline_new("preview-scaling-test");
  GError* error{};
  const std::string description =
      "videotestsrc is-live=true num-buffers=3 ! video/x-raw,format=NV12,width=" + std::to_string(width) +
      ",height=" + std::to_string(height) +
      ",framerate=30/1 ! "
      "nvvideoconvert compute-hw=1 nvbuf-memory-type=2 ! capsfilter caps=\"video/x-raw(memory:NVMM),format=NV12\"";
  auto* source = gst_parse_bin_from_description(description.c_str(), TRUE, &error);
  Check(source && !error, error ? error->message : "Could not create fixture");
  auto* sink = gst_element_factory_make("fakesink", "result");
  std::atomic<unsigned> frames{0};
  g_object_set(sink, "sync", FALSE, "enable-last-sample", FALSE, "signal-handoffs", TRUE, nullptr);
  g_signal_connect(
      sink,
      "handoff",
      G_CALLBACK(
          +[](GstElement*, GstBuffer*, GstPad*, gpointer data) { ++*static_cast<std::atomic<unsigned>*>(data); }),
      &frames);
  gst_bin_add_many(GST_BIN(graph), source, sink, nullptr);
  unsigned expected_width = 640, expected_height = 360;
  if (browser) {
    auto* selected = hm::preview::selected_stream_create("selected", "scaling", "memory:NVMM", "program");
    auto* output = hm::preview::gpu_surface_create("output", {640, 360, 30, 1, 2, 0, 3}, {});
    Check(selected && output, "Could not create browser preview");
    gst_bin_add_many(GST_BIN(graph), selected, output, nullptr);
    auto* from = gst_element_get_static_pad(source, "src");
    auto* route = hm::preview::selected_stream_add_route(selected, "program");
    Check(from && route && gst_pad_link(from, route) == GST_PAD_LINK_OK, "Could not link selected route");
    Check(hm::preview::selected_stream_select(selected, route, 1), "Could not activate selected route");
    gst_object_unref(from);
    gst_object_unref(route);
    Check(gst_element_link_many(selected, output, sink, nullptr), "Could not link browser output");
  } else {
    auto* convert = gst_element_factory_make("nvvideoconvert", "convert");
    auto* filter = gst_element_factory_make("capsfilter", "sized");
    gst_bin_add_many(GST_BIN(graph), convert, filter, nullptr);
    g_object_set(convert, "compute-hw", 1, "nvbuf-memory-type", 2, "flip-method", flip, nullptr);
    const hm::preview::DesktopResolution limits{reduce ? 192U : 1024U, reduce ? 192U : 1024U, 16 * 1024 * 1024, 3};
    const auto size = hm::preview::NativePreviewSize(limits, flip ? height : width, flip ? width : height, 2);
    Check(size.ok(), size.status().ToString());
    expected_width = size->first;
    expected_height = size->second;
    Check(hm::preview::ConfigureNativePreviewResolution(convert, filter, limits, 2), "Could not configure native size");
    Check(gst_element_link_many(source, convert, filter, sink, nullptr), "Could not link native output");
  }
  Check(gst_element_set_state(graph, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "Preview startup failed");
  auto* bus = gst_element_get_bus(graph);
  auto* done = gst_bus_timed_pop_filtered(
      bus, 15 * GST_SECOND, static_cast<GstMessageType>(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
  if (done && GST_MESSAGE_TYPE(done) == GST_MESSAGE_ERROR) {
    gchar* debug{};
    gst_message_parse_error(done, &error, &debug);
    std::cerr << error->message << ' ' << (debug ? debug : "") << '\n';
    g_clear_error(&error);
    g_free(debug);
  }
  std::cerr << "case browser=" << browser << " source=" << width << "x" << height << " flip=" << flip
            << " reduce=" << reduce << " frames=" << frames.load()
            << " message=" << (done ? GST_MESSAGE_TYPE_NAME(done) : "timeout") << "\n";
  Check(done && GST_MESSAGE_TYPE(done) == GST_MESSAGE_EOS && frames >= 2, "Preview dropped or rejected fixture frames");
  auto* pad = gst_element_get_static_pad(sink, "sink");
  auto* caps = gst_pad_get_current_caps(pad);
  int actual_width{}, actual_height{};
  Check(
      caps && gst_structure_get_int(gst_caps_get_structure(caps, 0), "width", &actual_width) &&
          gst_structure_get_int(gst_caps_get_structure(caps, 0), "height", &actual_height) &&
          actual_width == int(expected_width) && actual_height == int(expected_height),
      "Wrong preview dimensions");
  gst_caps_unref(caps);
  gst_object_unref(pad);
  gst_message_unref(done);
  gst_object_unref(bus);
  gst_element_set_state(graph, GST_STATE_NULL);
  gst_object_unref(graph);
}
} // namespace
int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  for (auto dimensions :
       {std::make_pair(320U, 180U),
        std::make_pair(640U, 360U),
        std::make_pair(1280U, 720U),
        std::make_pair(640U, 180U)})
    Exercise(true, dimensions.first, dimensions.second, 0, false);
  for (int flip : {0, 1})
    for (bool reduce : {false, true})
      Exercise(false, 640, 360, flip, reduce);
  std::cout << "Preview identity, enlargement, reduction and rotated native geometry passed\n";
}
