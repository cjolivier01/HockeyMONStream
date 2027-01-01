// The stereo source element (VaStereoSourceElement.h) playing synthetic chapters on the device, into a
// sink that discards: the pairs it delivers from a start and from offsets, a number of pairs and none
// after them, the end at the recording's end, a finish and an end-of-stream event behind the pairs taken,
// an end that waits for the pairs its owner counts out, a source finished before its first pair, which
// hands that pair on and ends behind it, an interruption in each of the thread's waits, a failure as a
// message of the element, a start that has no pair among them, and a stop from each state; and the reader
// that goes from one element to the next (TakeReader, GiveReader): what a thread leaves when it is stopped
// while it plays, when it ends at the recording's end and when it is finished, which the next element
// places at its own start and plays from pair nought; that a thread which failed leaves none; that a
// reader of another source, one of whose chapters changed, the chapter the source starts in or one it
// comes to later, and one given behind the start are not used, and the element then plays as one that was
// given none; and that a reader nobody takes, and one given to an element that never starts, end with
// their element and leave no chapter open. And a reader that was made ahead of its source and stands at a
// place (unit 24c): a source whose start is that place takes it where it stands and places none, and plays
// the pairs a source that made its own reader plays; one that stands elsewhere or nowhere is placed by the
// source; and one that is not the source's own reader is not used though it stands at the source's start.
// And what a source was given comes back to its giver where the source has not taken it (TakeGivenReader):
// before the source starts, whole, its word unsaid, and the next source's where it stood; and beside a
// source's start, at a distance that grows from none, one of the two has the reader each time and the other
// finds none. The render node of a device that is not there, which only the GPU's runtime answers, is asked
// here too.
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"
#include "hstream/src/libs/dsbase/PoolCounters.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraTestFile.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/program/VaStereoSourceElement.h"

namespace {
using hm::program::VaStereoLentReader;
using hm::program::VaStereoPairLimit;
using hm::program::VaStereoSourceElement;
using hm::program::VaStereoSourceSettings;
using namespace std::chrono_literals;

// One pair's time on the pair clock: the left camera's 25 frames a second.
constexpr GstClockTime kFrame = 40 * GST_MSECOND;
// The left camera: two chapters of 3 and 21 frames. The right: one of 48 at twice the rate, and smaller.
constexpr unsigned kFirstChapter = 3, kPairs = 24;

long checks = 0;
int failures = 0;
// The warnings and criticals GStreamer's own log domain has written: an event sent out of its order is one.
std::atomic<unsigned> gstreamer_complaints{0};

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

struct Files {
  std::filesystem::path left_first, left_second, right;
};

VaStereoSourceSettings Settings(const Files& files, GstVideoFormat format = GST_VIDEO_FORMAT_P010_10LE) {
  VaStereoSourceSettings settings{};
  settings.cameras[0] = {{files.left_first, files.left_second}, {}, hm::gpu::VaVideoCodec::kHevc, 384, 192, 25, 1};
  settings.cameras[1] = {{files.right}, {}, hm::gpu::VaVideoCodec::kHevc, 256, 128, 50, 1};
  settings.gpu_id = 0;
  settings.decoded_format = format;
  settings.queued_pairs = 2;
  settings.reader_pool_frames = 8;
  settings.operation_timeout = 5 * GST_SECOND;
  settings.cancellation_poll = GST_MSECOND;
  return settings;
}

struct Pair {
  // The batch's own timestamp, which the mux gives it and which is not the pair's time, and the time
  // the batch's frames carry, which is: the stages after the mux take their time from the frames.
  GstClockTime buffer_time, time;
  // Each camera's own frame time in its chapter, and its sequence.
  GstClockTime left_source, right_source;
  uint64_t sequence;
  unsigned left_width, right_width;
  int left_format;
};

// One source in a pipeline with a sink that discards and can be held.
struct Graph {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* element = nullptr;
  GstElement* sink = gst_element_factory_make("fakesink", nullptr);
  GstBus* bus = gst_element_get_bus(pipeline);
  std::mutex mutex;
  std::condition_variable changed;
  std::vector<Pair> pairs;
  bool hold = false, end_at_sink = false;
  // The ends that reached the sink, whether the stream's start came before the first of them, and the
  // warnings elements posted.
  unsigned ends_at_sink = 0;
  bool start_at_sink = false, start_before_end = false;
  std::atomic<unsigned> warnings{0};

  explicit Graph(const VaStereoSourceSettings& settings) {
    auto made = VaStereoSourceElement::Create(settings);
    Expect(made.ok(), "the source: " + made.status().ToString());
    element = made.ok() ? *made : gst_bin_new(nullptr);
    g_object_set(sink, "sync", FALSE, "async", FALSE, "enable-last-sample", FALSE, nullptr);
    gst_bin_add_many(GST_BIN(pipeline), element, sink, nullptr);
    Expect(made.ok() && gst_element_link(element, sink), "the source feeds the sink");
    GstPad* pad = gst_element_get_static_pad(sink, "sink");
    gst_pad_add_probe(
        pad, GstPadProbeType(GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM), AtSink, this, nullptr);
    gst_object_unref(pad);
    gst_bus_set_sync_handler(
        bus,
        [](GstBus*, GstMessage* message, gpointer data) {
          if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_WARNING)
            ++static_cast<Graph*>(data)->warnings;
          return GST_BUS_PASS;
        },
        this,
        nullptr);
  }
  ~Graph() {
    Release();
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(bus);
    gst_object_unref(pipeline);
  }

  static GstPadProbeReturn AtSink(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Graph*>(data);
    std::unique_lock lock(self.mutex);
    if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM) {
      if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_STREAM_START)
        self.start_at_sink = true;
      if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_EOS) {
        if (!self.ends_at_sink++)
          self.start_before_end = self.start_at_sink;
        self.end_at_sink = true;
      }
      self.changed.notify_all();
      return GST_PAD_PROBE_OK;
    }
    GstBuffer* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    Pair pair{GST_BUFFER_PTS(buffer), GST_CLOCK_TIME_NONE, GST_CLOCK_TIME_NONE, GST_CLOCK_TIME_NONE, 0, 0, 0, 0};
    auto* meta = gst_buffer_get_nvds_batch_meta(buffer);
    GstMapInfo map = GST_MAP_INFO_INIT;
    if (meta && meta->num_frames_in_batch == 2 && gst_buffer_map(buffer, &map, GST_MAP_READ)) {
      const auto* surface = reinterpret_cast<const NvBufSurface*>(map.data);
      for (auto* node = meta->frame_meta_list; node; node = node->next) {
        const auto* frame = static_cast<const NvDsFrameMeta*>(node->data);
        const auto sequence = hm::decoded_frame_sequence(frame);
        if (!sequence || frame->source_id > 1 || frame->batch_id > 1)
          continue;
        const auto& image = surface->surfaceList[frame->batch_id];
        if (frame->source_id == 0) {
          pair.time = frame->buf_pts;
          pair.left_source = sequence->source_pts;
          pair.sequence = sequence->sequence;
          pair.left_width = image.width;
          pair.left_format = image.colorFormat;
        } else {
          pair.right_source = sequence->source_pts;
          pair.right_width = image.width;
        }
      }
      gst_buffer_unmap(buffer, &map);
    }
    self.pairs.push_back(pair);
    self.changed.notify_all();
    // A held sink keeps the pair it was given, and with it the graph before it.
    self.changed.wait_for(lock, 30s, [&] { return !self.hold; });
    return GST_PAD_PROBE_OK;
  }

  void Hold() {
    std::lock_guard lock(mutex);
    hold = true;
  }
  void Release() {
    {
      std::lock_guard lock(mutex);
      hold = false;
    }
    changed.notify_all();
  }
  bool Play(GstState state = GST_STATE_PLAYING) {
    return gst_element_set_state(pipeline, state) != GST_STATE_CHANGE_FAILURE;
  }
  size_t Arrived() {
    std::lock_guard lock(mutex);
    return pairs.size();
  }
  bool EndAtSink() {
    std::lock_guard lock(mutex);
    return end_at_sink;
  }
  unsigned EndsAtSink() {
    std::lock_guard lock(mutex);
    return ends_at_sink;
  }
  bool StartBeforeEnd() {
    std::lock_guard lock(mutex);
    return start_before_end;
  }
  // Waits for a message of one of the kinds; the caller frees it.
  GstMessage* Message(GstMessageType kinds, std::chrono::milliseconds wait) {
    return gst_bus_timed_pop_filtered(bus, wait.count() * GST_MSECOND, kinds);
  }
  // Whether the stream ended at the sink and on the bus within `wait`, with no error before it.
  bool Ends(std::chrono::milliseconds wait = 10s) {
    GstMessage* message = Message(GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR), wait);
    const bool ended = message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS;
    if (message && !ended)
      std::cout << "the graph failed: " << Text(message) << std::endl;
    if (message)
      gst_message_unref(message);
    return ended && EndAtSink();
  }
  // Whether nothing ends or fails within `wait`.
  bool Quiet(std::chrono::milliseconds wait) {
    GstMessage* message = Message(GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR), wait);
    if (!message)
      return !EndAtSink();
    std::cout << "not quiet: " << (GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS ? "an end" : Text(message))
              << std::endl;
    gst_message_unref(message);
    return false;
  }
  static std::string Text(GstMessage* message) {
    GError* error = nullptr;
    gchar* debug = nullptr;
    gst_message_parse_error(message, &error, &debug);
    std::string text = std::string(error ? error->message : "") + " | " + (debug ? debug : "");
    g_clear_error(&error);
    g_free(debug);
    return text;
  }
  // The error the element posts, as its text; nothing where none comes within `wait`.
  std::string Error(std::chrono::milliseconds wait = 10s) {
    GstMessage* message = Message(GST_MESSAGE_ERROR, wait);
    if (!message)
      return {};
    const bool own = GST_MESSAGE_SRC(message) == GST_OBJECT(element);
    std::string text = Text(message);
    gst_message_unref(message);
    return own ? text : "not the element's: " + text;
  }
  // Waits until the source has taken no further pair for a fifth of a second: the graph is full.
  uint64_t Full() {
    uint64_t taken = VaStereoSourceElement::Pairs(element);
    for (int quiet = 0; quiet < 4;) {
      std::this_thread::sleep_for(50ms);
      const uint64_t now = VaStereoSourceElement::Pairs(element);
      quiet = now == taken ? quiet + 1 : 0;
      taken = now;
    }
    return taken;
  }
  bool Until(const std::function<bool()>& holds, std::chrono::milliseconds wait = 10s) {
    const auto deadline = std::chrono::steady_clock::now() + wait;
    while (!holds()) {
      if (std::chrono::steady_clock::now() >= deadline)
        return false;
      std::this_thread::sleep_for(5ms);
    }
    return true;
  }
  // How long the stop takes, in milliseconds.
  long Stop() {
    const auto began = std::chrono::steady_clock::now();
    Release();
    gst_element_set_state(pipeline, GST_STATE_NULL);
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
  }
};

