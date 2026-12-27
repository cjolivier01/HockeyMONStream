#include "ProgramWatchPlayout.h"
#include "hstream/src/libs/media/PreviewRunningTime.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>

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

struct TrackPads {
  const char* sink;
  const char* src;
  const char* caps;
};
constexpr TrackPads video_pads{"video_sink", "video_src", "video/x-h264,stream-format=byte-stream,alignment=au"};
constexpr TrackPads audio_pads{"audio_sink", "audio_src", "audio/x-opus"};

struct GstProgramWatch {
  GstBin parent;
  gint rate_num, rate_den;
  guint max_frames, max_age_ms;
  GstElement *video, *audio;
  Playout* plan; // Held by the track probes while their paths are installed.
};
struct GstProgramWatchClass {
  GstBinClass parent;
};
G_DEFINE_TYPE(GstProgramWatch, gst_program_watch, GST_TYPE_BIN)

enum { kRate = 1, kFrames, kAge };

void set_property(GObject* object, guint id, const GValue* value, GParamSpec* spec) {
  auto* self = reinterpret_cast<GstProgramWatch*>(object);
  switch (id) {
    case kRate:
      self->rate_num = gst_value_get_fraction_numerator(value);
      self->rate_den = gst_value_get_fraction_denominator(value);
      break;
    case kFrames:
      self->max_frames = g_value_get_uint(value);
      break;
    case kAge:
      self->max_age_ms = g_value_get_uint(value);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, spec);
  }
}

void get_property(GObject* object, guint id, GValue* value, GParamSpec* spec) {
  auto* self = reinterpret_cast<GstProgramWatch*>(object);
  switch (id) {
    case kRate:
      gst_value_set_fraction(value, self->rate_num, self->rate_den);
      break;
    case kFrames:
      g_value_set_uint(value, self->max_frames);
      break;
    case kAge:
      g_value_set_uint(value, self->max_age_ms);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, spec);
  }
}

bool target_pad(GstProgramWatch* self, const char* name, GstElement* path, const char* inner) {
  auto* ghost = gst_element_get_static_pad(GST_ELEMENT(self), name);
  auto* target = path ? gst_element_get_static_pad(path, inner) : nullptr;
  const bool ok = (!path || target) && gst_ghost_pad_set_target(GST_GHOST_PAD(ghost), target);
  gst_clear_object(&target);
  gst_object_unref(ghost);
  return ok;
}

bool add_track(GstProgramWatch* self, const TrackPads& pads, const std::shared_ptr<Playout>& plan, bool video) {
  // Only admitted packets enter the bounded queue and clocksync. The archive
  // is isolated by the leaky ingress before each monitor encoder.
  const std::string description = std::string("capsfilter caps=") + pads.caps + " ! queue name=pending ! clocksync";
  GError* error = nullptr;
  auto* path = gst_parse_bin_from_description(description.c_str(), TRUE, &error);
  if (!path || error) {
    GST_ELEMENT_ERROR(
        self,
        CORE,
        MISSING_PLUGIN,
        ("Cannot create Program Watch pacing path"),
        ("%s", error ? error->message : "no bin"));
    g_clear_error(&error);
    gst_clear_object(&path);
    return false;
  }
  gst_object_set_name(GST_OBJECT(path), video ? "video" : "audio");
  if (!gst_bin_add(GST_BIN(self), path)) {
    gst_object_unref(path);
    return false;
  }
  (video ? self->video : self->audio) = path;
  auto* queue = gst_bin_get_by_name(GST_BIN(path), "pending");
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
  gst_object_unref(queue);
  return target_pad(self, pads.sink, path, "sink") && target_pad(self, pads.src, path, "src");
}

void remove_track(GstProgramWatch* self, const TrackPads& pads, GstElement*& path) {
  if (path) {
    target_pad(self, pads.sink, nullptr, "sink");
    target_pad(self, pads.src, nullptr, "src");
    gst_element_set_state(path, GST_STATE_NULL);
    gst_bin_remove(GST_BIN(self), path);
    path = nullptr;
  }
}

bool linked(GstElement* element, const char* name) {
  auto* pad = gst_element_get_static_pad(element, name);
  const bool result = gst_pad_is_linked(pad);
  gst_object_unref(pad);
  return result;
}

