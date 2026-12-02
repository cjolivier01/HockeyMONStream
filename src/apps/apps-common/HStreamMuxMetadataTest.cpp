#include "hstream/src/apps/apps-common/HStreamLosslessMux.h"
#include "hstream/src/apps/apps-common/TestSurfaceUpload.h"
#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"

#include <gst/gst.h>
#include <gstnvdsmeta.h>
#include <unistd.h>

#include <atomic>
#include <iostream>
#include <string>

namespace {

GstPadProbeReturn stamp(GstPad*, GstPadProbeInfo* info, gpointer) {
  GstBuffer* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
  if (!hm::add_decoded_frame_sequence_meta(buffer, 3, 19, g_quark_from_static_string("chapter-two"), 41 * GST_SECOND)) {
    std::cerr << "could not attach the input sequence\n";
    return GST_PAD_PROBE_DROP;
  }
  return GST_PAD_PROBE_OK;
}

void retain(GstElement*, GstBuffer* buffer, GstPad*, gpointer data) {
  gst_buffer_replace(static_cast<GstBuffer**>(data), buffer);
}

// Sequence metadata must reach our existing reader inside a private,
// memoryless buffer owned by the frame user metadata.
GstBuffer* carrier(GstBuffer* buffer) {
  if (!buffer)
    return nullptr;
  auto* batch = gst_buffer_get_nvds_batch_meta(buffer);
  if (!batch || batch->num_frames_in_batch != 1)
    return nullptr;
  auto* frame = nvds_get_nth_frame_meta(batch->frame_meta_list, 0);
  if (!frame || frame->source_id != 3)
    return nullptr;
  const auto sequence = hm::decoded_frame_sequence(frame);
  if (!sequence || sequence->source_id != 3 || sequence->sequence != 19 ||
      sequence->source_uri != g_quark_from_static_string("chapter-two") || sequence->source_pts != 41 * GST_SECOND)
    return nullptr;
  for (auto* item = frame->frame_user_meta_list; item; item = item->next) {
    auto* user = static_cast<NvDsUserMeta*>(item->data);
    if (user->base_meta.meta_type == static_cast<NvDsMetaType>(NVDS_BUFFER_GST_AS_FRAME_USER_META)) {
      auto* nested = static_cast<GstBuffer*>(user->user_meta_data);
      if (nested && !gst_buffer_n_memory(nested) && hm::decoded_frame_sequence(nested))
        return nested;
    }
  }
  return nullptr;
}

bool run(bool release_source_first) {
  const std::string graph = std::string("videotestsrc num-buffers=1 ! video/x-raw,format=RGBA,width=64,height=48 ! ") +
      test_surface_upload() +
      " ! video/x-raw(memory:NVMM),format=RGBA ! mux.sink_3 hstreamlosslessmux name=mux batch-size=1 "
      "! tee name=t t. ! fakesink name=first sync=false async=false enable-last-sample=false signal-handoffs=true "
      "t. ! fakesink name=second sync=false async=false enable-last-sample=false signal-handoffs=true";
  GError* error = nullptr;
  GstElement* pipeline = gst_parse_launch(graph.c_str(), &error);
  if (error || !pipeline) {
    std::cerr << (error ? error->message : "could not build test graph") << '\n';
    g_clear_error(&error);
    if (pipeline)
      gst_object_unref(pipeline);
    return false;
  }
  GstBuffer* first = nullptr;
  GstBuffer* second = nullptr;
  auto* mux = gst_bin_get_by_name(GST_BIN(pipeline), "mux");
  auto* input = gst_element_get_static_pad(mux, "sink_3");
  gst_pad_add_probe(input, GST_PAD_PROBE_TYPE_BUFFER, stamp, nullptr, nullptr);
  gst_object_unref(input);
  gst_object_unref(mux);
  auto* first_sink = gst_bin_get_by_name(GST_BIN(pipeline), "first");
  auto* second_sink = gst_bin_get_by_name(GST_BIN(pipeline), "second");
  g_signal_connect(first_sink, "handoff", G_CALLBACK(retain), &first);
  g_signal_connect(second_sink, "handoff", G_CALLBACK(retain), &second);
  gst_object_unref(first_sink);
  gst_object_unref(second_sink);

  auto* bus = gst_element_get_bus(pipeline);
  bool ok = gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
  auto* message = gst_bus_timed_pop_filtered(
      bus, 10 * GST_SECOND, static_cast<GstMessageType>(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
  ok = ok && message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS;
  if (message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
    gst_message_parse_error(message, &error, nullptr);
    std::cerr << error->message << '\n';
    g_clear_error(&error);
  }
  if (message)
    gst_message_unref(message);
  gst_object_unref(bus);
  // Quiesce both streaming callbacks before looking at their references,
  // including on the timeout and error paths.
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);

  ok = ok && first && first == second && carrier(first);
  gst_clear_buffer(&second);
  GstBuffer* copy = gst_buffer_new();
  if (ok) {
    ok = gst_buffer_copy_into(copy, first, GST_BUFFER_COPY_META, 0, -1) && !gst_buffer_n_memory(copy) &&
        carrier(copy) && carrier(copy) != carrier(first);
  }
  // Observe destruction: an unintended retained reference would otherwise
  // let the survivor pass its field checks while both owners were still live.
  static std::atomic<int> releases{0};
  const int before_release = releases.load();
  if (ok) {
    gst_mini_object_weak_ref(
        GST_MINI_OBJECT(carrier(release_source_first ? first : copy)),
        [](gpointer, GstMiniObject*) { ++releases; },
        nullptr);
  }
  if (release_source_first) {
    gst_clear_buffer(&first);
    ok = ok && carrier(copy);
  } else {
    gst_clear_buffer(&copy);
    ok = ok && carrier(first);
  }
  ok = ok && releases == before_release + 1;
  gst_clear_buffer(&first);
  gst_clear_buffer(&copy);
  if (!ok)
    std::cerr << "failed mux/tee metadata lifetime, release_source_first=" << release_source_first << '\n';
  return ok;
}
} // namespace

int main(int argc, char** argv) {
  alarm(60);
  gst_init(&argc, &argv);
  return register_hstream_lossless_nvstreammux() && run(true) && run(false) ? 0 : 1;
}
