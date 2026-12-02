#include "hstream/src/libs/program/ProgramHandoffSink.h"

#include <gst/base/gstbasesink.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <thread>

namespace {
using namespace std::chrono_literals;
using hm::program::TakeProgramHandoff;
using hm::program::WakeProgramHandoff;

void Check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAILED: %s\n", what);
    std::abort();
  }
}

void ExpectEvent(GstElement* sink, GstEventType type) {
  auto* item = TakeProgramHandoff(sink);
  Check(item && GST_IS_EVENT(item) && GST_EVENT_TYPE(item) == type, gst_event_type_get_name(type));
  gst_mini_object_unref(item);
}

// Once all preceding serialized events have returned, only the chain
// function can hold this lock. It keeps it throughout the wait in render.
void WaitForRender(GstElement* sink) {
  const auto limit = std::chrono::steady_clock::now() + 2s;
  while (GST_BASE_SINK_PREROLL_TRYLOCK(sink)) {
    GST_BASE_SINK_PREROLL_UNLOCK(sink);
    Check(std::chrono::steady_clock::now() < limit, "streaming thread did not enter render");
    std::this_thread::yield();
  }
}

void Run() {
  GstElement* sink = hm::program::NewProgramHandoffSink(8);
  GstElement* pipeline = gst_pipeline_new("branch");
  Check(gst_bin_add(GST_BIN(pipeline), sink), "add sink to pipeline");
  GstPad* output = gst_pad_new("src", GST_PAD_SRC);
  GstPad* input = gst_element_get_static_pad(sink, "sink");
  Check(gst_pad_set_active(output, TRUE) && gst_pad_link(output, input) == GST_PAD_LINK_OK, "link handoff");
  auto set_state = [&](GstState state) {
    Check(gst_element_set_state(pipeline, state) != GST_STATE_CHANGE_FAILURE, "set state");
  };
  set_state(GST_STATE_PLAYING);
  GstCaps* caps = gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA,width=8,height=4,framerate=30/1");
  GstSegment segment;
  gst_segment_init(&segment, GST_FORMAT_TIME);
  segment.start = GST_SECOND; // Mux counter timestamps are outside the camera segment.
  auto push_event = [&](GstEvent* event) { Check(gst_pad_push_event(output, event), "push event"); };
  push_event(gst_event_new_stream_start("pair"));
  push_event(gst_event_new_caps(caps));
  push_event(gst_event_new_segment(&segment));
  ExpectEvent(sink, GST_EVENT_STREAM_START);
  ExpectEvent(sink, GST_EVENT_CAPS);
  ExpectEvent(sink, GST_EVENT_SEGMENT);

  GstBufferPool* pool = gst_buffer_pool_new();
  GstStructure* config = gst_buffer_pool_get_config(pool);
  gst_buffer_pool_config_set_params(config, caps, 128, 1, 1);
  Check(gst_buffer_pool_set_config(pool, config) && gst_buffer_pool_set_active(pool, TRUE), "pool of one");
  auto acquire = [&](guint64 sequence) {
    GstBufferPoolAcquireParams params{};
    params.flags = GST_BUFFER_POOL_ACQUIRE_FLAG_DONTWAIT;
    GstBuffer* buffer = nullptr;
    Check(gst_buffer_pool_acquire_buffer(pool, &buffer, &params) == GST_FLOW_OK, "producer pool did not drain");
    GST_BUFFER_PTS(buffer) = sequence;
    GST_BUFFER_DURATION(buffer) = 1;
    return buffer;
  };
  auto push = [&](GstBuffer* buffer) {
    return std::async(std::launch::async, [=]() { return gst_pad_push(output, buffer); });
  };
  auto expect_buffer = [&](GstBuffer* expected) {
    auto* item = TakeProgramHandoff(sink);
    Check(item == GST_MINI_OBJECT_CAST(expected), "expected original buffer");
    gst_mini_object_unref(item);
  };

  GstBuffer* first = acquire(1);
  auto first_push = push(first);
  // The initial preroll has committed to PLAYING, then render holds the frame.
  Check(gst_element_get_state(pipeline, nullptr, nullptr, GST_SECOND) == GST_STATE_CHANGE_SUCCESS, "first preroll");
  WaitForRender(sink);
  WakeProgramHandoff(sink);
  Check(!TakeProgramHandoff(sink), "control wake before read");
  set_state(GST_STATE_PAUSED);
  Check(!TakeProgramHandoff(sink), "pause wakes reader");
  Check(first_push.wait_for(0s) != std::future_status::ready, "pause lost parked frame");
  set_state(GST_STATE_PLAYING);
  expect_buffer(first);
  Check(first_push.get() == GST_FLOW_OK, "resume handed over frame");
  GstBuffer* second = acquire(2);
  auto second_push = push(second);
  expect_buffer(second);
  Check(second_push.get() == GST_FLOW_OK, "second frame from pool of one");

  auto waiting = std::async(std::launch::async, [=]() { return TakeProgramHandoff(sink); });
  WakeProgramHandoff(sink);
  Check(!waiting.get(), "wake a waiting reader");
  push_event(gst_event_new_tag(gst_tag_list_new_empty()));
  auto old = push(acquire(3));
  WaitForRender(sink);
  push_event(gst_event_new_flush_start());
  Check(old.get() == GST_FLOW_FLUSHING, "flush withdraws offered frame");
  Check(!TakeProgramHandoff(sink), "flush wakes reader");
  push_event(gst_event_new_flush_stop(TRUE));
  push_event(gst_event_new_segment(&segment));
  ExpectEvent(sink, GST_EVENT_FLUSH_STOP);
  ExpectEvent(sink, GST_EVENT_SEGMENT);

  auto third = acquire(4);
  auto last = push(third);
  expect_buffer(third);
  Check(last.get() == GST_FLOW_OK, "post-seek frame");
  push_event(gst_event_new_eos());
  ExpectEvent(sink, GST_EVENT_EOS);
  set_state(GST_STATE_READY);
  Check(!TakeProgramHandoff(sink), "ready stops reader");

  set_state(GST_STATE_PLAYING);
  push_event(gst_event_new_stream_start("restarted"));
  push_event(gst_event_new_caps(caps));
  push_event(gst_event_new_segment(&segment));
  auto stopped = push(acquire(5));
  Check(gst_element_get_state(pipeline, nullptr, nullptr, GST_SECOND) == GST_STATE_CHANGE_SUCCESS, "restart preroll");
  WaitForRender(sink);
  set_state(GST_STATE_READY);
  Check(stopped.get() == GST_FLOW_FLUSHING, "ready withdraws waiting frame");

  // No reader drains this event-only stream. The ninth pending record
  // must fail immediately, including when the producer never pushes a frame.
  set_state(GST_STATE_PLAYING);
  push_event(gst_event_new_stream_start("event-only"));
  push_event(gst_event_new_caps(caps));
  push_event(gst_event_new_segment(&segment));
  auto custom = []() { return gst_event_new_custom(GST_EVENT_CUSTOM_DOWNSTREAM, gst_structure_new_empty("control")); };
  for (int i = 0; i < 5; ++i)
    push_event(custom());
  Check(!gst_pad_push_event(output, custom()), "stalled reader must bound serialized events");
  GstBus* bus = gst_element_get_bus(pipeline);
  GstMessage* error = gst_bus_timed_pop_filtered(bus, GST_SECOND, GST_MESSAGE_ERROR);
  Check(error && GST_MESSAGE_SRC(error) == GST_OBJECT(sink), "overflow posts sink error");
  gst_message_unref(error);
  gst_object_unref(bus);
  Check(!TakeProgramHandoff(sink), "failed run cannot deliver old events");

  set_state(GST_STATE_NULL);
  gst_pad_unlink(output, input);
  gst_pad_set_active(output, FALSE);
  gst_buffer_pool_set_active(pool, FALSE);
  gst_object_unref(pool);
  gst_caps_unref(caps);
  gst_object_unref(input);
  gst_object_unref(output);
  gst_object_unref(pipeline);
}
} // namespace

int main() {
  gst_init(nullptr, nullptr);
  Run();
  return 0;
}
