#include "ProgramWatchPlayout.h"

#include <gst/app/gstappsrc.h>

#include <algorithm>
#include <chrono>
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
  return GST_PAD_PROBE_OK;
}
void observe(GstElement* element, Capture* capture) {
  auto* pad = gst_element_get_static_pad(element, "sink");
  gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, record, capture, nullptr);
  gst_object_unref(pad);
}
bool push(GstElement* src, guint index, bool key, guint frames) {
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
  hm::preview::ConfigureProgramWatchAudioIngress(audio_ingress, 1000);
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
  if (!hm::preview::LinkProgramWatchVideo(pipeline, video_out, v, video_out, 50, 1, 15, 1000) ||
      !gst_element_link(a, audio_ingress) ||
      !hm::preview::LinkProgramWatchAudio(pipeline, video_out, audio_ingress, audio_out) ||
      !gst_element_link(audio_out, audio_sink))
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
  auto* bus = gst_element_get_bus(pipeline);
  auto* eos = gst_bus_timed_pop_filtered(bus, 3 * GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
  ok &= eos && GST_MESSAGE_TYPE(eos) == GST_MESSAGE_EOS;
  if (eos)
    gst_message_unref(eos);
  gst_object_unref(bus);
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
  return exercise(false) && exercise(true) ? 0 : 1;
}
