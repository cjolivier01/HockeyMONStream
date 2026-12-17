#include "PreviewQueueTask.h"

#include <atomic>
#include <iostream>

namespace {

std::atomic<int> retired{0};
GPrivate marker = G_PRIVATE_INIT(+[](gpointer) { ++retired; });

bool two_passages() {
  auto* pipeline = gst_parse_launch("fakesrc num-buffers=3 ! queue name=preview ! fakesink sync=false", nullptr);
  if (!pipeline)
    return false;
  auto* queue = gst_bin_get_by_name(GST_BIN(pipeline), "preview");
  hm::preview::MarkDesktopQueue(queue);
  auto* pad = gst_element_get_static_pad(queue, "src");
  gst_pad_add_probe(
      pad,
      GST_PAD_PROBE_TYPE_BUFFER,
      [](GstPad*, GstPadProbeInfo*, gpointer) {
        g_private_set(&marker, GINT_TO_POINTER(1));
        return GST_PAD_PROBE_OK;
      },
      nullptr,
      nullptr);
  gst_object_unref(pad);
  gst_object_unref(queue);
  auto* bus = gst_element_get_bus(pipeline);
  gst_bus_set_sync_handler(
      bus,
      [](GstBus*, GstMessage* message, gpointer) {
        hm::preview::ConfigureDesktopTask(message);
        return GST_BUS_PASS;
      },
      nullptr,
      nullptr);
  bool passed = true;
  for (int i = 1; i <= 2 && passed; ++i) {
    gst_element_set_state(pipeline, GST_STATE_PLAYING);
    auto* eos = gst_bus_timed_pop_filtered(bus, 5 * GST_SECOND, GST_MESSAGE_EOS);
    const auto stopped = gst_element_set_state(pipeline, GST_STATE_NULL);
    passed = eos && stopped == GST_STATE_CHANGE_SUCCESS && retired == i;
    if (eos)
      gst_message_unref(eos);
  }
  gst_object_unref(bus);
  gst_object_unref(pipeline);
  return passed;
}

} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  if (!two_passages()) {
    std::cerr << "Desktop preview did not retire its rendering thread at NULL\n";
    return 1;
  }
  return 0;
}
