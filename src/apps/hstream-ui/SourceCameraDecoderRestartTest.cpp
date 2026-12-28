#include "src/apps/hstream-ui/SourceCameraDecoderRestart.h"

#include <chrono>
#include <future>
#include <iostream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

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
// A recording may have no audio track; the renderer is then the graph's only sink.
enum class Audio { kNone, kBranch };

// One change of the decoder's state, and whether the renderer's pad was flushing then.
struct Step {
  GstState from, to;
  bool renderer_flushing;
};

// The camera graph with stand-ins on the CPU: a fakesrc for the demuxer, which
// seeks as one does (flush-start, flush-stop and a restart of its task in the
// thread that brought the seek), a queue, an identity for the decoder and a
// fakesink for the renderer. It is built, prerolled and sought once, as the
// player seeks, so that the positioning seek's stream stands in the renderer.
struct Graph {
  GstElement* graph = gst_pipeline_new("source-camera-preview");
  GstElement* demuxer = gst_element_factory_make("fakesrc", "demuxer");
  GstElement* queue = gst_element_factory_make("queue", "video_input");
  GstElement* decoder = gst_element_factory_make("identity", "decoder");
  GstElement* renderer = gst_element_factory_make("fakesink", "renderer");
  GstPad* rendered{nullptr};
  std::mutex mutex;
  std::vector<Step> steps;

  Graph(Standing what, Audio audio) {
    Check(graph && demuxer && queue && decoder && renderer, "GStreamer's core elements are missing");
    gst_bin_add_many(GST_BIN(graph), demuxer, queue, decoder, renderer, nullptr);
    g_object_set(renderer, "sync", TRUE, "async", TRUE, "enable-last-sample", TRUE, nullptr);
    bool linked = gst_element_link_many(queue, decoder, renderer, nullptr);
    if (audio == Audio::kBranch) {
      // Added last, so the graph asks it first, as it asks the player's audio
      // bin. Like that one it never owns preroll.
      auto* tee = gst_element_factory_make("tee", nullptr);
      auto* audio_queue = gst_element_factory_make("queue", "camera_audio_input");
      auto* audio_sink = gst_element_factory_make("fakesink", "audio");
      Check(tee && audio_queue && audio_sink, "GStreamer's core elements are missing");
      g_object_set(audio_sink, "sync", TRUE, "async", FALSE, nullptr);
      gst_bin_add_many(GST_BIN(graph), tee, audio_queue, audio_sink, nullptr);
      linked = linked && gst_element_link_many(demuxer, tee, queue, nullptr) &&
          gst_element_link_many(tee, audio_queue, audio_sink, nullptr);
    } else {
      linked = linked && gst_element_link(demuxer, queue);
    }
    Check(linked, "Could not link the stand-in camera graph");
    if (what == Standing::kEndOfStream) {
      // As the player's probe on its parser: no picture reaches the decoder,
      // events do. The demuxer ends its stream after three buffers, and at
      // once after every seek.
      g_object_set(demuxer, "num-buffers", 3, nullptr);
      auto* pad = gst_element_get_static_pad(decoder, "sink");
      gst_pad_add_probe(
          pad,
          GST_PAD_PROBE_TYPE_BUFFER,
          +[](GstPad*, GstPadProbeInfo*, gpointer) { return GST_PAD_PROBE_DROP; },
          nullptr,
          nullptr);
      gst_object_unref(pad);
    }
    rendered = gst_element_get_static_pad(renderer, "sink");
    auto* bus = gst_element_get_bus(graph);
    gst_bus_set_sync_handler(bus, Watch, this, nullptr);
    gst_object_unref(bus);
    Check(
        gst_element_set_state(graph, GST_STATE_PAUSED) == GST_STATE_CHANGE_ASYNC,
        "The stand-in renderer did not ask for a preroll");
    Check(Settled(), "The stand-in camera graph did not preroll");
    Check(Seek(), "The stand-in camera graph refused the positioning seek");
    // The renderer commits PAUSED from the thread that brought the frame or
    // the end of stream, and that thread then waits in it with every pad
    // locked back to the queue.
    Check(Settled(), "Nothing of the positioning seek reached the paused renderer");
    const std::lock_guard<std::mutex> lock(mutex);
    steps.clear();
  }
  ~Graph() {
    gst_element_set_state(graph, GST_STATE_NULL);
    gst_object_unref(rendered);
    gst_object_unref(graph);
  }
  // The decoder's state changes reach the graph's bus in the thread that makes them.
  static GstBusSyncReply Watch(GstBus*, GstMessage* message, gpointer data) {
    auto* self = static_cast<Graph*>(data);
    if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_STATE_CHANGED &&
        GST_MESSAGE_SRC(message) == GST_OBJECT(self->decoder)) {
      GstState from = GST_STATE_NULL, to = GST_STATE_NULL;
      gst_message_parse_state_changed(message, &from, &to, nullptr);
      const std::lock_guard<std::mutex> lock(self->mutex);
      self->steps.push_back({from, to, bool(GST_PAD_IS_FLUSHING(self->rendered))});
    }
    return GST_BUS_PASS;
  }
  // The player's seek: a flushing seek sent to the graph, which gives it to
  // each of its sinks to push upstream from its own sink pad.
  bool Seek() {
    return gst_element_send_event(
        graph,
        gst_event_new_seek(1.0, GST_FORMAT_BYTES, GST_SEEK_FLAG_FLUSH, GST_SEEK_TYPE_SET, 0, GST_SEEK_TYPE_NONE, -1));
  }
  bool Settled() {
    return gst_element_get_state(graph, nullptr, nullptr, 10 * GST_SECOND) == GST_STATE_CHANGE_SUCCESS;
  }
  bool DecoderIs(GstState wanted) {
    GstState state = GST_STATE_NULL;
    return gst_element_get_state(decoder, &state, nullptr, 0) == GST_STATE_CHANGE_SUCCESS && state == wanted;
  }
  // Whether the decoder made this change of state, with the renderer's pad flushing or not.
  bool Stepped(GstState from, GstState to, bool renderer_flushing) {
    const std::lock_guard<std::mutex> lock(mutex);
    for (const auto& step : steps)
      if (step.from == from && step.to == to && step.renderer_flushing == renderer_flushing)
        return true;
    return false;
  }
  bool Untouched() {
    const std::lock_guard<std::mutex> lock(mutex);
    return steps.empty();
  }
  void ReleaseRenderer() {
    gst_pad_send_event(rendered, gst_event_new_flush_start());
  }
};