GstStateChangeReturn change_state(GstElement* element, GstStateChange transition) {
  auto* self = reinterpret_cast<GstProgramWatch*>(element);
  // Install a fresh mapping for each playback, including reuse after EOS.
  if (transition == GST_STATE_CHANGE_READY_TO_PAUSED) {
    const bool audio = linked(element, audio_pads.sink);
    if (!self->rate_num || !self->rate_den || !self->max_frames || !self->max_age_ms ||
        !linked(element, video_pads.sink) || !linked(element, video_pads.src) ||
        audio != linked(element, audio_pads.src)) {
      GST_ELEMENT_ERROR(
          self, CORE, NEGOTIATION, ("Program Watch requires pacing settings and both pads of each track"), (nullptr));
      return GST_STATE_CHANGE_FAILURE;
    }
    auto plan = std::make_shared<Playout>(self->rate_num, self->rate_den, self->max_frames, self->max_age_ms);
    if (!add_track(self, video_pads, plan, true) || (audio && !add_track(self, audio_pads, plan, false))) {
      remove_track(self, audio_pads, self->audio);
      remove_track(self, video_pads, self->video);
      return GST_STATE_CHANGE_FAILURE;
    }
    self->plan = plan.get();
  }
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY && self->plan) {
    std::lock_guard lock(self->plan->mutex);
    self->plan->flushing = true;
    self->plan->changed.notify_all();
  }
  auto result = GST_ELEMENT_CLASS(gst_program_watch_parent_class)->change_state(element, transition);
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY ||
      (transition == GST_STATE_CHANGE_READY_TO_PAUSED && result == GST_STATE_CHANGE_FAILURE)) {
    self->plan = nullptr;
    remove_track(self, audio_pads, self->audio);
    remove_track(self, video_pads, self->video);
  }
  return result;
}

void gst_program_watch_class_init(GstProgramWatchClass* klass) {
  auto* element = GST_ELEMENT_CLASS(klass);
  element->change_state = change_state;
  gst_element_class_set_static_metadata(
      element,
      "Program Watch playout",
      "Bin/Filter",
      "Pace encoded monitor audio and video on one presentation timeline",
      "HStream");
  for (const auto& pads : {video_pads, audio_pads}) {
    auto* caps = gst_caps_from_string(pads.caps);
    gst_element_class_add_pad_template(element, gst_pad_template_new(pads.sink, GST_PAD_SINK, GST_PAD_ALWAYS, caps));
    gst_element_class_add_pad_template(element, gst_pad_template_new(pads.src, GST_PAD_SRC, GST_PAD_ALWAYS, caps));
    gst_caps_unref(caps);
  }
  auto* object = G_OBJECT_CLASS(klass);
  object->set_property = set_property;
  object->get_property = get_property;
  const auto flags = static_cast<GParamFlags>(G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS);
  g_object_class_install_property(
      object,
      kRate,
      gst_param_spec_fraction("frame-rate", "Frame rate", "Monitor video rate", 0, 1, G_MAXINT, 1, 0, 1, flags));
  g_object_class_install_property(
      object,
      kFrames,
      g_param_spec_uint("max-frames", "Maximum frames", "Maximum pending video frames", 0, G_MAXUINT, 0, flags));
  g_object_class_install_property(
      object,
      kAge,
      g_param_spec_uint(
          "max-age-ms", "Maximum age", "Maximum queued presentation time in milliseconds", 0, G_MAXUINT, 0, flags));
}

void gst_program_watch_init(GstProgramWatch* self) {
  auto* klass = GST_ELEMENT_GET_CLASS(self);
  for (const auto& pads : {video_pads, audio_pads}) {
    for (auto* name : {pads.sink, pads.src}) {
      auto* templ = gst_element_class_get_pad_template(klass, name);
      gst_element_add_pad(GST_ELEMENT(self), gst_ghost_pad_new_no_target_from_template(name, templ));
    }
  }
}
} // namespace

bool RegisterProgramWatchPlayout() {
  static const bool registered =
      gst_element_register(nullptr, "hmprogramwatchplayout", GST_RANK_NONE, gst_program_watch_get_type());
  return registered;
}
} // namespace hm::preview