// The left camera's frame time in its chapter for the pair that begins at the camera's frame `frame`.
GstClockTime LeftSource(unsigned frame) {
  return (frame < kFirstChapter ? frame : frame - kFirstChapter) * kFrame;
}

// How many descriptors of this process are open on a chapter: a reader has its cameras' chapters open,
// and nothing else here has.
int OpenChapters(const Files& files) {
  std::error_code ignored;
  const std::filesystem::path chapters[] = {
      std::filesystem::weakly_canonical(files.left_first, ignored),
      std::filesystem::weakly_canonical(files.left_second, ignored),
      std::filesystem::weakly_canonical(files.right, ignored)};
  int open = 0;
  for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd", ignored)) {
    std::error_code gone;
    const auto target = std::filesystem::read_symlink(entry.path(), gone);
    if (!gone && (target == chapters[0] || target == chapters[1] || target == chapters[2]))
      ++open;
  }
  return open;
}

void TestPlaysToTheEnd(const Files& files, GstVideoFormat format) {
  for (const unsigned start : {0u, 5u}) {
    Graph graph(Settings(files, format));
    Expect(VaStereoSourceElement::Position(graph.element, start * kFrame, {0, 0}).ok(), "a start");
    Expect(graph.Play() && graph.Ends(), "the stream ends at the recording's end");
    const auto pairs = graph.pairs;
    Expect(pairs.size() == kPairs - start, std::to_string(pairs.size()) + " pairs from frame " + std::to_string(start));
    bool in_order = true;
    for (size_t pair = 0; pair < pairs.size() && in_order; ++pair) {
      const auto& got = pairs[pair];
      in_order = got.time == pair * kFrame && got.sequence == pair && got.left_source == LeftSource(start + pair) &&
          got.right_source == (start + pair) * kFrame && got.left_width == 384 && got.right_width == 256 &&
          got.left_format ==
              (format == GST_VIDEO_FORMAT_NV12 ? NVBUF_COLOR_FORMAT_RGBA : NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709);
      if (!in_order)
        std::cout << "pair " << pair << ": batch time " << got.buffer_time << ", frame time " << got.time
                  << ", sequence " << got.sequence << ", left source " << got.left_source << ", right source "
                  << got.right_source << ", widths " << got.left_width << " and " << got.right_width << ", format "
                  << got.left_format << std::endl;
    }
    Expect(in_order, "each pair is the next of both cameras, at its time, in the packed format of its depth");
    Expect(VaStereoSourceElement::Pairs(graph.element) == kPairs - start, "the source counts the pairs it took");
    Expect(VaStereoSourceElement::FirstPairTime(graph.element) == start * kFrame, "the first pair's time is the start");
    // The first pair's video is each camera's as it is decoded: its own size, in the format the source
    // decodes to, at the pair's rate, which is the slower camera's.
    const auto first = VaStereoSourceElement::FirstPair(graph.element);
    Expect(
        first && first->time == start * kFrame && GST_VIDEO_INFO_FORMAT(&first->cameras[0]) == format &&
            GST_VIDEO_INFO_FORMAT(&first->cameras[1]) == format && GST_VIDEO_INFO_WIDTH(&first->cameras[0]) == 384 &&
            GST_VIDEO_INFO_HEIGHT(&first->cameras[0]) == 192 && GST_VIDEO_INFO_WIDTH(&first->cameras[1]) == 256 &&
            GST_VIDEO_INFO_HEIGHT(&first->cameras[1]) == 128 && first->cameras[0].fps_n == 25 &&
            first->cameras[0].fps_d == 1 && first->cameras[1].fps_n == 25 && first->cameras[1].fps_d == 1,
        "the first pair's video is each camera's own, as decoded: " +
            (first ? std::string(gst_video_format_to_string(GST_VIDEO_INFO_FORMAT(&first->cameras[0]))) + " " +
                     std::to_string(GST_VIDEO_INFO_WIDTH(&first->cameras[0])) + "x" +
                     std::to_string(GST_VIDEO_INFO_HEIGHT(&first->cameras[0])) + " " +
                     std::to_string(first->cameras[0].fps_n) + "/" + std::to_string(first->cameras[0].fps_d) + ", " +
                     gst_video_format_to_string(GST_VIDEO_INFO_FORMAT(&first->cameras[1])) + " " +
                     std::to_string(GST_VIDEO_INFO_WIDTH(&first->cameras[1])) + "x" +
                     std::to_string(GST_VIDEO_INFO_HEIGHT(&first->cameras[1])) + " " +
                     std::to_string(first->cameras[1].fps_n) + "/" + std::to_string(first->cameras[1].fps_d)
                   : std::string("none")));
    Expect(
        first && first->cameras[0].colorimetry.matrix != GST_VIDEO_COLOR_MATRIX_UNKNOWN &&
            gst_video_colorimetry_is_equal(&first->cameras[0].colorimetry, &first->cameras[1].colorimetry),
        "and names the cameras' colorimetry");
    Expect(VaStereoSourceElement::Limit(graph.element) == VaStereoPairLimit::kNone, "no bound was given");
    Expect(graph.Stop() < 5000, "a source that ended stops at once");
  }
}

void TestOffsets(const Files& files) {
  // The left camera begins two of its frames in, the right at its first: a mixed-rate pair takes each
  // camera's offset on that camera's own clock.
  Graph graph(Settings(files));
  Expect(VaStereoSourceElement::Position(graph.element, 0, {2, 0}).ok(), "two offsets");
  Expect(graph.Play() && graph.Ends(), "the stream ends");
  Expect(
      graph.pairs.size() == kPairs - 2,
      "the shorter synchronized recording has " + std::to_string(graph.pairs.size()) + " pairs");
  Expect(
      !graph.pairs.empty() && graph.pairs.front().left_source == LeftSource(2) && graph.pairs.front().right_source == 0,
      "the first pair is the left camera's third frame and the right camera's first");
}

void TestBound(const Files& files) {
  Graph graph(Settings(files));
  uint64_t bound = 0;
  Expect(VaStereoSourceElement::BoundPairs(graph.element, 3).ok(), "a bound of three pairs");
  Expect(graph.Play(), "the graph plays");
  Expect(
      graph.Until([&] { return VaStereoSourceElement::Limit(graph.element, &bound) == VaStereoPairLimit::kDelivered; }),
      "the three pairs are delivered");
  Expect(bound == 3 && graph.Until([&] { return graph.Arrived() == 3; }), "three pairs arrive");
  // The source reads no fourth pair and queues no end: its owner ends it.
  Expect(
      graph.Quiet(300ms) && graph.Arrived() == 3 && VaStereoSourceElement::Pairs(graph.element) == 3,
      "nothing follows the third pair");
  Expect(absl::IsFailedPrecondition(VaStereoSourceElement::BoundPairs(graph.element, 9)), "a bound after the start");
  Expect(
      absl::IsFailedPrecondition(VaStereoSourceElement::Position(graph.element, 0, {0, 0})), "a start after the start");
  VaStereoSourceElement::Finish(graph.element, 5 * GST_SECOND);
  Expect(graph.Ends() && graph.Arrived() == 3, "a finish ends the stream behind the three pairs");
  // A second finish, and one after the end, have nothing to do.
  VaStereoSourceElement::Finish(graph.element, 5 * GST_SECOND);
  Expect(VaStereoSourceElement::Limit(graph.element) == VaStereoPairLimit::kDelivered, "the bound stays delivered");
}

// A finish, or an end-of-stream event sent to the pipeline, while the graph holds pairs: every pair the
// source took arrives, and the end after them.
void TestEndsBehindThePairsTaken(const Files& files, bool by_event) {
  Graph graph(Settings(files));
  graph.Hold();
  Expect(graph.Play(), "the graph plays");
  Expect(graph.Until([&] { return graph.Arrived() == 1; }), "the first pair reaches the held sink");
  const uint64_t taken = graph.Full();
  Expect(taken > 1 && taken < kPairs, "the graph is full with " + std::to_string(taken) + " pairs taken");
  if (by_event)
    Expect(gst_element_send_event(graph.pipeline, gst_event_new_eos()), "the pipeline takes the end-of-stream event");
  else
    VaStereoSourceElement::Finish(graph.element, 5 * GST_SECOND);
  Expect(
      graph.Until([&] { return VaStereoSourceElement::Pairs(graph.element) >= taken; }, 1s) && graph.Arrived() == 1,
      "the end waits behind the pairs");
  const uint64_t ended_with = VaStereoSourceElement::Pairs(graph.element);
  Expect(ended_with <= taken + 1, "at most the pair that was being read follows the request");
  graph.Release();
  Expect(graph.Ends(), "the stream ends");
  Expect(
      graph.Arrived() == ended_with,
      std::to_string(graph.Arrived()) + " of " + std::to_string(ended_with) + " pairs taken arrived before the end");
}

