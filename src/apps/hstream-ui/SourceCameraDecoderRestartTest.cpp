#include "src/apps/hstream-ui/SourceCameraDecoderRestart.h"

#include <chrono>
#include <future>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

namespace {
using namespace std::chrono_literals;

void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}

// What stands in the paused renderer when the decoder is restarted. The camera
// player met the first: its probe had stopped every picture of a seek, and the
// chapter's end of stream arrived alone.
enum class Standing { kEndOfStream, kFrame };

// The camera graph's video branch with stand-ins on the CPU: the queue's thread
// carries what the demuxer sends through the decoder into a renderer that
// prerolls. The test is the demuxer.
struct Branch {
  GstElement* graph = gst_pipeline_new("source-camera-preview");
  GstElement* queue = gst_element_factory_make("queue", nullptr);
  GstElement* decoder = gst_element_factory_make("identity", "decoder");
  GstElement* renderer = gst_element_factory_make("fakesink", "renderer");
  GstPad* input{nullptr};
  GstPad* rendered{nullptr};

  explicit Branch(Standing what) {
    Check(graph && queue && decoder && renderer, "GStreamer's core elements are missing");
    gst_bin_add_many(GST_BIN(graph), queue, decoder, renderer, nullptr);
    Check(gst_element_link_many(queue, decoder, renderer, nullptr), "Could not link the stand-in camera branch");
    g_object_set(renderer, "sync", TRUE, "async", TRUE, "enable-last-sample", TRUE, nullptr);
    input = gst_element_get_static_pad(queue, "sink");
    rendered = gst_element_get_static_pad(renderer, "sink");
    Check(
        gst_element_set_state(graph, GST_STATE_PAUSED) == GST_STATE_CHANGE_ASYNC,
        "The stand-in renderer did not ask for a preroll");
    auto* caps = gst_caps_new_empty_simple("video/x-h265");
    const bool started = gst_pad_send_event(input, gst_event_new_stream_start("camera")) &&
        gst_pad_send_event(input, gst_event_new_caps(caps));
    gst_caps_unref(caps);
    Check(started, "The stand-in camera branch refused its stream");
    Segment();
    if (what == Standing::kFrame)
      Frame(0);
    else
      Check(gst_pad_send_event(input, gst_event_new_eos()), "The stand-in camera branch refused its end of stream");
    // The renderer commits PAUSED from the thread that brought the frame or
    // the end of stream, and that thread then waits in it with every pad
    // locked back to the queue.
    Check(Settled(), "Nothing reached the paused renderer");
  }
  ~Branch() {
    gst_element_set_state(graph, GST_STATE_NULL);
    gst_object_unref(rendered);
    gst_object_unref(input);
    gst_object_unref(graph);
  }
  void Segment() {
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    Check(gst_pad_send_event(input, gst_event_new_segment(&segment)), "The stand-in camera branch refused a segment");
  }
  void Frame(GstClockTime time) {
    auto* buffer = gst_buffer_new_allocate(nullptr, 16, nullptr);
    GST_BUFFER_PTS(buffer) = time;
    GST_BUFFER_DURATION(buffer) = GST_SECOND / 6;
    Check(gst_pad_chain(input, buffer) == GST_FLOW_OK, "The stand-in camera branch refused a frame");
  }
  bool Settled() {
    return gst_element_get_state(graph, nullptr, nullptr, 10 * GST_SECOND) == GST_STATE_CHANGE_SUCCESS;
  }
  void ReleaseRenderer() {
    gst_pad_send_event(rendered, gst_event_new_flush_start());
  }
};

// The hazard itself, so that the restart below is not checked on a graph that
// never held the decoder: alone, the decoder cannot leave PAUSED.
void DecoderAloneIsHeld(Standing what) {
  Branch branch(what);
  auto left = std::async(std::launch::async, [&] { return gst_element_set_state(branch.decoder, GST_STATE_NULL); });
  const bool held = left.wait_for(500ms) == std::future_status::timeout;
  branch.ReleaseRenderer();
  Check(left.wait_for(10s) == std::future_status::ready, "A flushed renderer still held the decoder");
  Check(held, "The decoder left PAUSED by itself: the stand-in branch no longer holds it as the camera's does");
}

// The restart on a thread of its own, so that one that waits fails a check
// instead of holding the test. Empty when it had not returned after ten
// seconds; the renderer is flushed then, to let it end.
std::optional<bool> Restart(Branch& branch, GstElement* renderer) {
  auto restarted =
      std::async(std::launch::async, [&] { return hm::ui::RestartSourceCameraDecoder(branch.decoder, renderer); });
  if (restarted.wait_for(10s) == std::future_status::ready)
    return restarted.get();
  branch.ReleaseRenderer();
  restarted.wait();
  return std::nullopt;
}

void RestartLeavesAndTheNextSeekReopensTheRenderer(Standing what) {
  Branch branch(what);
  const auto restarted = Restart(branch, branch.renderer);
  Check(restarted.has_value(), "The decoder restart waited for what stood in the paused renderer");
  Check(*restarted, "The decoder restart failed");
  GstState state = GST_STATE_NULL;
  Check(
      gst_element_get_state(branch.decoder, &state, nullptr, 0) == GST_STATE_CHANGE_SUCCESS &&
          state == GST_STATE_PAUSED,
      "The restarted decoder did not return to its graph's state");
  Check(GST_PAD_IS_FLUSHING(branch.rendered), "The renderer takes data again before the next seek");
  // The player's next flushing seek, as the demuxer sends it down the branch.
  gst_pad_send_event(branch.input, gst_event_new_flush_start());
  gst_pad_send_event(branch.input, gst_event_new_flush_stop(TRUE));
  Check(!GST_PAD_IS_FLUSHING(branch.rendered), "The next seek's flush-stop did not reopen the renderer");
  branch.Segment();
  branch.Frame(GST_SECOND);
  Check(branch.Settled(), "No frame prerolled after the seek that follows the restart");
  GstSample* sample = nullptr;
  g_object_get(branch.renderer, "last-sample", &sample, nullptr);
  auto* buffer = sample ? gst_sample_get_buffer(sample) : nullptr;
  const bool shown = buffer && GST_BUFFER_PTS(buffer) == GST_SECOND;
  if (sample)
    gst_sample_unref(sample);
  Check(shown, "The renderer does not hold the frame of the seek that follows the restart");
}

void RendererThatCannotBeFlushedKeepsTheDecoder() {
  Branch branch(Standing::kEndOfStream);
  // A graph has no sink pad of its own to send the flush to.
  const auto restarted = Restart(branch, branch.graph);
  Check(restarted.has_value(), "The decoder restart waited behind a renderer it could not flush");
  Check(!*restarted, "A renderer without a sink pad was taken as flushed");
  GstState state = GST_STATE_NULL;
  Check(
      gst_element_get_state(branch.decoder, &state, nullptr, 0) == GST_STATE_CHANGE_SUCCESS &&
          state == GST_STATE_PAUSED,
      "The decoder was restarted behind a renderer that was not flushed");
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    for (const auto what : {Standing::kEndOfStream, Standing::kFrame}) {
      DecoderAloneIsHeld(what);
      RestartLeavesAndTheNextSeekReopensTheRenderer(what);
    }
    RendererThatCannotBeFlushedKeepsTheDecoder();
    std::cout << "A decoder restarts behind a paused renderer that holds an end of stream or a frame\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
