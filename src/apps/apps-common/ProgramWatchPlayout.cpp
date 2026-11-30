#include "ProgramWatchPlayout.h"
#include "PreviewRunningTime.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>

namespace hm::preview {
namespace {
struct Interval {
  GstClockTime begin, end, presentation;
};

// A batch can run much faster than wall time. Admit short contiguous pieces
// of its video and corresponding audio. Start the next piece at a keyframe
// and place it immediately after the preceding one on the viewer clock.
struct Playout {
  Playout(guint n, guint d, guint frames, guint age)
      : frame(gst_util_uint64_scale_round(GST_SECOND, d, n)),
        window(std::min<GstClockTime>(age * GST_MSECOND, frames * frame)),
        capacity(frames) {}

  GstClockTime Video(GstClockTime source, GstClockTime duration, GstClockTime now, bool key, bool* discontinuity) {
    std::lock_guard lock(mutex);
    // Audio can retire skipped source time as soon as video passes it.
    // Waiting for the next admitted keyframe would fill the audio ingress.
    observed_end = std::max(observed_end, source + duration);
    changed.notify_all();
    while (pieces.size() > 1 &&
           pieces.front().presentation + (pieces.front().end - pieces.front().begin) + window < now)
      pieces.pop_front();
    const auto lead = std::min(2 * frame, window / 4);
    if (!pieces.empty()) {
      const auto& last = pieces.back();
      const auto end = last.presentation + (last.end - last.begin);
      if (source < last.begin || source + frame < last.end)
        skipping = true;
      if (!skipping) {
        const auto due = last.presentation + (source - last.begin);
        if (due > now + window) {
          skipping = true;
        } else if (due + lead >= now) {
          pieces.back().end = std::max(last.end, source + duration);
          return due;
        }
      }
      // Wait for some of the buffered pictures to play before switching.
      // At a slow producer a late picture can start another mapping without
      // breaking the codec reference chain if no picture was discarded.
      if ((skipping && !key) || end > now + window / 2)
        return GST_CLOCK_TIME_NONE;
    } else if (!key) {
      return GST_CLOCK_TIME_NONE;
    }
    const auto due = pieces.empty()
        ? now + lead
        : std::max(now + lead, pieces.back().presentation + (pieces.back().end - pieces.back().begin));
    pieces.push_back({source, source + duration, due});
    while (pieces.size() > capacity)
      pieces.pop_front();
    *discontinuity = skipping || pieces.size() == 1;
    skipping = false;
    return due;
  }

  GstClockTime Audio(GstClockTime source, GstClockTime duration, const std::atomic<bool>& interrupted) {
    std::unique_lock lock(mutex);
    const auto known = [&] { return ended || interrupted.load() || flushing || source + duration <= observed_end; };
    if (!changed.wait_for(lock, std::chrono::nanoseconds(window), known) || interrupted.load() || flushing)
      return GST_CLOCK_TIME_NONE;
    for (auto i = pieces.rbegin(); i != pieces.rend(); ++i) {
      if (source < i->begin)
        continue;
      if (source + duration <= i->end)
        return i->presentation + (source - i->begin);
      break;
    }
    return GST_CLOCK_TIME_NONE;
  }

