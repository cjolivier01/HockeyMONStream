#include "hstream/src/libs/scoreboard/SourceSegmentClock.h"

#include <gstnvdsmeta.h>

#include <iostream>
#include <optional>

namespace {

constexpr GstClockTime kTrim = 2 * GST_SECOND;
// What the application asks a camera for: the start of play on the camera's own clock, trim included.
constexpr GstClockTime kRequested = 5 * GST_SECOND;

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

// A frame of a batch, as the stream mux makes one for a buffer.
class Frame {
 public:
  Frame() : batch_(nvds_create_batch_meta(1)), frame_(nvds_acquire_frame_meta_from_pool(batch_)) {
    nvds_add_frame_meta_to_batch(batch_, frame_);
    // The mux sets this on the batches it makes, and a copy of the batch needs it.
    batch_->max_frames_in_batch = 1;
  }

  ~Frame() {
    nvds_destroy_batch_meta(batch_);
  }

  // Another library's user metadata, which the clock's reader has to pass by. The mux gives every frame of a
  // decoded picture such an item. Taken for the stamp, this one reads as 42 seconds.
  void AddOther() {
    static GstClockTime other = 42 * GST_SECOND;
    NvDsUserMeta* item = nvds_acquire_user_meta_from_pool(batch_);
    item->user_meta_data = &other;
    item->base_meta.meta_type = nvds_get_user_meta_type(const_cast<gchar*>("HSTREAM.TEST.NOT_THE_CLOCK"));
    item->base_meta.copy_func = nullptr;
    item->base_meta.release_func = nullptr;
    nvds_add_user_meta_to_frame(frame_, item);
  }

  // Hands the buffer's metadata to the frame through the function the stream mux hands it over with.
  void Take(GstBuffer* buffer) {
    nvds_copy_gst_meta_to_frame_meta(buffer, batch_, frame_);
  }

  std::optional<GstClockTime> Time() const {
    return hm::scoreboard::SourceSegmentGameTime(frame_);
  }

  // What the frame says in a copy of its batch, which is what a tee hands each of its branches.
  std::optional<GstClockTime> CopiedTime() const {
    auto* copy = static_cast<NvDsBatchMeta*>(nvds_batch_meta_copy_func(batch_, nullptr));
    if (!copy)
      return std::nullopt;
    const auto* frame =
        copy->frame_meta_list ? static_cast<const NvDsFrameMeta*>(copy->frame_meta_list->data) : nullptr;
    const std::optional<GstClockTime> time = frame ? hm::scoreboard::SourceSegmentGameTime(frame) : std::nullopt;
    nvds_destroy_batch_meta(copy);
    return time;
  }

 private:
  NvDsBatchMeta* batch_;
  NvDsFrameMeta* frame_;
};

// What a frame made of `buffer` says of the game clock, with another library's item on each side of whatever
// the buffer brings, so that the stamp is never the first item the reader meets.
std::optional<GstClockTime> FrameTime(GstBuffer* buffer) {
  Frame frame;
  frame.AddOther();
  if (buffer)
    frame.Take(buffer);
  frame.AddOther();
  return frame.Time();
}

// Whether a buffer got through and its frame carries exactly this stamp.
bool carries(const std::optional<std::optional<GstClockTime>>& stamped, GstClockTime expected) {
  return stamped.has_value() && stamped->has_value() && **stamped == expected;
}

void CountComplaint(const gchar*, GLogLevelFlags, const gchar* message, gpointer data) {
  ++*static_cast<int*>(data);
  std::cerr << "GStreamer: " << message << '\n';
}

// A source the test feeds by hand: an identity with the clock on its src pad, in front of a sink that takes
// whatever comes.
class Source {
 public:
  Source(GstClockTime trim, GstClockTime requested) {
    pipeline_ = gst_pipeline_new(nullptr);
    GstElement* source = gst_element_factory_make("identity", nullptr);
    GstElement* sink = gst_element_factory_make("fakesink", nullptr);
    if (!pipeline_ || !source || !sink)
      return;
    g_object_set(sink, "sync", FALSE, "async", FALSE, nullptr);
    gst_bin_add_many(GST_BIN(pipeline_), source, sink, nullptr);
    refused_on_sink_ = !hm::scoreboard::InstallSourceSegmentClock(sink, trim, requested);
    installed_ = hm::scoreboard::InstallSourceSegmentClock(source, trim, requested);
    // Added after the clock, so it is given the buffer the clock stamped.
    GstPad* output = gst_element_get_static_pad(source, "src");
    gst_pad_add_probe(output, GST_PAD_PROBE_TYPE_BUFFER, Keep, &kept_, nullptr);
    gst_object_unref(output);
    input_ = gst_element_get_static_pad(source, "sink");
    started_ = gst_element_link(source, sink) &&
        gst_element_set_state(pipeline_, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS &&
        gst_pad_send_event(input_, gst_event_new_stream_start("source-segment-clock-test"));
  }

  ~Source() {
    gst_clear_buffer(&kept_);
    gst_clear_object(&input_);
    if (pipeline_) {
      gst_element_set_state(pipeline_, GST_STATE_NULL);
      gst_object_unref(pipeline_);
    }
  }

  bool ready() const {
    return started_ && installed_ && refused_on_sink_;
  }

  // One buffer at `pts` through the pad, in a segment of `format` that begins at `start` and gives that moment
  // the stream time `time`. The stamped buffer, or nothing when it did not get through. It stays the source's.
  GstBuffer* Push(GstClockTime start, GstClockTime time, GstClockTime pts, GstFormat format = GST_FORMAT_TIME) {
    GstSegment segment;
    gst_segment_init(&segment, format);
    segment.start = start;
    segment.position = start;
    segment.time = time;
    GstBuffer* buffer = gst_buffer_new();
    GST_BUFFER_PTS(buffer) = pts;
    gst_clear_buffer(&kept_);
    if (!gst_pad_send_event(input_, gst_event_new_segment(&segment)) || gst_pad_chain(input_, buffer) != GST_FLOW_OK)
      return nullptr;
    return kept_;
  }

  // What a frame says after such a buffer. Nothing at all when the buffer did not get through.
  std::optional<std::optional<GstClockTime>> Stamped(
      GstClockTime start,
      GstClockTime time,
      GstClockTime pts,
      GstFormat format = GST_FORMAT_TIME) {
    GstBuffer* stamped = Push(start, time, pts, format);
    if (!stamped)
      return std::nullopt;
    return FrameTime(stamped);
  }

 private:
  static GstPadProbeReturn Keep(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto** kept = static_cast<GstBuffer**>(data);
    gst_clear_buffer(kept);
    *kept = gst_buffer_ref(GST_PAD_PROBE_INFO_BUFFER(info));
    return GST_PAD_PROBE_OK;
  }

  GstElement* pipeline_{nullptr};
  GstPad* input_{nullptr};
  GstBuffer* kept_{nullptr};
  bool refused_on_sink_{false};
  bool installed_{false};
  bool started_{false};
};

} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  bool ok = true;

