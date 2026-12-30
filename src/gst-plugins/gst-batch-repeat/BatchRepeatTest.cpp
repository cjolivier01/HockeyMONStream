#include "BatchRepeat.h"

#include <gst/gst.h>

#include "gst-nvevent.h"
#include "gstnvdsmeta.h"
#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"

namespace {

// A small stand-in for an opaque GPU allocation. Only the metadata is read.
GstBuffer* batch(guint count, GstClockTime start = GST_SECOND) {
  auto* input = gst_buffer_new_allocate(nullptr, 64, nullptr);
  GST_BUFFER_PTS(input) = start;
  GST_BUFFER_FLAG_SET(input, GST_BUFFER_FLAG_DISCONT);
  auto* meta = nvds_create_batch_meta(count);
  meta->max_frames_in_batch = count;
  auto* owner = gst_buffer_add_nvds_meta(input, meta, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
  owner->meta_type = NVDS_BATCH_GST_META;
  for (guint camera = 0; camera < count; ++camera) {
    auto* frame = nvds_acquire_frame_meta_from_pool(meta);
    frame->batch_id = camera;
    frame->source_id = camera;
    frame->frame_num = 0;
    frame->buf_pts = start + camera;
    GstBuffer* decoded = gst_buffer_new();
    g_assert_true(hm::add_decoded_frame_sequence_meta(decoded, camera, 0, g_quark_from_static_string("clip"), 123));
    nvds_copy_gst_meta_to_frame_meta(decoded, meta, frame);
    gst_buffer_unref(decoded);
    nvds_add_frame_meta_to_batch(meta, frame);
  }
  return input;
}

struct Graph {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* repeat;
  GstPad* input;
  GAsyncQueue* outputs = g_async_queue_new_full(reinterpret_cast<GDestroyNotify>(gst_buffer_unref));

  explicit Graph(guint sources = 2, GstState state = GST_STATE_PLAYING) {
    repeat = hm::gst::CreateBatchRepeat("repeat", sources, 60000, 1001);
    auto* sink = gst_element_factory_make("fakesink", nullptr);
    g_object_set(
        sink,
        "sync",
        FALSE,
        "async",
        state == GST_STATE_PAUSED,
        "enable-last-sample",
        FALSE,
        "signal-handoffs",
        TRUE,
        nullptr);
    g_signal_connect(sink, "handoff", G_CALLBACK(capture), outputs);
    gst_bin_add_many(GST_BIN(pipeline), repeat, sink, nullptr);
    g_assert_true(gst_element_link(repeat, sink));
    input = gst_element_get_static_pad(repeat, "sink");
    g_assert_cmpint(gst_element_set_state(pipeline, state), !=, GST_STATE_CHANGE_FAILURE);
    send(gst_event_new_stream_start("test"));
    auto* caps = gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA,width=4,height=4,framerate=60000/1001");
    send(gst_event_new_caps(caps));
    gst_caps_unref(caps);
    segment();
  }

  ~Graph() {
    g_assert_cmpint(gst_element_set_state(pipeline, GST_STATE_NULL), ==, GST_STATE_CHANGE_SUCCESS);
    gst_object_unref(input);
    gst_object_unref(pipeline);
    g_async_queue_unref(outputs);
  }

  static void capture(GstElement*, GstBuffer* buffer, GstPad*, gpointer data) {
    g_async_queue_push(static_cast<GAsyncQueue*>(data), gst_buffer_ref(buffer));
  }

  void send(GstEvent* event) {
    g_assert_true(gst_pad_send_event(input, event));
  }

  void segment() {
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    send(gst_event_new_segment(&segment));
  }

  GstBuffer* take() {
    auto* buffer = static_cast<GstBuffer*>(g_async_queue_timeout_pop(outputs, 2 * G_TIME_SPAN_SECOND));
    g_assert_nonnull(buffer);
    return buffer;
  }

  void expect_eos() {
    send(gst_event_new_eos());
    auto* bus = gst_element_get_bus(pipeline);
    auto* message = gst_bus_timed_pop_filtered(bus, GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
    g_assert_nonnull(message);
    g_assert_cmpint(GST_MESSAGE_TYPE(message), ==, GST_MESSAGE_EOS);
    gst_message_unref(message);
    gst_object_unref(bus);
  }
};

void repeated_batch(guint cameras) {
  Graph graph(cameras);
  auto* seed = batch(cameras);
  g_assert_cmpint(gst_pad_chain(graph.input, gst_buffer_ref(seed)), ==, GST_FLOW_OK);
  for (guint i = 0; i < 10; ++i) {
    auto* output = graph.take();
    g_assert_true(gst_buffer_peek_memory(seed, 0) == gst_buffer_peek_memory(output, 0));
    g_assert_true(gst_buffer_get_parent_buffer_meta(output)->buffer == seed);
    const auto pts = GST_SECOND + gst_util_uint64_scale(i, GST_SECOND * 1001, 60000);
    g_assert_cmpuint(GST_BUFFER_PTS(output), ==, pts);
    g_assert_cmpuint(
        GST_BUFFER_DURATION(output) + pts, ==, GST_SECOND + gst_util_uint64_scale(i + 1, GST_SECOND * 1001, 60000));
    g_assert_cmpint(GST_BUFFER_FLAG_IS_SET(output, GST_BUFFER_FLAG_DISCONT), ==, i == 0);
    auto* meta = gst_buffer_get_nvds_batch_meta(output);
    g_assert_true(meta != gst_buffer_get_nvds_batch_meta(seed));
    g_assert_cmpuint(meta->num_frames_in_batch, ==, cameras);
    for (guint camera = 0; camera < cameras; ++camera) {
      auto* frame = nvds_get_nth_frame_meta(meta->frame_meta_list, camera);
      const auto sequence = hm::decoded_frame_sequence(frame);
      g_assert_cmpuint(frame->source_id, ==, camera);
      g_assert_cmpuint(frame->batch_id, ==, camera);
      g_assert_cmpuint(frame->frame_num, ==, i);
      g_assert_cmpuint(frame->buf_pts, ==, pts + camera);
      g_assert_true(sequence && sequence->source_id == camera && sequence->sequence == i);
      g_assert_cmpuint(sequence->source_pts, ==, 123);
      frame->frame_num = 99; // A downstream metadata edit cannot touch another output.
    }
    gst_buffer_unref(output);
  }
  // Keep every slot in use. No third push, yet the sink can still deliver
  // EOS and the task must join before we release either output.
  auto* a = graph.take();
  auto* b = graph.take();
  g_assert_null(g_async_queue_timeout_pop(graph.outputs, 50000));
  if (cameras == 2)
    graph.send(gst_nvevent_new_stream_eos(0));
  graph.expect_eos();
  g_assert_null(g_async_queue_try_pop(graph.outputs));
  gst_buffer_unref(seed);
  gst_buffer_unref(a);
  gst_buffer_unref(b);
}

void flush_and_stop() {
  Graph graph;
  g_assert_cmpint(gst_pad_chain(graph.input, batch(2)), ==, GST_FLOW_OK);
  auto* a = graph.take();
  auto* b = graph.take();
  graph.send(gst_event_new_flush_start());
  graph.send(gst_event_new_flush_stop(TRUE));
  gst_buffer_unref(a);
  gst_buffer_unref(b);
  graph.segment();
  g_assert_cmpint(gst_pad_chain(graph.input, batch(2, 5 * GST_SECOND)), ==, GST_FLOW_OK);
  auto* next = graph.take();
  g_assert_cmpuint(GST_BUFFER_PTS(next), ==, 5 * GST_SECOND);
  gst_buffer_unref(next);
  gst_buffer_unref(graph.take());
  // NULL without EOS, while the task is producing.
}

void invalid() {
  g_assert_null(hm::gst::CreateBatchRepeat("test", 2, 0, 1));
  Graph incomplete;
  g_assert_cmpint(gst_pad_chain(incomplete.input, batch(1)), ==, GST_FLOW_ERROR);
  Graph extra;
  g_assert_cmpint(gst_pad_chain(extra.input, batch(2)), ==, GST_FLOW_OK);
  g_assert_cmpint(gst_pad_chain(extra.input, batch(2)), ==, GST_FLOW_ERROR);
}

} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  repeated_batch(1);
  repeated_batch(2);
  flush_and_stop();
  invalid();
  // A sink holding its preroll must also release on the downward state change.
  Graph paused(2, GST_STATE_PAUSED);
  g_assert_cmpint(gst_pad_chain(paused.input, batch(2)), ==, GST_FLOW_OK);
  g_assert_cmpint(
      gst_element_get_state(paused.pipeline, nullptr, nullptr, 2 * GST_SECOND), ==, GST_STATE_CHANGE_SUCCESS);
  return 0;
}
