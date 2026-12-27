#include "hstream/src/gst-plugins/gst-program-watch/ProgramWatchPlayout.h"

#include <gst/app/gstappsrc.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <iostream>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace {
constexpr GstClockTime kFrame = 20 * GST_MSECOND;
struct Capture {
  std::mutex mutex;
  std::condition_variable changed;
  std::map<guint, GstClockTime> by_source;
  std::vector<guint> order;
};
GstPadProbeReturn record(GstPad*, GstPadProbeInfo* info, gpointer data) {
  auto& capture = *static_cast<Capture*>(data);
  auto* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
  guint source = 0;
  gst_buffer_extract(buffer, 1, &source, sizeof(source));
  std::lock_guard lock(capture.mutex);
  capture.by_source[source] = GST_BUFFER_PTS(buffer);
  capture.order.push_back(source);
  capture.changed.notify_all();
  return GST_PAD_PROBE_OK;
}
void observe(GstElement* element, Capture* capture) {
  auto* pad = gst_element_get_static_pad(element, "sink");
  gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, record, capture, nullptr);
  gst_object_unref(pad);
}
GstBuffer* packet(guint index, bool key) {
  // The probe observes complete private encoded buffers before the payloader.
  // The first byte is an Opus TOC and the remaining bytes identify the sample.
  auto* b = gst_buffer_new_allocate(nullptr, 1 + sizeof(index), nullptr);
  const guint8 toc = 0xf8;
  gst_buffer_fill(b, 0, &toc, 1);
  gst_buffer_fill(b, 1, &index, sizeof(index));
  GST_BUFFER_PTS(b) = kFrame * index;
  GST_BUFFER_DURATION(b) = kFrame;
  if (!key)
    GST_BUFFER_FLAG_SET(b, GST_BUFFER_FLAG_DELTA_UNIT);
  return b;
}
bool push(GstElement* src, guint index, bool key, guint frames) {
  auto* b = packet(index, key);
  if (index != 0)
    return gst_app_src_push_buffer(GST_APP_SRC(src), b) == GST_FLOW_OK;
  GstSegment segment;
  gst_segment_init(&segment, GST_FORMAT_TIME);
  segment.stop = kFrame * frames;
  auto* caps = gst_app_src_get_caps(GST_APP_SRC(src));
  auto* sample = gst_sample_new(b, caps, &segment, nullptr);
  const auto result = gst_app_src_push_sample(GST_APP_SRC(src), sample);
  gst_sample_unref(sample);
  gst_caps_unref(caps);
  gst_buffer_unref(b);
  return result == GST_FLOW_OK;
}

bool wait_for_count(Capture& capture, size_t count) {
  std::unique_lock lock(capture.mutex);
  return capture.changed.wait_for(lock, std::chrono::seconds(3), [&] { return capture.order.size() >= count; });
}