// A source whose owner counts the pairs that leave the graph keeps both cameras open until every pair it
// took is out: its end is queued then, at the recording's end and at a finish alike.
void TestKeepsItsEndForThePairsOut(const Files& files) {
  {
    // At the recording's end.
    std::atomic<uint64_t> out{0};
    auto settings = Settings(files);
    settings.pairs_out = [&] { return out.load(); };
    Graph graph(settings);
    Expect(graph.Play() && graph.Until([&] { return graph.Arrived() == kPairs; }), "every pair arrives");
    Expect(graph.Quiet(300ms), "the end waits for the owner's count");
    out = kPairs - 1;
    Expect(graph.Quiet(300ms), "and for the last pair of it");
    out = kPairs;
    Expect(graph.Ends() && graph.Arrived() == kPairs, "the stream ends once every pair is out");
  }
  {
    // At a finish, behind a bound.
    std::atomic<uint64_t> out{0};
    auto settings = Settings(files);
    settings.pairs_out = [&] { return out.load(); };
    Graph graph(settings);
    Expect(VaStereoSourceElement::BoundPairs(graph.element, 3).ok() && graph.Play(), "a bounded graph plays");
    Expect(graph.Until([&] { return graph.Arrived() == 3; }), "three pairs arrive");
    VaStereoSourceElement::Finish(graph.element, 0);
    Expect(graph.Quiet(300ms), "a finish waits for the owner's count too");
    // A count past the pairs taken is as good as the pairs taken.
    out = 5;
    Expect(graph.Ends() && graph.Arrived() == 3, "the stream ends once the three are out");
  }
  {
    // A count that never comes: the source fails by name once its operation's time has run out, and
    // queues no end.
    auto settings = Settings(files);
    settings.operation_timeout = GST_SECOND;
    settings.pairs_out = [] { return uint64_t{1}; };
    Graph graph(settings);
    Expect(VaStereoSourceElement::BoundPairs(graph.element, 2).ok() && graph.Play(), "a bounded graph plays");
    Expect(graph.Until([&] { return graph.Arrived() == 2; }), "two pairs arrive");
    const auto began = std::chrono::steady_clock::now();
    VaStereoSourceElement::Finish(graph.element, 0);
    const std::string error = graph.Error(5s);
    const auto waited = std::chrono::steady_clock::now() - began;
    Expect(
        error.find("Timed out waiting for final stereo pair (1/2)") != std::string::npos,
        "the element says which pairs it waited for: " + error);
    Expect(waited > 900ms && waited < 3s, "after its operation's time");
    Expect(graph.Quiet(200ms), "and queues no end");
    Expect(graph.Stop() < 5000, "it stops at once");
  }
  {
    // A stop while it waits for the count.
    auto settings = Settings(files);
    settings.pairs_out = [] { return uint64_t{0}; };
    Graph graph(settings);
    Expect(graph.Play() && graph.Until([&] { return graph.Arrived() == kPairs; }), "every pair arrives");
    Expect(graph.Quiet(200ms), "the end waits");
    Expect(graph.Stop() < 5000, "a source that waits for its pairs to leave stops at once");
  }
}

// A held source reads no pair and hands the chain none, from at most one pair's read after the hold: the
// pairs it took before stay in the graph, the next pair after the hold is the next of the recording, and
// a source held before its start stands before its first pair.
void TestHeld(const Files& files) {
  {
    // Held between two pairs, then let go: every pair arrives, in order, and the stream ends.
    Graph graph(Settings(files));
    Expect(graph.Play() && graph.Until([&] { return graph.Arrived() >= 2; }), "the first pairs arrive");
    // A source that is not held is let go with nothing to wait for; a hold that is given no time answers
    // no while the thread reads, and stays asked.
    Expect(VaStereoSourceElement::Hold(graph.element, false, 0), "a source that is not held is let go at once");
    Expect(!VaStereoSourceElement::Hold(graph.element, true, 0), "a hold with no time to wait answers no");
    Expect(VaStereoSourceElement::Hold(graph.element, true, 5 * GST_SECOND), "the source is held");
    const uint64_t taken = VaStereoSourceElement::Pairs(graph.element);
    Expect(taken >= 2 && taken < kPairs, "held with " + std::to_string(taken) + " pairs taken");
    Expect(
        graph.Quiet(1s) && VaStereoSourceElement::Pairs(graph.element) == taken && graph.Arrived() <= taken,
        "a held source takes no pair for a second");
    Expect(graph.Until([&] { return graph.Arrived() == taken; }), "the pairs taken before the hold arrive");
    // A second hold of a source that stands returns at once.
    Expect(VaStereoSourceElement::Hold(graph.element, true, 0), "a source that stands is held with no time to wait");
    Expect(VaStereoSourceElement::Hold(graph.element, false, 0), "the hold is let go");
    Expect(graph.Ends() && graph.Arrived() == kPairs, "every pair arrives once the hold is let go");
    bool in_order = true;
    {
      std::lock_guard lock(graph.mutex);
      for (size_t at = 0; at < graph.pairs.size(); ++at)
        in_order = in_order && graph.pairs[at].sequence == at;
    }
    Expect(in_order, "the pair after the hold is the next pair");
  }
  {
    // Held before its start: no pair until it is let go.
    Graph graph(Settings(files));
    Expect(VaStereoSourceElement::Hold(graph.element, true, 0), "a hold before the start");
    Expect(graph.Play(), "the graph plays");
    Expect(
        graph.Quiet(500ms) && VaStereoSourceElement::Pairs(graph.element) == 0 && graph.Arrived() == 0,
        "a source held before its start takes no pair");
    Expect(VaStereoSourceElement::Hold(graph.element, true, 5 * GST_SECOND), "it stands in its hold");
    Expect(VaStereoSourceElement::Hold(graph.element, false, 0), "the hold is let go");
    Expect(graph.Ends() && graph.Arrived() == kPairs, "every pair arrives");
  }
  {
    // Finished while it is held: the end is queued behind the pairs taken, and no pair more is read.
    Graph graph(Settings(files));
    Expect(graph.Play() && graph.Until([&] { return graph.Arrived() >= 1; }), "the first pair arrives");
    Expect(VaStereoSourceElement::Hold(graph.element, true, 5 * GST_SECOND), "the source is held");
    const uint64_t taken = VaStereoSourceElement::Pairs(graph.element);
    VaStereoSourceElement::Finish(graph.element, 5 * GST_SECOND);
    Expect(graph.Ends() && graph.Arrived() == taken, "a held source that is finished ends behind the pairs taken");
    Expect(VaStereoSourceElement::Pairs(graph.element) == taken && taken < kPairs, "and reads no pair more");
    Expect(VaStereoSourceElement::Hold(graph.element, true, 0), "a source that has ended is held at once");
  }
  {
    // Stopped while it is held.
    Graph graph(Settings(files));
    Expect(graph.Play() && graph.Until([&] { return graph.Arrived() >= 1; }), "the first pair arrives");
    Expect(VaStereoSourceElement::Hold(graph.element, true, 5 * GST_SECOND), "the source is held");
    Expect(graph.Stop() < 5000, "a held source stops at once");
  }
  {
    // Behind the last pair of a bound the source stands already: a hold returns at once, and letting it
    // go reads nothing.
    Graph graph(Settings(files));
    Expect(VaStereoSourceElement::BoundPairs(graph.element, 3).ok() && graph.Play(), "a bounded graph plays");
    Expect(graph.Until([&] { return graph.Arrived() == 3; }), "three pairs arrive");
    Expect(VaStereoSourceElement::Hold(graph.element, true, GST_SECOND), "a source behind its bound is held");
    Expect(VaStereoSourceElement::Hold(graph.element, false, 0), "and let go");
    Expect(graph.Quiet(300ms) && VaStereoSourceElement::Pairs(graph.element) == 3, "it reads no fourth pair");
  }
}