// The hazard itself, so that the restart below is not checked on a graph that
// never held the decoder: alone, the decoder cannot leave PAUSED.
void DecoderAloneIsHeld(Standing what) {
  Graph graph(what, Audio::kNone);
  auto left = std::async(std::launch::async, [&] { return gst_element_set_state(graph.decoder, GST_STATE_NULL); });
  const bool held = left.wait_for(500ms) == std::future_status::timeout;
  graph.ReleaseRenderer();
  Check(left.wait_for(10s) == std::future_status::ready, "A flushed renderer still held the decoder");
  Check(held, "The decoder left PAUSED by itself: the stand-in graph no longer holds it as the camera's does");
}

// The restart on a thread of its own, so that one that waits fails a check
// instead of holding the test. Empty when it had not returned after ten
// seconds; the renderer is flushed then, to let it end.
std::optional<bool> Restart(Graph& graph, GstElement* renderer) {
  auto restarted =
      std::async(std::launch::async, [&] { return hm::ui::RestartSourceCameraDecoder(graph.decoder, renderer); });
  if (restarted.wait_for(10s) == std::future_status::ready)
    return restarted.get();
  graph.ReleaseRenderer();
  restarted.wait();
  return std::nullopt;
}

// The player's order: the positioning seek (made when the graph was built),
// the restart, the same seek again.
void RestartLeavesAndTheNextSeekIsTaken(Standing what, Audio audio) {
  Graph graph(what, audio);
  const auto restarted = Restart(graph, graph.renderer);
  Check(restarted.has_value(), "The decoder restart waited for what stood in the paused renderer");
  Check(*restarted, "The decoder restart failed");
  Check(
      graph.Stepped(GST_STATE_PAUSED, GST_STATE_READY, true),
      "The renderer was not flushing while the decoder left PAUSED");
  Check(graph.Stepped(GST_STATE_READY, GST_STATE_NULL, true), "The decoder was not taken to NULL");
  Check(graph.DecoderIs(GST_STATE_PAUSED), "The restarted decoder did not return to its graph's state");
  // A flushing sink pad pushes no seek upstream. Where the renderer is the
  // graph's only sink, nothing else would carry this one to the demuxer.
  Check(graph.Seek(), "The graph refused the seek that follows the restart");
  Check(graph.Settled(), "Nothing of the seek that follows the restart reached the renderer");
  if (what == Standing::kFrame) {
    GstSample* sample = nullptr;
    g_object_get(graph.renderer, "last-sample", &sample, nullptr);
    const bool shown = sample && gst_sample_get_buffer(sample);
    if (sample)
      gst_sample_unref(sample);
    Check(shown, "The renderer does not hold a frame of the seek that follows the restart");
  }
}

void RendererThatCannotBeFlushedKeepsTheDecoder() {
  Graph graph(Standing::kEndOfStream, Audio::kNone);
  // A graph has no sink pad of its own to send the flush to.
  const auto restarted = Restart(graph, graph.graph);
  Check(restarted.has_value(), "The decoder restart waited behind a renderer it could not flush");
  Check(!*restarted, "A renderer without a sink pad was taken as flushed");
  Check(
      graph.DecoderIs(GST_STATE_PAUSED) && graph.Untouched(),
      "The decoder was restarted behind a renderer that was not flushed");
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    for (const auto what : {Standing::kEndOfStream, Standing::kFrame}) {
      DecoderAloneIsHeld(what);
      for (const auto audio : {Audio::kNone, Audio::kBranch})
        RestartLeavesAndTheNextSeekIsTaken(what, audio);
    }
    RendererThatCannotBeFlushedKeepsTheDecoder();
    std::cout << "A decoder restarts behind a paused renderer that holds an end of stream or a frame, "
                 "and the graph takes the next seek\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