bool finish(GstElement* pipeline) {
  auto* bus = gst_element_get_bus(pipeline);
  auto* message = gst_bus_timed_pop_filtered(bus, 3 * GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
  const bool eos = message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS;
  if (message)
    gst_message_unref(message);
  gst_object_unref(bus);
  return eos;
}

bool stalled_monitor() {
  // A tee still owns each original encoded buffer when the monitor rewrites
  // its header. Hold the monitor output while the sibling archive drains.
  Capture archive, blocked;
  GError* error = nullptr;
  auto* graph = gst_parse_launch(
      "appsrc name=input is-live=true format=time handle-segment-change=true "
      "caps=video/x-h264,stream-format=byte-stream,alignment=au ! tee name=t "
      "t. ! queue ! fakesink name=archive async=false sync=false "
      "t. ! queue leaky=downstream max-size-buffers=1 ! watch.video_sink "
      "hmprogramwatchplayout name=watch frame-rate=50/1 max-frames=15 max-age-ms=1000 "
      "watch.video_src ! fakesink name=viewer async=false sync=false",
      &error);
  if (error || !graph) {
    std::cerr << (error ? error->message : "missing monitor pipeline") << '\n';
    g_clear_error(&error);
    gst_clear_object(&graph);
    return false;
  }
  auto* src = gst_bin_get_by_name(GST_BIN(graph), "input");
  auto* archive_sink = gst_bin_get_by_name(GST_BIN(graph), "archive");
  auto* viewer = gst_bin_get_by_name(GST_BIN(graph), "viewer");
  auto* pad = gst_element_get_static_pad(viewer, "sink");
  observe(archive_sink, &archive);
  const auto probe = gst_pad_add_probe(
      pad, GstPadProbeType(GST_PAD_PROBE_TYPE_BLOCK | GST_PAD_PROBE_TYPE_BUFFER), record, &blocked, nullptr);
  constexpr guint frames = 256;
  bool ok = gst_element_set_state(graph, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE && push(src, 0, true, frames) &&
      wait_for_count(blocked, 1);
  for (guint i = 1; i < frames; ++i)
    ok &= push(src, i, i % 5 == 0, frames);
  ok &= wait_for_count(archive, frames);
  gst_pad_remove_probe(pad, probe);
  gst_app_src_end_of_stream(GST_APP_SRC(src));
  ok &= finish(graph);
  {
    std::lock_guard lock(archive.mutex);
    ok &= archive.order.size() == frames;
    for (size_t i = 0; i < archive.order.size(); ++i)
      ok &= archive.order[i] == i && archive.by_source.at(i) == i * kFrame;
  }
  // Reuse the bin after EOS. A delta frame cannot start the new mapping even
  // though the previous playback had already admitted a keyframe.
  ok &= gst_element_set_state(graph, GST_STATE_READY) != GST_STATE_CHANGE_FAILURE;
  Capture restarted;
  observe(viewer, &restarted);
  ok &= gst_element_set_state(graph, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
  ok &= push(src, 0, false, frames) && wait_for_count(archive, frames + 1);
  ok &= push(src, 1, true, frames) && wait_for_count(restarted, 1);
  // A flushing seek while playing must also discard the admitted interval.
  // Drive this pad synchronously so the leaky ingress cannot drop the test delta frame.
  auto* watch = gst_bin_get_by_name(GST_BIN(graph), "watch");
  auto* input = gst_element_get_static_pad(watch, "video_sink");
  ok &= gst_pad_send_event(input, gst_event_new_flush_start());
  ok &= gst_pad_send_event(input, gst_event_new_flush_stop(FALSE));
  GstSegment next;
  gst_segment_init(&next, GST_FORMAT_TIME);
  ok &= gst_pad_send_event(input, gst_event_new_segment(&next));
  ok &= gst_pad_chain(input, packet(2, false)) == GST_FLOW_OK;
  ok &= gst_pad_chain(input, packet(3, true)) == GST_FLOW_OK;
  ok &= wait_for_count(restarted, 2);
  gst_object_unref(input);
  gst_app_src_end_of_stream(GST_APP_SRC(src));
  ok &= finish(graph);
  gst_element_set_state(graph, GST_STATE_NULL);
  ok &= restarted.order == std::vector<guint>{1, 3};
  // Adding a floating child with a duplicate name consumes its reference
  // even on failure. Roll back the failed state change, then retry cleanly.
  auto* collision = gst_element_factory_make("identity", "video");
  ok &= gst_bin_add(GST_BIN(watch), collision);
  ok &= gst_element_set_state(watch, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE;
  gst_element_set_state(watch, GST_STATE_NULL);
  gst_bin_remove(GST_BIN(watch), collision);
  ok &= gst_element_set_state(watch, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE;
  gst_element_set_state(watch, GST_STATE_NULL);
  gst_object_unref(watch);
  gst_object_unref(pad);
  gst_object_unref(viewer);
  gst_object_unref(archive_sink);
  gst_object_unref(src);
  gst_object_unref(graph);
  if (!ok)
    std::cerr << "Stalled video-only monitor, archive timing, or playback after EOS failed\n";
  return ok;
}

bool exercise(bool slow) {
  Capture video, audio;
  auto* pipeline = gst_pipeline_new(nullptr);
  auto add = [&](const char* name) {
    auto* element = gst_element_factory_make(name, nullptr);
    if (!element || !gst_bin_add(GST_BIN(pipeline), element))
      std::abort();
    return element;
  };
  auto* v = add("appsrc");
  auto* a = add("appsrc");
  auto* audio_ingress = add("queue");
  g_object_set(audio_ingress, "leaky", 2, "max-size-buffers", 0u, "max-size-time", 2 * GST_SECOND, nullptr);
  auto* video_out = add("fakesink");
  auto* audio_out = add("rtpopuspay");
  auto* audio_sink = add("fakesink");
  g_object_set(video_out, "async", FALSE, "sync", FALSE, nullptr);
  g_object_set(audio_sink, "async", FALSE, "sync", FALSE, nullptr);
  auto configure = [](GstElement* src, const char* media) {
    auto* caps = gst_caps_from_string(media);
    g_object_set(src, "handle-segment-change", TRUE, "format", GST_FORMAT_TIME, "is-live", TRUE, "caps", caps, nullptr);
    gst_caps_unref(caps);
  };
  configure(v, "video/x-h264,stream-format=byte-stream,alignment=au");
  configure(a, "audio/x-opus,rate=48000,channels=2,channel-mapping-family=0");
  auto* watch = gst_element_factory_make_full(
      "hmprogramwatchplayout", "frame-rate", 50, 1, "max-frames", 15u, "max-age-ms", 1000u, nullptr);
  if (!watch || !gst_bin_add(GST_BIN(pipeline), watch) || !gst_element_link(a, audio_ingress) ||
      !gst_element_link_pads(audio_ingress, "src", watch, "audio_sink") ||
      !gst_element_link_pads(watch, "audio_src", audio_out, "sink") ||
      !gst_element_link_pads(v, "src", watch, "video_sink") ||
      !gst_element_link_pads(watch, "video_src", video_out, "sink") || !gst_element_link(audio_out, audio_sink))
    return false;
  observe(video_out, &video);
  observe(audio_out, &audio);
  if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
    return false;
  bool ok = true;
  const guint frames = slow ? 40 : 245;
  for (guint i = 0; i < frames; ++i) {
    ok &= push(v, i, i % 5 == 0, frames);
    // Audio demux can run ahead of the video pipeline. A decoded AAC burst
    // must not evict Opus packets belonging to the pictures being shown.
    const guint burst = slow ? 1 : 64;
    if (i % burst == 0)
      for (guint j = i; j < std::min(frames, i + burst); ++j)
        ok &= push(a, j, true, frames);
    // Exercise a fast export, a genuine processing stall and slow processing.
    if (i == 200)
      std::this_thread::sleep_for(std::chrono::milliseconds(350));
    std::this_thread::sleep_for(std::chrono::milliseconds(slow ? 40 : i < 200 ? 8 : 28));
  }
  gst_app_src_end_of_stream(GST_APP_SRC(v));
  gst_app_src_end_of_stream(GST_APP_SRC(a));
  ok &= finish(pipeline);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);
  unsigned shared = 0, jumps = 0;
  for (std::size_t i = 0; i < video.order.size(); ++i) {
    const guint source = video.order[i];
    if (i) {
      const auto prior = video.order[i - 1];
      ok &= video.by_source[source] > video.by_source[prior];
      if (source != prior + 1) {
        ++jumps;
        ok &= source % 5 == 0;
      }
    }
    if (audio.by_source.count(source)) {
      ++shared;
      ok &= video.by_source[source] == audio.by_source[source];
    }
  }
  std::cout << video.order.size() << " video frames, " << audio.order.size() << " audio packets, " << shared
            << " matched A/V timestamps, " << jumps << " keyframe jumps\n";
  if (slow)
    return ok && shared >= 30 && !video.order.empty() && video.order.back() >= frames - 3 &&
        video.by_source.at(video.order.back()) > kFrame * frames;
  return ok && shared * 100 >= video.order.size() * 90 && jumps > 0 && video.order.size() >= 80 &&
      video.order.back() >= 240;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  g_log_set_always_fatal(GLogLevelFlags(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL));
  return hm::preview::RegisterProgramWatchPlayout() && stalled_monitor() && exercise(false) && exercise(true) ? 0 : 1;
}