// A stream has a pair before its end: a source that is finished before it has handed a pair on hands its
// first pair on, held or not, and ends the stream behind it. (Its chain's mux sends the stream's end from a
// task that an input's first pair starts: an end queued with no pair before it never left the element.)
void TestFinishedBeforeItsFirstPair(const Files& files) {
  const auto live = hm_dsbase_live_surfaces();
  const unsigned complaints = gstreamer_complaints;
  for (const bool by_event : {false, true}) {
    // Finished, or sent an end-of-stream event, while it is held before its first pair.
    Graph graph(Settings(files));
    Expect(VaStereoSourceElement::Position(graph.element, 5 * kFrame, {0, 0}).ok(), "a start");
    Expect(VaStereoSourceElement::Hold(graph.element, true, 0), "a hold before the start");
    Expect(graph.Play(), "the graph plays");
    Expect(
        graph.Quiet(300ms) && VaStereoSourceElement::Pairs(graph.element) == 0 && graph.Arrived() == 0,
        "a source held before its start takes no pair and ends nothing");
    if (by_event)
      Expect(gst_element_send_event(graph.pipeline, gst_event_new_eos()), "the end-of-stream event is taken");
    else
      VaStereoSourceElement::Finish(graph.element, 5 * GST_SECOND);
    const std::string how = by_event ? "sent an end-of-stream event" : "finished";
    Expect(graph.Ends(), "a source " + how + " before its first pair ends the stream, at the sink and on the bus");
    Expect(
        graph.Arrived() == 1 && VaStereoSourceElement::Pairs(graph.element) == 1 && graph.EndsAtSink() == 1,
        "its first pair, and one end: " + std::to_string(graph.Arrived()) + " pairs, " +
            std::to_string(graph.EndsAtSink()) + " ends");
    {
      std::lock_guard lock(graph.mutex);
      Expect(
          graph.pairs.size() == 1 && graph.pairs[0].time == 0 && graph.pairs[0].sequence == 0 &&
              graph.pairs[0].left_source == LeftSource(5) && graph.pairs[0].right_source == 5 * kFrame,
          "the pair is the first at the start");
    }
    Expect(graph.StartBeforeEnd(), "the stream's start reached the sink before its end");
    // A second end-of-stream event is not handed on either: the source has ended the stream.
    Expect(gst_element_send_event(graph.pipeline, gst_event_new_eos()), "a second end-of-stream event is taken");
    std::this_thread::sleep_for(300ms);
    Expect(graph.EndsAtSink() == 1, "and no second end reaches the sink: " + std::to_string(graph.EndsAtSink()));
    Expect(graph.warnings == 0, "no element posts a warning");
    Expect(graph.Stop() < 5000, "a source that ended so stops at once");
  }
  {
    // Finished straight after its start, with no hold: the stream ends behind what was taken, which is
    // one pair at least.
    Graph graph(Settings(files));
    Expect(graph.Play(), "the graph plays");
    VaStereoSourceElement::Finish(graph.element, 5 * GST_SECOND);
    Expect(graph.Ends(), "a source finished straight after its start ends the stream");
    Expect(
        graph.Arrived() >= 1 && graph.Arrived() == VaStereoSourceElement::Pairs(graph.element) &&
            graph.EndsAtSink() == 1,
        "the pairs it took, " + std::to_string(graph.Arrived()) + ", then one end");
    Expect(graph.Stop() < 5000, "and stops at once");
  }
  {
    // A source that has handed a pair on is finished between two pairs, as before: no pair more.
    Graph graph(Settings(files));
    graph.Hold();
    Expect(graph.Play() && graph.Until([&] { return graph.Arrived() == 1; }), "the first pair reaches the held sink");
    const uint64_t taken = graph.Full();
    VaStereoSourceElement::Finish(graph.element, 0);
    graph.Release();
    Expect(graph.Ends() && graph.Arrived() == taken, "a source finished behind pairs ends behind those pairs");
  }
  {
    // In a paused graph the first pair waits in the sink and the end behind it: stopping the graph then
    // frees the source's thread at once.
    Graph graph(Settings(files));
    Expect(VaStereoSourceElement::Hold(graph.element, true, 0), "a hold before the start");
    Expect(graph.Play(GST_STATE_PAUSED), "the graph pauses");
    VaStereoSourceElement::Finish(graph.element, 0);
    Expect(graph.Until([&] { return graph.Arrived() == 1; }), "the first pair reaches the paused sink");
    GstMessage* ended = graph.Message(GST_MESSAGE_EOS, 300ms);
    Expect(!ended, "a paused sink does not say the end yet");
    if (ended)
      gst_message_unref(ended);
    Expect(graph.Stop() < 5000, "a paused graph with a finished source's first pair in its sink stops at once");
  }
  Expect(hm_dsbase_live_surfaces() == live, "every surface of these graphs is back");
  Expect(gstreamer_complaints == complaints, "GStreamer complains of nothing: no event is out of its order");
}

// The wait for the last pairs is measured on the owner's clock where the owner gives one: while that clock
// stands the wait does not run out, however long it lasts, and it runs out once the clock has run.
void TestTheOwnersClock(const Files& files) {
  std::atomic<GstClockTime> clock{7 * GST_SECOND};
  auto settings = Settings(files);
  settings.operation_timeout = GST_SECOND;
  settings.pairs_out = [] { return uint64_t{0}; };
  settings.wait_clock = [&] { return clock.load(); };
  Graph graph(settings);
  Expect(VaStereoSourceElement::BoundPairs(graph.element, 2).ok() && graph.Play(), "a bounded graph plays");
  Expect(graph.Until([&] { return graph.Arrived() == 2; }), "two pairs arrive");
  VaStereoSourceElement::Finish(graph.element, 0);
  // Three times the operation's time on a clock that stands: nothing has run out.
  Expect(graph.Quiet(3s), "the wait does not run out while the owner's clock stands");
  // A source past its last pair stands: a hold has nothing to wait for.
  Expect(VaStereoSourceElement::Hold(graph.element, true, 0), "a source that waits for its last pairs is held at once");
  Expect(VaStereoSourceElement::Hold(graph.element, false, 0), "and let go");
  clock = 7 * GST_SECOND + GST_SECOND / 2;
  Expect(graph.Quiet(500ms), "nor after half its time on that clock");
  clock = 8 * GST_SECOND;
  const std::string error = graph.Error(5s);
  Expect(
      error.find("Timed out waiting for final stereo pair (0/2)") != std::string::npos,
      "the wait runs out once the owner's clock has run its time: " + error);
  Expect(graph.Stop() < 5000, "it stops at once");
}

void TestInterruptions(const Files& files) {
  {
    // While the thread waits for room.
    Graph graph(Settings(files));
    graph.Hold();
    Expect(graph.Play() && graph.Until([&] { return graph.Arrived() == 1; }), "the first pair reaches the held sink");
    const uint64_t taken = graph.Full();
    VaStereoSourceElement::Interrupt(graph.element);
    const auto began = std::chrono::steady_clock::now();
    VaStereoSourceElement::Finish(graph.element, 5 * GST_SECOND);
    Expect(std::chrono::steady_clock::now() - began < 2s, "an interrupted source has nothing left to finish");
    graph.Release();
    // What was taken may still arrive; no end follows it, and no failure is reported.
    Expect(graph.Quiet(300ms), "an interruption is no failure and queues no end");
    Expect(VaStereoSourceElement::Pairs(graph.element) == taken && graph.Arrived() <= taken, "nothing more is taken");
    Expect(graph.Stop() < 5000, "an interrupted source stops at once");
  }
  {
    // While it waits behind its last pair.
    Graph graph(Settings(files));
    Expect(VaStereoSourceElement::BoundPairs(graph.element, 2).ok() && graph.Play(), "a bounded graph plays");
    Expect(
        graph.Until([&] { return VaStereoSourceElement::Limit(graph.element) == VaStereoPairLimit::kDelivered; }),
        "two pairs are delivered");
    VaStereoSourceElement::Interrupt(graph.element);
    Expect(graph.Quiet(300ms) && graph.Arrived() == 2, "an interrupted bounded source queues no end");
    Expect(graph.Stop() < 5000, "it stops at once");
  }
  {
    // While it waits for the first left frame to reach the mux: the left camera's input is held.
    Graph graph(Settings(files));
    GstElement* left = gst_bin_get_by_name(GST_BIN(graph.element), "camera0");
    GstPad* pad = left ? gst_element_get_static_pad(left, "src") : nullptr;
    Expect(pad, "the left camera's input");
    if (pad) {
      const gulong held = gst_pad_add_probe(
          pad,
          GstPadProbeType(GST_PAD_PROBE_TYPE_BLOCK | GST_PAD_PROBE_TYPE_BUFFER),
          +[](GstPad*, GstPadProbeInfo*, gpointer) { return GST_PAD_PROBE_OK; },
          nullptr,
          nullptr);
      Expect(graph.Play(), "the graph plays");
      std::this_thread::sleep_for(500ms);
      Expect(
          VaStereoSourceElement::Pairs(graph.element) == 0 && graph.Arrived() == 0,
          "no pair is taken before the left frame arrives");
      // The first pair is known all the same: the source has looked at it, and no picture has left it.
      const auto first = VaStereoSourceElement::FirstPair(graph.element);
      Expect(
          first && first->time == 0 && GST_VIDEO_INFO_WIDTH(&first->cameras[1]) == 256,
          "the first pair is known before any picture leaves the source");
      VaStereoSourceElement::Interrupt(graph.element);
      const auto began = std::chrono::steady_clock::now();
      VaStereoSourceElement::Finish(graph.element, 5 * GST_SECOND);
      Expect(std::chrono::steady_clock::now() - began < 2s, "the wait for the first left frame is interrupted");
      gst_pad_remove_probe(pad, held);
      Expect(graph.Quiet(300ms), "no failure and no end");
      gst_object_unref(pad);
    }
    if (left)
      gst_object_unref(left);
    Expect(graph.Stop() < 5000, "it stops at once");
  }
}

void TestFailures(const Files& files) {
  const auto fails = [&](VaStereoSourceSettings settings, GstClockTime start, const char* words) {
    Graph graph(settings);
    Expect(VaStereoSourceElement::Position(graph.element, start, {0, 0}).ok() && graph.Play(), "the graph starts");
    const std::string error = graph.Error();
    Expect(error.find(words) != std::string::npos, std::string("the element's error has \"") + words + "\": " + error);
    Expect(graph.Quiet(200ms) && graph.Arrived() == 0, "one error, and no pair");
    VaStereoSourceElement::Finish(graph.element, 5 * GST_SECOND);
    Expect(graph.Stop() < 5000, "a failed source stops at once");
  };
  auto settings = Settings(files);
  settings.cameras[1].chapters = {files.right.parent_path() / "no such chapter.mp4"};
  fails(settings, 0, "no such chapter.mp4");
  settings = Settings(files);
  settings.cameras[0].fps_n = 30;
  fails(settings, 0, "plays at 25/1 frames a second, and its source was made for 30/1");
  fails(Settings(files), (kPairs + 1) * kFrame, "exceeds the synchronized video duration");
  // A start with no pair at or after it: the recording's end itself, the middle of the time behind its
  // last pair, and a nanosecond behind that pair. The source has nothing to play and says so, in the
  // launcher's words for such a start; no pair comes, and no end. (An end queued by a source that handed
  // no pair on never left the chain: the graph then waited for it for good.)
  for (const GstClockTime start : {kPairs * kFrame, (kPairs - 1) * kFrame + kFrame / 2, (kPairs - 1) * kFrame + 1})
    fails(Settings(files), start, "The requested start has no complete stereo frame");
  {
    // The last pair itself is a start like any other: one pair, then the end.
    Graph graph(Settings(files));
    Expect(
        VaStereoSourceElement::Position(graph.element, (kPairs - 1) * kFrame, {0, 0}).ok() && graph.Play(),
        "a start at the last pair");
    Expect(graph.Ends() && graph.Arrived() == 1, "the last pair alone, then the end");
  }
}

