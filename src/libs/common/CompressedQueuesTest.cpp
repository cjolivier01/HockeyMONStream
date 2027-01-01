#include "hstream/src/libs/common/CompressedQueues.h"

#include <atomic>
#include <chrono>
#include <fstream>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>

#include "yaml-cpp/yaml.h"

namespace {
void Check(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}

void TestConfiguration(const YAML::Node& baseline) {
  const auto parsed = hm::gst::ReadCompressedQueues(baseline);
  Check(parsed.ok(), "Missing shipped compressed queue limits");
  Check(
      parsed->input.time == 6 * GST_SECOND && parsed->input.bytes == 96 * 1024 * 1024 && parsed->input.buffers == 512 &&
          parsed->output.bytes == 16 * 1024 * 1024 && parsed->output.buffers == 1024,
      "Unexpected baseline");
  for (auto section : {"read_ahead", "archive_queue"}) {
    for (const auto& pair : baseline["playback"][section]) {
      const auto key = pair.first.as<std::string>();
      auto config = YAML::Clone(baseline);
      auto queue = config["playback"][section];
      queue.remove(key);
      Check(!hm::gst::ReadCompressedQueues(config).ok(), "Missing limit accepted");
      for (const char* bad : {"-1", "4294967296", "1.3", "false"}) {
        queue[key] = bad;
        Check(!hm::gst::ReadCompressedQueues(config).ok(), "Invalid limit accepted");
      }
      queue[key] = 0;
      const bool off = key == "max_time_ms" || (key == "max_bytes" && std::string(section) == "archive_queue");
      Check(hm::gst::ReadCompressedQueues(config).ok() == off, "Unbounded queue or refused opt-out");
    }
  }
  auto config = YAML::Clone(baseline);
  config["playback"]["read_ahead"]["max_time_ms"] = 750;
  config["playback"]["read_ahead"]["max_bytes"] = 1024;
  Check(!hm::gst::ReadCompressedQueues(config).ok(), "Unsafe multiqueue byte cap accepted");
  config["playback"]["read_ahead"]["max_bytes"] = 12345678;
  config["playback"]["read_ahead"]["max_buffers"] = 42;
  const auto custom = hm::gst::ReadCompressedQueues(config);
  Check(custom.ok(), "Overrides rejected");
  // Model a multiqueue that decodebin configured before the parser reported
  // the rate. Check the active child separately from its parent property.
  const auto add_queue = [](GstElement* bin) {
    auto* queue = gst_element_factory_make("multiqueue", nullptr);
    Check(queue && gst_bin_add(GST_BIN(bin), queue), "Missing compressed multiqueue");
    g_object_set(queue, "max-size-buffers", 1u, nullptr);
    return queue;
  };
  for (const char* factory : {"decodebin", "queue"}) {
    auto* element = gst_element_factory_make(factory, nullptr);
    Check(element, "Missing input element");
    hm::gst::ConfigureReadAhead(element, custom->input);
    hm::gst::ConfigureReadAhead(element, {}); // Off leaves the reader's own policy alone.
    guint64 time = 0;
    guint bytes = 0, count = 0;
    g_object_get(element, "max-size-time", &time, "max-size-bytes", &bytes, "max-size-buffers", &count, nullptr);
    Check(bytes == 12345678, "Wrong reader byte limit");
    if (GST_IS_BIN(element)) {
      Check(count == 1, "Reader filled before the frame rate was known");
      Check(time == 0, "Hard time limit can starve a sibling during A/V preroll");
      auto* queue = add_queue(element);
      auto* caps = gst_caps_from_string("video/x-h264,framerate=30000/1001");
      gboolean proceed = FALSE;
      g_signal_emit_by_name(element, "autoplug-continue", nullptr, caps, &proceed);
      gst_caps_unref(caps);
      g_signal_emit_by_name(element, "no-more-pads");
      g_object_get(element, "max-size-buffers", &count, nullptr);
      Check(proceed && count == 23, "Video rate did not set the packet target");
      g_object_get(queue, "max-size-buffers", &count, nullptr);
      Check(count == 23, "Late frame rate did not reach the active multiqueue");
    } else {
      Check(count == 42 && time == 750 * GST_MSECOND, "Wrong video-only reader duration");
    }
    gst_object_unref(element);
  }
  auto* unknown = gst_element_factory_make("decodebin", nullptr);
  hm::gst::ConfigureReadAhead(unknown, custom->input);
  auto* queue = add_queue(unknown);
  g_signal_emit_by_name(unknown, "no-more-pads");
  guint fallback = 0;
  g_object_get(unknown, "max-size-buffers", &fallback, nullptr);
  Check(fallback == 42, "Missing frame rate did not use the configured buffer limit");
  g_object_get(queue, "max-size-buffers", &fallback, nullptr);
  Check(fallback == 42, "Missing frame rate left the active multiqueue at one packet");
  gst_object_unref(unknown);
}

struct Writer {
  std::promise<void> resume;
  std::atomic<bool> released{false};
  std::atomic<bool> timed_out{false};
  static GstPadProbeReturn Hold(GstPad*, GstPadProbeInfo*, gpointer data) {
    auto& writer = *static_cast<Writer*>(data);
    writer.timed_out = writer.resume.get_future().wait_for(std::chrono::seconds(5)) != std::future_status::ready;
    return GST_PAD_PROBE_REMOVE;
  }
  static void Release(gpointer data) {
    static_cast<Writer*>(data)->released = true;
  }
};

GstBuffer* Packet(char value) {
  auto* packet = gst_buffer_new_allocate(nullptr, 1, nullptr);
  gst_buffer_fill(packet, 0, &value, 1);
  return packet;
}

// Mimic the muxer's byte segments, including a header rewrite after video and audio.
// The encoder must get its memory back even while the file writer cannot progress.
void TestArchive(bool buffered) {
  Writer writer;
  auto* pipeline = gst_pipeline_new(nullptr);
  auto* mux = gst_element_factory_make("identity", nullptr);
  auto* file = gst_element_factory_make("filesink", nullptr);
  const auto* temp = g_getenv("TEST_TMPDIR");
  Check(temp, "Missing test directory");
  const auto path = std::string(temp) + "/archive.bin";
  g_object_set(file, "location", path.c_str(), "async", FALSE, "sync", FALSE, nullptr);
  gst_bin_add_many(GST_BIN(pipeline), mux, file, nullptr);
  Check(hm::gst::LinkArchiveWriter(GST_BIN(pipeline), mux, file, {buffered ? 1000u : 0u, 10}), "Cannot link archive");
  auto* source = gst_element_get_static_pad(mux, "src");
  auto* target = gst_element_get_static_pad(file, "sink");
  auto* peer = gst_pad_get_peer(source);
  Check(peer && (peer != target) == buffered, "Unexpected queue placement");
  if (buffered) {
    auto* queue = gst_pad_get_parent_element(peer);
    guint64 time = GST_CLOCK_TIME_NONE;
    guint bytes = 0, count = 0;
    g_object_get(queue, "max-size-time", &time, "max-size-bytes", &bytes, "max-size-buffers", &count, nullptr);
    Check(time == 0 && bytes == 1000 && count == 10, "Wrong archive limits");
    gst_object_unref(queue);
  }
  gst_object_unref(peer);
  if (buffered)
    gst_pad_add_probe(target, GST_PAD_PROBE_TYPE_BUFFER, Writer::Hold, &writer, nullptr);
  Check(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "Cannot start archive");
  Check(gst_pad_push_event(source, gst_event_new_stream_start("archive")), "Cannot start stream");
  GstSegment segment;
  gst_segment_init(&segment, GST_FORMAT_BYTES);
  Check(gst_pad_push_event(source, gst_event_new_segment(&segment)), "Cannot start segment");
  char header = '?';
  auto* packet = gst_buffer_new_wrapped_full(GST_MEMORY_FLAG_READONLY, &header, 1, 0, 1, &writer, Writer::Release);
  Check(gst_pad_push(source, packet) == GST_FLOW_OK, "Header failed");
  auto* packets = gst_buffer_list_new();
  gst_buffer_list_add(packets, Packet('V'));
  gst_buffer_list_add(packets, Packet('A'));
  Check(gst_pad_push_list(source, packets) == GST_FLOW_OK, "Payload failed");
  Check(!buffered || writer.released, "Queue pins the encoder's memory");
  writer.resume.set_value();
  Check(gst_pad_push_event(source, gst_event_new_segment(&segment)), "Cannot rewrite header");
  Check(gst_pad_push(source, Packet('H')) == GST_FLOW_OK, "Header rewrite failed");
  Check(gst_pad_push_event(source, gst_event_new_eos()), "EOS rejected");
  auto* bus = gst_element_get_bus(pipeline);
  auto* message = gst_bus_timed_pop_filtered(bus, 5 * GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
  Check(message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS && !writer.timed_out, "Failed to drain archive");
  gst_message_unref(message);
  gst_object_unref(bus);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(source);
  gst_object_unref(target);
  gst_object_unref(pipeline);
  std::ifstream stream(path, std::ios::binary);
  std::string result;
  std::getline(stream, result);
  Check(result == "HVA", "Queue lost or reordered mux output");
}

// A write can fail after the muxer has already handed every packet to
// the queue. The application must see an error before a successful EOS.
void TestArchiveWriteError() {
  auto* pipeline = gst_pipeline_new(nullptr);
  auto* source = gst_element_factory_make("fakesrc", nullptr);
  auto* file = gst_element_factory_make("filesink", nullptr);
  g_object_set(source, "num-buffers", 32, "sizetype", 2, "sizemax", 4096, nullptr);
  g_object_set(file, "location", "/dev/full", "async", FALSE, "sync", FALSE, nullptr);
  gst_bin_add_many(GST_BIN(pipeline), source, file, nullptr);
  Check(hm::gst::LinkArchiveWriter(GST_BIN(pipeline), source, file, {1024 * 1024, 64}), "Cannot link archive");
  auto* bus = gst_element_get_bus(pipeline);
  gst_element_set_state(pipeline, GST_STATE_PLAYING);
  auto* message = gst_bus_timed_pop_filtered(bus, 5 * GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
  Check(
      message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR && GST_MESSAGE_SRC(message) == GST_OBJECT(file),
      "Missing file writer error");
  gst_message_unref(message);
  gst_object_unref(bus);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);
}

// A file sink that keeps the clock writes each packet when its time has come.
// A queue before it is full at once and holds the end of the stream behind
// all of it: with the shipped limits, twenty seconds of these packets. The
// application waits five seconds for that end when it stops.
void TestClockedArchive(hm::gst::ArchiveQueue shipped) {
  auto* pipeline = gst_pipeline_new(nullptr);
  auto* mux = gst_element_factory_make("fakesrc", nullptr);
  auto* file = gst_element_factory_make("filesink", nullptr);
  Check(mux && file, "Missing archive elements");
  const auto* temp = g_getenv("TEST_TMPDIR");
  Check(temp, "Missing test directory");
  const auto path = std::string(temp) + "/clocked.bin";
  // One byte for every 20 ms of stream time, made as fast as it is taken.
  g_object_set(mux, "format", GST_FORMAT_TIME, "sizetype", 2, "sizemax", 1, "datarate", 50, nullptr);
  g_object_set(file, "location", path.c_str(), "async", FALSE, "sync", TRUE, nullptr);
  gst_bin_add_many(GST_BIN(pipeline), mux, file, nullptr);
  Check(hm::gst::LinkArchiveWriter(GST_BIN(pipeline), mux, file, shipped), "Cannot link clocked archive");
  auto* source = gst_element_get_static_pad(mux, "src");
  auto* target = gst_element_get_static_pad(file, "sink");
  auto* peer = gst_pad_get_peer(source);
  Check(peer, "Clocked archive is not linked");
  const bool direct = peer == target;
  gst_object_unref(peer);
  gst_object_unref(source);
  gst_object_unref(target);
  Check(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "Cannot start clocked archive");
  // A stop comes while the archive is written. The application sends the
  // end of the stream to the pipeline's sources and waits for it at the sinks.
  g_usleep(200 * 1000);
  const bool sent = gst_element_send_event(pipeline, gst_event_new_eos());
  auto* bus = gst_element_get_bus(pipeline);
  auto* message = gst_bus_timed_pop_filtered(bus, 5 * GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
  const bool ended = message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS;
  if (message)
    gst_message_unref(message);
  gst_object_unref(bus);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);
  Check(sent && ended, "A clocked archive did not end within the five seconds of a stop");
  Check(direct, "Queue before a sink that keeps the clock");
}
} // namespace

int main(int argc, char** argv) {
  try {
    gst_init(&argc, &argv);
    Check(argc == 2, "Expected baseline");
    const auto baseline = YAML::LoadFile(argv[1]);
    TestConfiguration(baseline);
    TestArchive(false);
    TestArchive(true);
    TestArchiveWriteError();
    TestClockedArchive(hm::gst::ReadCompressedQueues(baseline)->output);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
