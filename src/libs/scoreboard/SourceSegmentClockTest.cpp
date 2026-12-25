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

// What a frame made of `buffer` says of the game clock. The buffer's metadata reaches the frame through the
// function the stream mux hands it over with.
std::optional<GstClockTime> FrameTime(GstBuffer* buffer) {
  NvDsBatchMeta* batch = nvds_create_batch_meta(1);
  NvDsFrameMeta* frame = nvds_acquire_frame_meta_from_pool(batch);
  nvds_add_frame_meta_to_batch(batch, frame);
  if (buffer)
    nvds_copy_gst_meta_to_frame_meta(buffer, batch, frame);
  const std::optional<GstClockTime> time = hm::scoreboard::SourceSegmentGameTime(frame);
  nvds_destroy_batch_meta(batch);
  return time;
}

// Whether a buffer got through and its frame carries exactly this stamp.
bool carries(const std::optional<std::optional<GstClockTime>>& stamped, GstClockTime expected) {
  return stamped.has_value() && stamped->has_value() && **stamped == expected;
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

  // What a frame says after one buffer at `pts`, in a time segment that begins at `start` and gives that moment
  // the stream time `time`. Nothing at all when the buffer did not get through.
  std::optional<std::optional<GstClockTime>> Stamped(GstClockTime start, GstClockTime time, GstClockTime pts) {
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    segment.start = start;
    segment.position = start;
    segment.time = time;
    GstBuffer* buffer = gst_buffer_new();
    GST_BUFFER_PTS(buffer) = pts;
    gst_clear_buffer(&kept_);
    if (!gst_pad_send_event(input_, gst_event_new_segment(&segment)) || gst_pad_chain(input_, buffer) != GST_FLOW_OK ||
        !kept_)
      return std::nullopt;
    return FrameTime(kept_);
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
  ok &= expect(
      carries(sought.Stamped(kRequested, kRequested, kRequested + GST_SECOND / 2), kRequested + GST_SECOND / 2 - kTrim),
      "A frame after the seek must carry its stream time less the trim");
  ok &= expect(
      carries(sought.Stamped(kRequested, kRequested, GST_CLOCK_TIME_NONE), GST_CLOCK_TIME_NONE),
      "A frame without a presentation time must carry an explicit no-time");

  // A source asked for nothing: its first segment counts, and the trim is still not game time.
  Source unsought(kTrim, 0);
  ok &= expect(unsought.ready(), "The clock must install on a second source");
  if (!ok)
    return 1;
  ok &= expect(
      carries(unsought.Stamped(0, 0, GST_SECOND), GST_CLOCK_TIME_NONE),
      "A frame inside the trim must carry an explicit no-time");
  ok &= expect(
      carries(unsought.Stamped(0, 0, kTrim + GST_SECOND / 2), GST_SECOND / 2),
      "A frame past the trim must carry its stream time less the trim");

  // A frame that never crossed such a pad has no stamp at all, which is not the same answer.
  ok &= expect(!FrameTime(nullptr).has_value(), "A frame from another source must carry no stamp");

  if (!ok)
    return 1;
  std::cout << "SourceSegmentClockTest passed\n";
  return 0;
}