void TestStops(const Files& files) {
  const auto live = hm_dsbase_live_surfaces();
  {
    // From PAUSED, where the sink holds the first pair and the graph fills behind it.
    Graph graph(Settings(files));
    Expect(graph.Play(GST_STATE_PAUSED), "the graph pauses");
    Expect(
        graph.Until([&] { return VaStereoSourceElement::Pairs(graph.element) > 0; }),
        "pairs are taken while it is paused");
    graph.Full();
    Expect(graph.Stop() < 5000, "a paused graph with pairs queued stops at once");
    // A stopped element does not start again: its chain's inputs were fresh once.
    Expect(
        gst_element_set_state(graph.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE,
        "a second start is refused");
    const std::string error = graph.Error(2s);
    Expect(error.find("A stereo source plays once") != std::string::npos, "and says why: " + error);
  }
  {
    // From PLAYING with the sink held.
    Graph graph(Settings(files));
    graph.Hold();
    Expect(graph.Play() && graph.Until([&] { return graph.Arrived() == 1; }), "the first pair reaches the held sink");
    graph.Full();
    Expect(graph.Stop() < 5000, "a playing graph with pairs queued stops at once");
  }
  Expect(hm_dsbase_live_surfaces() == live, "every surface of the stopped graphs is back");
}

// Whether the pairs that reached the sink are `count` pairs of the recording from its pair `start` on, each
// camera's next, at times and sequences from nought: what a source placed at `start` delivers, whatever
// its reader played before.
bool PlayedFrom(Graph& graph, unsigned start, size_t count) {
  std::lock_guard lock(graph.mutex);
  bool in_order = graph.pairs.size() == count;
  for (size_t pair = 0; pair < graph.pairs.size() && in_order; ++pair) {
    const auto& got = graph.pairs[pair];
    in_order = got.time == pair * kFrame && got.sequence == pair && got.left_source == LeftSource(start + pair) &&
        got.right_source == (start + pair) * kFrame;
  }
  if (!in_order) {
    std::cout << graph.pairs.size() << " pairs, wanted " << count << " from pair " << start << ":";
    for (const auto& got : graph.pairs)
      std::cout << " (time " << got.time << " sequence " << got.sequence << " left " << got.left_source << " right "
                << got.right_source << ")";
    std::cout << std::endl;
  }
  return in_order;
}

// The reader a source's thread left when it ended by itself, waited for: the thread ends a moment after it
// has queued the stream's end, which the bus can say first.
std::optional<VaStereoLentReader> Left(Graph& graph) {
  std::optional<VaStereoLentReader> left;
  graph.Until(
      [&] {
        left = VaStereoSourceElement::TakeReader(graph.element);
        return left.has_value();
      },
      5s);
  return left;
}

// The reader a source leaves, which the source that follows it is given (TakeReader, GiveReader).
void TestALentReader(const Files& files) {
  const auto live = hm_dsbase_live_surfaces();
  Expect(OpenChapters(files) == 0, "no chapter is open before a source is made");
  // A source that is stopped while it plays, the graph full behind a held sink, and so with pairs read
  // that never arrived.
  const auto stopped_while_it_played = [&]() -> std::optional<VaStereoLentReader> {
    Graph graph(Settings(files));
    graph.Hold();
    Expect(graph.Play() && graph.Until([&] { return graph.Arrived() == 1; }), "the first pair reaches the held sink");
    graph.Full();
    Expect(OpenChapters(files) > 0, "a source that plays has its chapters open");
    Expect(!VaStereoSourceElement::TakeReader(graph.element), "nothing is taken from a source whose thread is at work");
    Expect(graph.Stop() < 5000, "it stops at once");
    Expect(OpenChapters(files) > 0, "a source that was stopped while it played keeps its cameras open");
    auto left = VaStereoSourceElement::TakeReader(graph.element);
    Expect(left && left->reader, "and its reader is taken once it has stopped");
    Expect(
        left && left->config.chapters[0].size() == 2 && left->config.chapters[1].size() == 1 &&
            left->config.frame_offsets == std::array<double, 2>{0, 0},
        "with what it was opened from");
    Expect(!VaStereoSourceElement::TakeReader(graph.element), "a reader is taken once");
    return left;
  };
  {
    // The reader goes on: the next source places it at its own start and plays the recording from there
    // to its end, from pair nought; ended there, it leaves the reader again, for a third.
    auto lent = stopped_while_it_played();
    Expect(OpenChapters(files) > 0, "the reader outlives the element it was taken from");
    Expect(hm_dsbase_live_surfaces() == live, "and holds none of that element's surfaces");
    Graph second(Settings(files));
    Expect(VaStereoSourceElement::Position(second.element, 5 * kFrame, {0, 0}).ok(), "a start for the second source");
    Expect(!VaStereoSourceElement::UsedGivenReader(second.element), "a source that was given nothing used nothing");
    Expect(
        lent && !VaStereoSourceElement::GiveReader(second.element, std::move(*lent)),
        "a source that has not started takes the reader it is given");
    Expect(
        VaStereoSourceElement::GivenReaderConfig(second.element).has_value(), "and holds it until its thread has it");
    Expect(second.Play() && second.Ends(), "the second source plays to the recording's end");
    Expect(VaStereoSourceElement::UsedGivenReader(second.element), "from the reader it was given");
    Expect(!VaStereoSourceElement::GivenReaderConfig(second.element), "which the element holds no longer");
    Expect(PlayedFrom(second, 5, kPairs - 5), "the pairs from its own start, from time and sequence nought");
    Expect(
        VaStereoSourceElement::FirstPairTime(second.element) == 5 * kFrame, "its first pair's time is its own start");
    auto again = Left(second);
    Expect(again && again->reader, "a source that ended at the recording's end leaves its reader, taken as it stands");
    Graph third(Settings(files));
    Expect(
        again && !VaStereoSourceElement::GiveReader(third.element, std::move(*again)),
        "a third source takes the reader that stood at the recording's end");
    Expect(third.Play() && third.Ends(), "and plays to the recording's end");
    Expect(VaStereoSourceElement::UsedGivenReader(third.element), "from that reader");
    Expect(PlayedFrom(third, 0, kPairs), "every pair of the recording, from its first");
    Expect(second.warnings == 0 && third.warnings == 0, "no element posts a warning");
  }
  Expect(OpenChapters(files) == 0, "a reader that nobody takes ends with its element: no chapter is open");
  {
    // A source that is finished behind a bound ends in order too, and is asked while it still stands in
    // its pipeline.
    Graph first(Settings(files));
    Expect(VaStereoSourceElement::BoundPairs(first.element, 3).ok() && first.Play(), "a bounded graph plays");
    Expect(first.Until([&] { return first.Arrived() == 3; }), "three pairs arrive");
    Expect(
        !VaStereoSourceElement::TakeReader(first.element), "nothing is taken while its thread waits behind its bound");
    VaStereoSourceElement::Finish(first.element, 5 * GST_SECOND);
    Expect(first.Ends(), "a finish ends the stream");
    auto lent = Left(first);
    Expect(lent && lent->reader, "a source that was finished leaves its reader");
    // Before the recording's first chapter ends, where the reader stood past it.
    Graph second(Settings(files));
    Expect(VaStereoSourceElement::Position(second.element, 1 * kFrame, {0, 0}).ok(), "a start in the first chapter");
    Expect(
        lent && !VaStereoSourceElement::GiveReader(second.element, std::move(*lent)) && second.Play() && second.Ends(),
        "the second source plays from the reader of the first");
    Expect(
        VaStereoSourceElement::UsedGivenReader(second.element) && PlayedFrom(second, 1, kPairs - 1),
        "backward across the chapters' boundary, every pair from its start");
  }
  {
    // A thread that failed leaves no reader: one whose reader could not be made, one whose start lies
    // past the recording and one whose start has no pair, each once its error is said.
    const auto leaves_none = [&](VaStereoSourceSettings settings, GstClockTime start, const char* how) {
      Graph graph(settings);
      Expect(VaStereoSourceElement::Position(graph.element, start, {0, 0}).ok() && graph.Play(), "the graph starts");
      Expect(!graph.Error().empty(), std::string("a source ") + how + " says its error");
      Expect(
          !VaStereoSourceElement::TakeReader(graph.element) && OpenChapters(files) == 0,
          std::string("a source ") + how + " leaves no reader and no chapter open");
      graph.Stop();
      Expect(!VaStereoSourceElement::TakeReader(graph.element), "nor once it has stopped");
    };
    auto settings = Settings(files);
    settings.cameras[1].chapters = {files.right.parent_path() / "no such chapter.mp4"};
    leaves_none(settings, 0, "whose reader could not be made");
    leaves_none(Settings(files), (kPairs + 1) * kFrame, "placed past the recording");
    leaves_none(Settings(files), kPairs * kFrame, "placed where no pair is");
    // And one whose last pairs never left the graph, as its owner counts them.
    settings = Settings(files);
    settings.operation_timeout = GST_SECOND;
    settings.pairs_out = [] { return uint64_t{0}; };
    Graph graph(settings);
    Expect(VaStereoSourceElement::BoundPairs(graph.element, 2).ok() && graph.Play(), "a bounded graph plays");
    Expect(graph.Until([&] { return graph.Arrived() == 2; }), "two pairs arrive");
    VaStereoSourceElement::Finish(graph.element, 0);
    Expect(
        graph.Error(5s).find("Timed out waiting for final stereo pair") != std::string::npos,
        "a source whose pairs never leave says so");
    Expect(
        !VaStereoSourceElement::TakeReader(graph.element) && OpenChapters(files) == 0,
        "and leaves no reader and no chapter open");
  }
  {
    // A given reader that is not the reader the source would make is not used: the source makes its own,
    // and plays what it would have played with none given. Other frame offsets, another decoder's queue,
    // and other chapters.
    const auto makes_its_own = [&](VaStereoSourceSettings settings,
                                   std::array<double, 2> offsets,
                                   size_t pairs,
                                   GstClockTime left_first,
                                   const char* which) {
      auto lent = stopped_while_it_played();
      Graph graph(settings);
      Expect(VaStereoSourceElement::Position(graph.element, 0, offsets).ok(), "a start");
      Expect(
          lent && !VaStereoSourceElement::GiveReader(graph.element, std::move(*lent)),
          std::string("a source is given a reader of ") + which);
      Expect(graph.Play() && graph.Ends(), std::string("and plays to its end with a reader of ") + which + " given");
      Expect(
          !VaStereoSourceElement::UsedGivenReader(graph.element), std::string("a reader of ") + which + " is not used");
      Expect(
          graph.Arrived() == pairs && !graph.pairs.empty() && graph.pairs.front().left_source == left_first &&
              graph.pairs.front().sequence == 0 && graph.pairs.front().time == 0,
          std::string("the source plays its own recording, ") + std::to_string(graph.Arrived()) +
              " pairs, with a reader of " + which + " given");
    };
    makes_its_own(Settings(files), {2, 0}, kPairs - 2, LeftSource(2), "other frame offsets");
    auto settings = Settings(files);
    settings.queued_pairs = 3;
    makes_its_own(settings, {0, 0}, kPairs, 0, "another queue");
    settings = Settings(files);
    settings.cameras[0].chapters = {files.left_second};
    makes_its_own(settings, {0, 0}, kPairs - kFirstChapter, 0, "other chapters");
  }
  Expect(OpenChapters(files) == 0, "the readers that were not used are gone with the ones that were made");
  {
    // A reader one of whose chapters changed since it was made is not used either: the source asks every
    // chapter before it uses the reader and makes its own, which reads the chapter as it is now. Here
    // the chapter is the one the source starts in, which the reader would open where it is placed.
    auto lent = stopped_while_it_played();
    std::error_code failed;
    std::filesystem::last_write_time(
        files.right, std::filesystem::last_write_time(files.right, failed) + std::chrono::seconds(2), failed);
    Expect(!failed, "the right camera's chapter is given another time: " + failed.message());
    Graph graph(Settings(files));
    Expect(VaStereoSourceElement::Position(graph.element, 4 * kFrame, {0, 0}).ok(), "a start");
    Expect(
        lent && !VaStereoSourceElement::GiveReader(graph.element, std::move(*lent)),
        "a source is given a reader whose chapter changed");
    Expect(graph.Play() && graph.Ends(), "and plays to the recording's end");
    Expect(!VaStereoSourceElement::UsedGivenReader(graph.element), "with a reader of its own");
    Expect(PlayedFrom(graph, 4, kPairs - 4), "every pair from its start");
    Expect(graph.warnings == 0, "and no element posts a warning");
  }
  {
    // And here it is a chapter the source does not start in: the left camera's second, with the source
    // placed in the first. A reader holds a chapter to what it read of it only where it opens that
    // chapter, so the given reader would take its place in the first chapter and end the run at the
    // chapters' boundary, three pairs in. The source plays every pair, from a reader of its own.
    auto lent = stopped_while_it_played();
    std::error_code failed;
    std::filesystem::last_write_time(
        files.left_second,
        std::filesystem::last_write_time(files.left_second, failed) + std::chrono::seconds(2),
        failed);
    Expect(!failed, "the left camera's second chapter is given another time: " + failed.message());
    Graph graph(Settings(files));
    Expect(VaStereoSourceElement::Position(graph.element, 1 * kFrame, {0, 0}).ok(), "a start in the first chapter");
    Expect(
        lent && !VaStereoSourceElement::GiveReader(graph.element, std::move(*lent)),
        "a source is given a reader whose later chapter changed");
    Expect(graph.Play() && graph.Ends(), "and plays to the recording's end, across the chapter that changed");
    Expect(!VaStereoSourceElement::UsedGivenReader(graph.element), "with a reader of its own");
    Expect(PlayedFrom(graph, 1, kPairs - 1), "every pair from its start");
    Expect(graph.warnings == 0, "and no element posts a warning");
    // The reader it made is lent on as any other: the source after it plays from that reader.
    auto again = Left(graph);
    Graph next(Settings(files));
    Expect(
        again && again->reader && !VaStereoSourceElement::GiveReader(next.element, std::move(*again)) && next.Play() &&
            next.Ends() && VaStereoSourceElement::UsedGivenReader(next.element) && PlayedFrom(next, 0, kPairs),
        "and the reader it made, of the chapters as they are, is the next source's");
  }
  {
    // Behind the start a reader is handed back, and the source plays from its own. What was handed back
    // is the caller's to end.
    auto lent = stopped_while_it_played();
    Graph graph(Settings(files));
    graph.Hold();
    Expect(graph.Play() && graph.Until([&] { return graph.Arrived() == 1; }), "a second source plays");
    auto back = lent ? VaStereoSourceElement::GiveReader(graph.element, std::move(*lent)) : std::nullopt;
    Expect(back && back->reader, "a source that has started hands the reader back");
    Expect(!VaStereoSourceElement::UsedGivenReader(graph.element), "and used none");
    // An element that is no stereo source hands it back too, and so does nothing at all.
    auto other = back ? VaStereoSourceElement::GiveReader(graph.sink, std::move(*back)) : std::nullopt;
    Expect(other && other->reader, "an element that is no stereo source hands the reader back");
    auto none = other ? VaStereoSourceElement::GiveReader(nullptr, std::move(*other)) : std::nullopt;
    Expect(none && none->reader, "and so does no element");
    Expect(!VaStereoSourceElement::TakeReader(graph.sink), "nothing is taken from an element that is no stereo source");
    none.reset();
    graph.Release();
    Expect(graph.Ends() && graph.Arrived() == kPairs, "the source that started plays every pair from its own reader");
  }
  {
    // A reader given to a source that never starts ends with that source; a second reader given in the
    // place of the first ends the first at once.
    auto first = stopped_while_it_played();
    auto second = stopped_while_it_played();
    {
      Graph graph(Settings(files));
      Expect(
          first && !VaStereoSourceElement::GiveReader(graph.element, std::move(*first)) && second &&
              !VaStereoSourceElement::GiveReader(graph.element, std::move(*second)),
          "a source that has not started takes a reader, and another in its place");
      Expect(OpenChapters(files) > 0, "the reader it has is open");
      Expect(!VaStereoSourceElement::TakeReader(graph.element), "a reader that was given is not one that was left");
    }
    Expect(OpenChapters(files) == 0, "a source that never started ends what it was given: no chapter is open");
  }
  Expect(hm_dsbase_live_surfaces() == live, "every surface of these graphs is back");
  Expect(OpenChapters(files) == 0, "and no chapter is left open");
}

// A reader that was made ahead of its source and stands at a place (unit 24c): opened as a source's thread
// opens its own (OpenVaStereoReader), on the device's node and from the source's own settings
// (VaStereoRenderNode, VaStereoReaderConfig), and placed. A source whose start is that place takes the
// reader where it stands and places none, and its pairs are the pairs of a source that made its own, value
// for value. A reader that stands elsewhere, or nowhere, is placed by the source. One that is not the
// source's own reader, or one of whose chapters changed, ends before the source makes its own. And the
// reader a source leaves has no place: the source behind it places it.
void TestAReaderMadeAhead(const Files& files) {
  const auto live = hm_dsbase_live_surfaces();
  Expect(OpenChapters(files) == 0, "no chapter is open before a reader is made ahead");
  {
    // A device HIP does not have names no node, in a source's own words. Asked here, where the GPU's runtime
    // is at work already: the element's test without a device asks that runtime nothing.
    const auto none = hm::program::VaStereoRenderNode(4096);
    Expect(
        !none.ok() && std::string(none.status().message()).rfind("Cannot select AMD GPU: ", 0) == 0,
        "a device that is not there has no node: " + none.status().ToString());
  }
  // The reader of a source of `settings` with `offsets`, made on this thread and put at the pair `place`,
  // or left unplaced.
  const auto made_ahead = [&](const VaStereoSourceSettings& settings,
                              std::array<double, 2> offsets,
                              std::optional<unsigned> place) -> std::optional<VaStereoLentReader> {
    const auto node = hm::program::VaStereoRenderNode(settings.gpu_id);
    Expect(node.ok(), "the device's render node: " + node.status().ToString());
    if (!node.ok())
      return std::nullopt;
    auto opened = hm::program::OpenVaStereoReader(
        hm::program::VaStereoReaderConfig(settings, *node, offsets), [] { return false; });
    Expect(opened.ok(), "the cameras are opened ahead of a source: " + opened.status().ToString());
    if (!opened.ok())
      return std::nullopt;
    Expect(!opened->placed, "a reader that was opened stands nowhere");
    if (place) {
      const auto placed = opened->reader->Seek(*place * kFrame);
      Expect(placed.ok(), "and is placed: " + placed.ToString());
      if (placed.ok())
        opened->placed = *place * kFrame;
    }
    return std::move(*opened);
  };
  // What a source of `settings` delivers from the pair `start` with nothing given: the control.
  const auto alone = [&](const VaStereoSourceSettings& settings, std::array<double, 2> offsets, unsigned start) {
    Graph graph(settings);
    Expect(VaStereoSourceElement::Position(graph.element, start * kFrame, offsets).ok(), "the control's start");
    Expect(graph.Play() && graph.Ends(), "a source that makes its own reader plays to the recording's end");
    std::lock_guard lock(graph.mutex);
    return graph.pairs;
  };
  const auto same = [](const std::vector<Pair>& a, const std::vector<Pair>& b) {
    bool equal = a.size() == b.size() && !a.empty();
    for (size_t pair = 0; pair < a.size() && equal; ++pair)
      equal = a[pair].time == b[pair].time && a[pair].sequence == b[pair].sequence &&
          a[pair].left_source == b[pair].left_source && a[pair].right_source == b[pair].right_source &&
          a[pair].left_width == b[pair].left_width && a[pair].right_width == b[pair].right_width &&
          a[pair].left_format == b[pair].left_format;
    return equal;
  };
  // The time from a source's start to its first pair at the sink, in milliseconds: said, not held.
  const auto first_pair_ms = [](Graph& graph) {
    const auto began = std::chrono::steady_clock::now();
    const bool played = graph.Play() && graph.Until([&] { return graph.Arrived() >= 1; });
    return played
        ? std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count()
        : -1;
  };
  for (const unsigned start : {0u, 5u}) {
    // At the source's own start: taken where it stands.
    const std::string at = " from pair " + std::to_string(start);
    const auto control = alone(Settings(files), {0, 0}, start);
    auto ahead = made_ahead(Settings(files), {0, 0}, start);
    Expect(OpenChapters(files) > 0, "a reader that stands at a place has its chapters open" + at);
    Graph graph(Settings(files));
    // A start of nought is not told: the source begins at the recording's beginning by itself.
    if (start)
      Expect(VaStereoSourceElement::Position(graph.element, start * kFrame, {0, 0}).ok(), "the source's start" + at);
    Expect(
        ahead && !VaStereoSourceElement::GiveReader(graph.element, std::move(*ahead)),
        "the source takes the reader that was made ahead" + at);
    Expect(
        VaStereoSourceElement::GivenReaderPlace(graph.element) == std::optional<GstClockTime>(start * kFrame),
        "and says where it stands" + at);
    const long first = first_pair_ms(graph);
    Expect(first >= 0 && graph.Ends(), "and plays to the recording's end" + at);
    Expect(
        VaStereoSourceElement::UsedGivenReader(graph.element) &&
            VaStereoSourceElement::UsedGivenReaderWhereItStood(graph.element),
        "from the reader it was given, where that stood: it placed none" + at);
    Expect(PlayedFrom(graph, start, kPairs - start), "every pair from its start, from time and sequence nought" + at);
    Expect(
        VaStereoSourceElement::FirstPairTime(graph.element) == start * kFrame, "its first pair's time is its start" + at);
    {
      std::lock_guard lock(graph.mutex);
      Expect(same(graph.pairs, control), "its pairs are the pairs of a source that made its own reader" + at);
    }
    Expect(graph.warnings == 0, "and no element posts a warning" + at);
    std::cout << "a source given a reader at its start: the first pair " << first << " ms behind its start" << at
              << std::endl;
    // The reader it leaves has no place: the source behind it places it, as every lent reader is placed.
    auto left = Left(graph);
    Expect(left && left->reader && !left->placed, "the reader a source leaves stands nowhere" + at);
    Graph next(Settings(files));
    Expect(VaStereoSourceElement::Position(next.element, 2 * kFrame, {0, 0}).ok(), "a start for the source behind it");
    Expect(
        left && !VaStereoSourceElement::GiveReader(next.element, std::move(*left)) && next.Play() && next.Ends(),
        "the source behind it plays from that reader" + at);
    Expect(
        VaStereoSourceElement::UsedGivenReader(next.element) &&
            !VaStereoSourceElement::UsedGivenReaderWhereItStood(next.element) && PlayedFrom(next, 2, kPairs - 2),
        "which it placed itself" + at);
  }
  {
    // The control's own first pair, for the line above: a source that makes and places its own reader.
    Graph graph(Settings(files));
    Expect(VaStereoSourceElement::Position(graph.element, 5 * kFrame, {0, 0}).ok(), "a start");
    const long first = first_pair_ms(graph);
    Expect(first >= 0 && graph.Ends(), "a source that makes its own plays");
    std::cout << "a source that makes its own reader: the first pair " << first << " ms behind its start from pair 5"
              << std::endl;
  }
  {
    // With the cameras' offsets: the reader is the source's own where its offsets are the source's.
    const std::array<double, 2> offsets{2, 0};
    const auto control = alone(Settings(files), offsets, 1);
    auto ahead = made_ahead(Settings(files), offsets, 1);
    Graph graph(Settings(files));
    Expect(VaStereoSourceElement::Position(graph.element, 1 * kFrame, offsets).ok(), "a start with an offset");
    Expect(
        ahead && !VaStereoSourceElement::GiveReader(graph.element, std::move(*ahead)) && graph.Play() && graph.Ends(),
        "a source with offsets plays from a reader made ahead with them");
    std::lock_guard lock(graph.mutex);
    Expect(
        VaStereoSourceElement::UsedGivenReaderWhereItStood(graph.element) && same(graph.pairs, control),
        "where it stood, and its pairs are a source's that made its own");
  }
  {
    // A reader that stands elsewhere is placed by the source; one that stands nowhere too.
    for (const std::optional<unsigned> stands : {std::optional<unsigned>(2), std::optional<unsigned>()}) {
      const std::string how = stands ? "at another place" : "nowhere";
      auto ahead = made_ahead(Settings(files), {0, 0}, stands);
      Graph graph(Settings(files));
      Expect(VaStereoSourceElement::Position(graph.element, 7 * kFrame, {0, 0}).ok(), "a start");
      Expect(
          ahead && !VaStereoSourceElement::GiveReader(graph.element, std::move(*ahead)) && graph.Play() && graph.Ends(),
          "a source plays from a reader that stands " + how);
      Expect(
          VaStereoSourceElement::UsedGivenReader(graph.element) &&
              !VaStereoSourceElement::UsedGivenReaderWhereItStood(graph.element),
          "which it placed itself: a reader that stands " + how);
      Expect(PlayedFrom(graph, 7, kPairs - 7), "every pair from the source's own start, with a reader that stood " + how);
    }
  }
  {
    // A reader that stands at the source's start and is not the source's own reader ends before the source
    // makes its own: other offsets, another queue. So does one whose chapter changed since it was made.
    const auto makes_its_own = [&](VaStereoSourceSettings of_reader,
                                   std::array<double, 2> reader_offsets,
                                   const std::function<void()>& between,
                                   const char* which) {
      auto ahead = made_ahead(of_reader, reader_offsets, 4);
      between();
      Graph graph(Settings(files));
      Expect(VaStereoSourceElement::Position(graph.element, 4 * kFrame, {0, 0}).ok(), "a start");
      Expect(
          ahead && !VaStereoSourceElement::GiveReader(graph.element, std::move(*ahead)) && graph.Play() && graph.Ends(),
          std::string("a source plays with a reader of ") + which + " given at its start");
      Expect(
          !VaStereoSourceElement::UsedGivenReader(graph.element) &&
              !VaStereoSourceElement::UsedGivenReaderWhereItStood(graph.element),
          std::string("a reader of ") + which + " is not used, though it stands at the source's start");
      Expect(PlayedFrom(graph, 4, kPairs - 4), std::string("the source plays its own pairs, with a reader of ") + which);
      Expect(graph.warnings == 0, "and no element posts a warning");
    };
    makes_its_own(Settings(files), {2, 0}, [] {}, "other offsets");
    auto settings = Settings(files);
    settings.queued_pairs = 3;
    makes_its_own(settings, {0, 0}, [] {}, "another queue");
    makes_its_own(
        Settings(files),
        {0, 0},
        [&] {
          std::error_code failed;
          std::filesystem::last_write_time(
              files.left_second,
              std::filesystem::last_write_time(files.left_second, failed) + std::chrono::seconds(2),
              failed);
          Expect(!failed, "the left camera's second chapter is given another time: " + failed.message());
        },
        "a chapter that changed since");
  }
  {
    // A reader that stands where no pair is: the source finds no pair at its first look and fails as a
    // source that placed its own there fails. And one that could not be placed past the recording stands
    // nowhere: the source places it, and fails as it fails with none.
    auto at_the_end = made_ahead(Settings(files), {0, 0}, kPairs);
    Graph graph(Settings(files));
    Expect(VaStereoSourceElement::Position(graph.element, kPairs * kFrame, {0, 0}).ok(), "a start where no pair is");
    Expect(
        at_the_end && !VaStereoSourceElement::GiveReader(graph.element, std::move(*at_the_end)) && graph.Play(),
        "a source is given a reader that stands where no pair is");
    Expect(
        graph.Error().find("The requested start has no complete stereo frame") != std::string::npos,
        "and says what a source says that has nothing to play");
    graph.Stop();
    auto nowhere = made_ahead(Settings(files), {0, 0}, std::nullopt);
    Expect(
        nowhere && !nowhere->reader->Seek((kPairs + 1) * kFrame).ok() && !nowhere->placed,
        "a reader that is put past the recording is refused, and stands nowhere");
    Graph past(Settings(files));
    Expect(VaStereoSourceElement::Position(past.element, (kPairs + 1) * kFrame, {0, 0}).ok(), "a start past the recording");
    Expect(
        nowhere && !VaStereoSourceElement::GiveReader(past.element, std::move(*nowhere)) && past.Play(),
        "a source is given that reader");
    Expect(!past.Error().empty(), "and says its own error for a start past the recording");
    past.Stop();
  }
  {
    // A reader whose cameras play at another rate than the source was made for, given where it stands: the
    // source asks the rates although it places nothing, and fails in its own words.
    auto settings = Settings(files);
    auto ahead = made_ahead(settings, {0, 0}, 3);
    settings.cameras[0].fps_n = 30;
    Expect(
        ahead && !hm::program::VaStereoRatesAre(*ahead->reader, settings).ok() &&
            hm::program::VaStereoRatesAre(*ahead->reader, Settings(files)).ok(),
        "a reader's cameras are held to the rates a source names");
    Graph graph(settings);
    Expect(VaStereoSourceElement::Position(graph.element, 3 * kFrame, {0, 0}).ok(), "a start");
    Expect(
        ahead && !VaStereoSourceElement::GiveReader(graph.element, std::move(*ahead)) && graph.Play(),
        "a source made for another rate is given the reader at its start");
    Expect(
        graph.Error().find("Camera 0 plays at 25/1 frames a second, and its source was made for 30/1") !=
            std::string::npos,
        "and says the rate's error, as with none given");
    Expect(!VaStereoSourceElement::UsedGivenReader(graph.element), "it used no reader");
    graph.Stop();
  }
  {
    // What a source was given comes back to whoever gave it, where the source has not taken it
    // (TakeGivenReader). Before the source starts: whole, where it stood, its giver's word unsaid; the
    // source then makes its own, and the reader that came back is the next source's, which takes it where
    // it stands and says that giving's word, once, on its own thread.
    struct Said {
      std::mutex mutex;
      int times = 0;
      std::thread::id on;
    } said;
    const auto word = [&said] {
      std::lock_guard lock(said.mutex);
      ++said.times;
      said.on = std::this_thread::get_id();
    };
    const auto times = [&said] {
      std::lock_guard lock(said.mutex);
      return said.times;
    };
    auto ahead = made_ahead(Settings(files), {0, 0}, 5);
    Graph graph(Settings(files));
    Expect(VaStereoSourceElement::Position(graph.element, 5 * kFrame, {0, 0}).ok(), "a start");
    Expect(
        ahead && !VaStereoSourceElement::GiveReader(graph.element, std::move(*ahead), word),
        "a source is given a reader with its giver's word");
    auto back = VaStereoSourceElement::TakeGivenReader(graph.element);
    Expect(
        back && back->reader && back->placed == std::optional<GstClockTime>(5 * kFrame) && times() == 0,
        "taken back before the source starts, the reader is whole and stands where it stood, its word unsaid");
    Expect(OpenChapters(files) > 0, "with its chapters open still");
    Expect(
        !VaStereoSourceElement::GivenReaderConfig(graph.element) && !VaStereoSourceElement::TakeGivenReader(graph.element),
        "the source holds none from then on, and a second taking finds none");
    Expect(graph.Play() && graph.Ends(), "the source plays all the same");
    Expect(
        !VaStereoSourceElement::UsedGivenReader(graph.element) && times() == 0 && PlayedFrom(graph, 5, kPairs - 5),
        "from a reader of its own: the one that was taken back is not used, and no word is said");
    Expect(!VaStereoSourceElement::TakeGivenReader(graph.element), "nothing comes back from a source that has played");
    Graph next(Settings(files));
    Expect(VaStereoSourceElement::Position(next.element, 5 * kFrame, {0, 0}).ok(), "the next source's start");
    Expect(
        back && !VaStereoSourceElement::GiveReader(next.element, std::move(*back), word) && next.Play() && next.Ends(),
        "the reader that came back is given to the next source, which plays");
    Expect(
        VaStereoSourceElement::UsedGivenReaderWhereItStood(next.element) && PlayedFrom(next, 5, kPairs - 5),
        "from that reader, where it stood");
    {
      std::lock_guard lock(said.mutex);
      Expect(
          said.times == 1 && said.on != std::thread::id() && said.on != std::this_thread::get_id(),
          "and its thread said the giver's word once, where it took the reader");
    }
    Expect(!VaStereoSourceElement::TakeGivenReader(next.element), "a reader the thread took does not come back");
  }
  {
    // One owner beside a source's start: the source is started by one thread while another takes back, at a
    // distance behind the start's call that grows from none. Whichever comes first has the reader and the
    // other finds none: the word is the thread's taking, so the taking back and the word are one between
    // them; the source plays every pair, from the given reader where its thread took it and from one of its
    // own where it was taken back; and what was taken back is whole and ends here.
    int to_the_giver = 0, to_the_thread = 0;
    for (const int behind_us : {0, 250, 500, 1000, 2000, 3000, 5000, 8000, 12000, 20000, 35000, 60000}) {
      const std::string at = ", the taking back " + std::to_string(behind_us) + " us behind the start's call";
      std::atomic<int> said{0};
      auto ahead = made_ahead(Settings(files), {0, 0}, 4);
      Graph graph(Settings(files));
      Expect(VaStereoSourceElement::Position(graph.element, 4 * kFrame, {0, 0}).ok(), "a start" + at);
      Expect(
          ahead && !VaStereoSourceElement::GiveReader(graph.element, std::move(*ahead), [&said] { ++said; }),
          "a source is given a reader" + at);
      std::atomic<bool> go{false};
      bool played = false;
      std::thread starter([&] {
        while (!go.load())
          std::this_thread::yield();
        played = graph.Play();
      });
      go.store(true);
      if (behind_us)
        std::this_thread::sleep_for(std::chrono::microseconds(behind_us));
      auto back = VaStereoSourceElement::TakeGivenReader(graph.element);
      starter.join();
      Expect(played && graph.Ends(), "the source plays to the recording's end" + at);
      const bool used = VaStereoSourceElement::UsedGivenReader(graph.element);
      Expect(
          (back ? 1 : 0) + said.load() == 1,
          std::string("one of the two has the reader: the taking back ") + (back ? "has it" : "found none") +
              " and the thread's word was said " + std::to_string(said.load()) + " times" + at);
      Expect(
          back ? (back->reader && back->placed == std::optional<GstClockTime>(4 * kFrame) && !used)
               : (used && VaStereoSourceElement::UsedGivenReaderWhereItStood(graph.element)),
          std::string(back ? "what came back is whole, and the source plays from a reader of its own"
                           : "the source plays from the reader it was given, where it stood") +
              at);
      Expect(PlayedFrom(graph, 4, kPairs - 4), "every pair from its start" + at);
      Expect(!VaStereoSourceElement::TakeGivenReader(graph.element), "and nothing comes back afterwards" + at);
      back ? ++to_the_giver : ++to_the_thread;
    }
    std::cout << "a taking back beside a source's start: the reader came back " << to_the_giver
              << " times, and was the source's thread's " << to_the_thread << " times" << std::endl;
  }
  Expect(hm_dsbase_live_surfaces() == live, "every surface of these graphs is back");
  Expect(OpenChapters(files) == 0, "and no chapter is left open");
}

int Run(const Files& files) {
  for (const auto format : {GST_VIDEO_FORMAT_P010_10LE, GST_VIDEO_FORMAT_NV12})
    TestPlaysToTheEnd(files, format);
  TestOffsets(files);
  TestBound(files);
  TestEndsBehindThePairsTaken(files, /*by_event=*/false);
  TestEndsBehindThePairsTaken(files, /*by_event=*/true);
  TestKeepsItsEndForThePairsOut(files);
  TestHeld(files);
  TestFinishedBeforeItsFirstPair(files);
  TestTheOwnersClock(files);
  TestInterruptions(files);
  TestFailures(files);
  TestStops(files);
  TestALentReader(files);
  TestAReaderMadeAhead(files);
  return failures ? 1 : 0;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  g_log_set_handler(
      "GStreamer",
      GLogLevelFlags(G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL),
      [](const gchar* domain, GLogLevelFlags level, const gchar* message, gpointer) {
        ++gstreamer_complaints;
        g_log_default_handler(domain, level, message, nullptr);
      },
      nullptr);
  if (argc != 2) {
    std::cout << "usage: " << argv[0] << " <the converter's plugin>" << std::endl;
    return 2;
  }
  GError* error = nullptr;
  GstPlugin* plugin = gst_plugin_load_file(argv[1], &error);
  if (!plugin) {
    std::cout << "FAILED: the converter's plugin does not load: " << (error ? error->message : "no reason given")
              << std::endl;
    return 1;
  }
  int result = 1;
  try {
    hm::media::test::Directory directory;
    const Files files{directory.path / "left 1.mp4", directory.path / "left 2.mp4", directory.path / "right.mp4"};
    hm::gpu::test::WriteMain10Camera(files.left_first, 384, 192, 25, kFirstChapter, 96);
    hm::gpu::test::WriteMain10Camera(files.left_second, 384, 192, 25, kPairs - kFirstChapter, 80);
    hm::gpu::test::WriteMain10Camera(files.right, 256, 128, 50, 2 * kPairs, 120);
    result = hm::gpu::va_import_testing::UnderEachMode([&] { return Run(files); });
  } catch (const std::exception& problem) {
    std::cout << "FAILED: " << problem.what() << std::endl;
  }
  gst_object_unref(plugin);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return result;
}