  GstClockTime frame, window;
  GstClockTime observed_end = 0;
  guint capacity;
  std::mutex mutex;
  std::condition_variable changed;
  std::deque<Interval> pieces;
  bool skipping = false, ended = false, flushing = false;
};

const GQuark playout_key = g_quark_from_static_string("hstream-program-watch-playout");

struct Track {
  std::shared_ptr<Playout> playout;
  GstElement* clock_source;
  bool video;
  GstSegment segment;
  GstClockTime last_end = GST_CLOCK_TIME_NONE;
  std::atomic<bool> interrupted{false};
};

GstPadProbeReturn map_buffer(GstPad*, GstPadProbeInfo* info, gpointer data) {
  auto& track = *static_cast<Track*>(data);
  auto& plan = *track.playout;
  if (GST_PAD_PROBE_INFO_TYPE(info) & (GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_EVENT_FLUSH)) {
    auto* event = GST_PAD_PROBE_INFO_EVENT(info);
    const auto type = GST_EVENT_TYPE(event);
    if (type == GST_EVENT_SEGMENT) {
      gst_event_copy_segment(event, &track.segment);
      track.last_end = GST_CLOCK_TIME_NONE;
      if (track.segment.format == GST_FORMAT_TIME) {
        // A slow export can outlive the source segment. Its monitor has a
        // fresh open-ended segment whose timestamps are pipeline running time.
        GstSegment output;
        gst_segment_init(&output, GST_FORMAT_TIME);
        auto* mapped = gst_event_new_segment(&output);
        gst_event_set_seqnum(mapped, gst_event_get_seqnum(event));
        gst_event_unref(event);
        GST_PAD_PROBE_INFO_DATA(info) = mapped;
      }
    }
    if (type == GST_EVENT_FLUSH_START || type == GST_EVENT_FLUSH_STOP || (track.video && type == GST_EVENT_EOS)) {
      std::lock_guard lock(plan.mutex);
      track.interrupted = type == GST_EVENT_FLUSH_START;
      if (track.video) {
        plan.ended = type == GST_EVENT_EOS;
        plan.flushing = track.interrupted.load();
        if (type != GST_EVENT_EOS) {
          plan.pieces.clear();
          plan.observed_end = 0;
          plan.skipping = true;
        }
      }
      plan.changed.notify_all();
    }
    return GST_PAD_PROBE_OK;
  }
  auto* in = GST_PAD_PROBE_INFO_BUFFER(info);
  if (!in || track.segment.format != GST_FORMAT_TIME || !GST_BUFFER_PTS_IS_VALID(in))
    return GST_PAD_PROBE_DROP;
  const auto source = gst_segment_to_running_time(&track.segment, GST_FORMAT_TIME, GST_BUFFER_PTS(in));
  if (!GST_CLOCK_TIME_IS_VALID(source))
    return GST_PAD_PROBE_DROP;
  const auto duration = GST_BUFFER_DURATION_IS_VALID(in) ? GST_BUFFER_DURATION(in) : (track.video ? plan.frame : 0);
  if (!duration)
    return GST_PAD_PROBE_DROP;
  bool discontinuity = false;
  GstClockTime due;
  if (track.video) {
    const auto now = PlayingRunningTime(track.clock_source);
    if (!GST_CLOCK_TIME_IS_VALID(now))
      return GST_PAD_PROBE_DROP;
    due = plan.Video(source, duration, now, !GST_BUFFER_FLAG_IS_SET(in, GST_BUFFER_FLAG_DELTA_UNIT), &discontinuity);
  } else {
    due = plan.Audio(source, duration, track.interrupted);
    const auto now = PlayingRunningTime(track.clock_source);
    if (!GST_CLOCK_TIME_IS_VALID(due) || !GST_CLOCK_TIME_IS_VALID(now) || (due < now && now - due > plan.window))
      return GST_PAD_PROBE_DROP;
    discontinuity = !GST_CLOCK_TIME_IS_VALID(track.last_end) || source != track.last_end;
  }
  if (!GST_CLOCK_TIME_IS_VALID(due))
    return GST_PAD_PROBE_DROP;
  // Only the encoded preview AU header is private. Archive headers and raw
  // GPU surfaces never pass through this probe.
  auto* out = gst_buffer_make_writable(in);
  GST_PAD_PROBE_INFO_DATA(info) = out;
  GST_BUFFER_PTS(out) = due;
  GST_BUFFER_DTS(out) = GST_CLOCK_TIME_NONE;
  GST_BUFFER_OFFSET(out) = GST_BUFFER_OFFSET_NONE;
  GST_BUFFER_OFFSET_END(out) = GST_BUFFER_OFFSET_NONE;
  if (discontinuity)
    GST_BUFFER_FLAG_SET(out, GST_BUFFER_FLAG_DISCONT);
  track.last_end = source + duration;
  return GST_PAD_PROBE_OK;
}

bool link_track(
    GstElement* bin,
    GstElement* source,
    GstElement* payloader,
    const std::shared_ptr<Playout>& plan,
    bool video) {
  auto* queue = gst_element_factory_make("queue", nullptr);
  if (!queue)
    return false;
  gst_bin_add(GST_BIN(bin), queue);
  auto* clock = gst_element_factory_make("clocksync", nullptr);
  if (!clock)
    return false;
  gst_bin_add(GST_BIN(bin), clock);
  // Queue only admitted media, already in viewer time. A queue of unfiltered
  // Opus packets can discard audio for admitted pictures while clocksync
  // waits for their playout. Each branch has its own leaky upstream ingress
  // to isolate the archive from transport backpressure.
  g_object_set(queue, "max-size-time", 2 * plan->window, "max-size-buffers", 0u, "flush-on-eos", TRUE, nullptr);
  auto* track = new Track{plan, queue, video, {}};
  gst_segment_init(&track->segment, GST_FORMAT_UNDEFINED);
  auto* pad = gst_element_get_static_pad(queue, "sink");
  gst_pad_add_probe(
      pad,
      static_cast<GstPadProbeType>(
          GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_EVENT_FLUSH),
      map_buffer,
      track,
      [](gpointer data) { delete static_cast<Track*>(data); });
  gst_object_unref(pad);
  if (video) {
    GstCaps* caps = gst_caps_from_string("video/x-h264,stream-format=byte-stream,alignment=au");
    const bool linked = gst_element_link_filtered(source, queue, caps);
    gst_caps_unref(caps);
    if (!linked)
      return false;
  } else {
    // Opus must derive RTP timestamps from the same mapped PTS as H.264,
    // including each jump over discarded source time.
    g_object_set(payloader, "perfect-rtptime", FALSE, nullptr);
    if (!gst_element_link(source, queue))
      return false;
  }
  return gst_element_link_many(queue, clock, payloader, nullptr);
}
} // namespace

void ConfigureProgramWatchAudioIngress(GstElement* queue, guint max_age_ms) {
  // File audio arrives ahead of decoded video. Allow one source-time window
  // for input skew and one for playout. Keep the queue's byte ceiling and
  // shed old monitor samples if transport stalls. The archive has its own tee.
  g_object_set(queue, "leaky", 2, "max-size-buffers", 0u, "max-size-time", 2 * GST_MSECOND * max_age_ms, nullptr);
}

bool LinkProgramWatchVideo(
    GstElement* bin,
    GstElement* endpoint,
    GstElement* parser,
    GstElement* payloader,
    guint rate_num,
    guint rate_den,
    guint max_frames,
    guint max_age_ms) {
  if (!rate_num || !rate_den || !max_frames || !max_age_ms)
    return false;
  auto plan = std::make_shared<Playout>(rate_num, rate_den, max_frames, max_age_ms);
  g_object_set_qdata_full(G_OBJECT(endpoint), playout_key, new std::shared_ptr<Playout>(plan), [](gpointer p) {
    delete static_cast<std::shared_ptr<Playout>*>(p);
  });
  return link_track(bin, parser, payloader, plan, true);
}

bool LinkProgramWatchAudio(GstElement* bin, GstElement* endpoint, GstElement* encoder, GstElement* payloader) {
  auto* plan = static_cast<std::shared_ptr<Playout>*>(g_object_get_qdata(G_OBJECT(endpoint), playout_key));
  return plan ? link_track(bin, encoder, payloader, *plan, false) : gst_element_link(encoder, payloader);
}
} // namespace hm::preview