  // A camera that is sought to the start of play, as the application does.
  Source sought(kTrim, kRequested);
  ok &= expect(sought.ready(), "The clock must install on a source's src pad and be refused where there is none");
  if (!ok)
    return 1;
  // Preroll comes in the segment the source had before the seek. A frame of it is not game time, though its
  // stream time is past the trim.
  ok &= expect(
      carries(sought.Stamped(0, 0, 3 * GST_SECOND), GST_CLOCK_TIME_NONE),
      "A frame from before the requested position must carry an explicit no-time");
  // After the seek the segment begins at the requested position: game time is stream time less the trim.
  const GstClockTime half_a_second_in = kRequested + GST_SECOND / 2;
  ok &= expect(
      carries(sought.Stamped(kRequested, kRequested, half_a_second_in), half_a_second_in - kTrim),
      "A frame after the seek must carry its stream time less the trim");
  ok &= expect(
      carries(sought.Stamped(kRequested, kRequested, GST_CLOCK_TIME_NONE), GST_CLOCK_TIME_NONE),
      "A frame without a presentation time must carry an explicit no-time");
  // A picture from before the segment's start has no stream time.
  ok &= expect(
      carries(sought.Stamped(kRequested, kRequested, kRequested - GST_SECOND), GST_CLOCK_TIME_NONE),
      "A frame from before its segment must carry an explicit no-time");

  // A segment that does not count time has no stream time to give, whatever its numbers, and asking GStreamer
  // for one is a programming error it complains of.
  int complaints = 0;
  const guint watching = g_log_set_handler("GStreamer", G_LOG_LEVEL_CRITICAL, CountComplaint, &complaints);
  ok &= expect(
      carries(sought.Stamped(0, kRequested, half_a_second_in, GST_FORMAT_BYTES), GST_CLOCK_TIME_NONE) &&
          complaints == 0,
      "A frame of a segment that is not in time must carry an explicit no-time, without a complaint");
  g_log_remove_handler("GStreamer", watching);

  // A tee hands each branch a copy of the batch. The stamp has to be in the copy.
  if (GstBuffer* stamped = sought.Push(kRequested, kRequested, half_a_second_in)) {
    Frame frame;
    frame.Take(stamped);
    ok &= expect(
        frame.CopiedTime() == std::optional<GstClockTime>(half_a_second_in - kTrim),
        "A copy of the batch must carry the frame's stamp");
  } else {
    ok = expect(false, "A buffer after the seek must get through");
  }

  // A source asked for nothing: its first segment counts, and the trim is still not game time.
  Source unsought(kTrim, 0);
  if (!expect(unsought.ready(), "The clock must install on a second source"))
    return 1;
  ok &= expect(
      carries(unsought.Stamped(0, 0, GST_SECOND), GST_CLOCK_TIME_NONE),
      "A frame inside the trim must carry an explicit no-time");
  ok &= expect(carries(unsought.Stamped(0, 0, kTrim), 0), "The frame at the trim must be game time zero");
  ok &= expect(
      carries(unsought.Stamped(0, 0, kTrim + GST_SECOND / 2), GST_SECOND / 2),
      "A frame past the trim must carry its stream time less the trim");

  // A frame that never crossed such a pad has no stamp at all, which is not the same answer, and another
  // library's item on it is not one.
  ok &= expect(!FrameTime(nullptr).has_value(), "A frame from another source must carry no stamp");

  if (!ok)
    return 1;
  std::cout << "SourceSegmentClockTest passed\n";
  return 0;
}
