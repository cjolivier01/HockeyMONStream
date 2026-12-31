// The watch at a stitcher whose output can be turned while its graph plays (TurnedOutput.h), against a
// stand-in stitcher: an element with the stitcher's two pads and its epoch's property, which hands its
// batches on or drops them, and frames that name their output as the stitcher's do. What an epoch makes
// pending and which frame ends it; from which epoch the batches that will not come are counted; the
// tracker's two events ahead of the first frame behind dropped batches; a flush; the run's record; a turn
// under a replay; and a watch that ends. No stitcher and no GPU.
// docs/gpu-backend-one-application-plan.md, unit 30c.
#include <gst-nvevent.h>
#include <gst/gst.h>
#include <gstnvdsmeta.h>

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/LiveOutputEpoch.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"
#include "src/apps/hstream-cli/amd_sides/TurnedOutput.h"

namespace {
using hm::application::amd::turned::Output;
using hm::application::amd::turned::TurnedOutput;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
    // A sweep of single edits asks one thing of a run: whether anything fails.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checks << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

// ---- The stand-in stitcher: two pads and the epoch's property ----

struct Stand {
  GstElement element;
  GstPad* sink;
  GstPad* src;
  gchar* epoch;
  // It keeps the epoch it has, as the stitcher does with a value it refuses.
  gboolean refuses;
  // It takes a batch and hands none on.
  gboolean drops;
};
struct StandClass {
  GstElementClass element_class;
};
G_DEFINE_TYPE(Stand, stand, GST_TYPE_ELEMENT)

GstStaticPadTemplate sink_template = GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
GstStaticPadTemplate src_template = GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);

GstFlowReturn stand_chain(GstPad*, GstObject* parent, GstBuffer* buffer) {
  Stand* stand = reinterpret_cast<Stand*>(parent);
  if (stand->drops) {
    gst_buffer_unref(buffer);
    return GST_FLOW_OK;
  }
  return gst_pad_push(stand->src, buffer);
}
void stand_set(GObject* object, guint, const GValue* value, GParamSpec*) {
  Stand* stand = reinterpret_cast<Stand*>(object);
  if (stand->refuses)
    return;
  g_free(stand->epoch);
  stand->epoch = g_value_dup_string(value);
}
void stand_get(GObject* object, guint, GValue* value, GParamSpec*) {
  g_value_set_string(value, reinterpret_cast<Stand*>(object)->epoch);
}
void stand_finalize(GObject* object) {
  g_free(reinterpret_cast<Stand*>(object)->epoch);
  G_OBJECT_CLASS(stand_parent_class)->finalize(object);
}
void stand_class_init(StandClass* klass) {
  G_OBJECT_CLASS(klass)->set_property = stand_set;
  G_OBJECT_CLASS(klass)->get_property = stand_get;
  G_OBJECT_CLASS(klass)->finalize = stand_finalize;
  g_object_class_install_property(
      G_OBJECT_CLASS(klass),
      1,
      g_param_spec_string(
          "stitched-output-epoch",
          "stitched-output-epoch",
          "the stitcher's epoch",
          nullptr,
          static_cast<GParamFlags>(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
}
void stand_init(Stand* stand) {
  stand->sink = gst_pad_new_from_static_template(&sink_template, "sink");
  gst_pad_set_chain_function(stand->sink, stand_chain);
  gst_element_add_pad(GST_ELEMENT(stand), stand->sink);
  stand->src = gst_pad_new_from_static_template(&src_template, "src");
  gst_element_add_pad(GST_ELEMENT(stand), stand->src);
}

// An element with both pads whose property of the epoch's name is a number.
struct Numbered {
  GstElement element;
  guint epoch;
};
struct NumberedClass {
  GstElementClass element_class;
};
G_DEFINE_TYPE(Numbered, numbered, GST_TYPE_ELEMENT)
void numbered_set(GObject* object, guint, const GValue* value, GParamSpec*) {
  reinterpret_cast<Numbered*>(object)->epoch = g_value_get_uint(value);
}
void numbered_get(GObject* object, guint, GValue* value, GParamSpec*) {
  g_value_set_uint(value, reinterpret_cast<Numbered*>(object)->epoch);
}
void numbered_class_init(NumberedClass* klass) {
  G_OBJECT_CLASS(klass)->set_property = numbered_set;
  G_OBJECT_CLASS(klass)->get_property = numbered_get;
  g_object_class_install_property(
      G_OBJECT_CLASS(klass),
      1,
      g_param_spec_uint(
          "stitched-output-epoch",
          "stitched-output-epoch",
          "a number",
          0,
          G_MAXUINT,
          0,
          static_cast<GParamFlags>(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
}
void numbered_init(Numbered* numbered) {
  gst_element_add_pad(GST_ELEMENT(numbered), gst_pad_new_from_static_template(&sink_template, "sink"));
  gst_element_add_pad(GST_ELEMENT(numbered), gst_pad_new_from_static_template(&src_template, "src"));
}

// ---- The outputs and the epochs of the test ----

std::string OutputOf(double rotation) {
  const auto name = hm::stitching::stitched_output_generation_id("the test's alignment\n", rotation, 1920, 1080);
  return name.ok() ? *name : std::string();
}

std::string Epoch(double degrees, const std::string& authorization, const std::string& corners = {}) {
  return hm::stitching::serialize_live_output_epoch({degrees, authorization, corners});
}

// A buffer with a batch of `frames` frames, the first of which names `output`; with no output, none does.
GstBuffer* Frame(const Output* output, guint frames = 1) {
  GstBuffer* buffer = gst_buffer_new();
  NvDsBatchMeta* batch = nvds_create_batch_meta(frames);
  batch->max_frames_in_batch = frames;
  for (guint index = 0; index < frames; ++index) {
    NvDsFrameMeta* frame = nvds_acquire_frame_meta_from_pool(batch);
    frame->base_meta.batch_meta = batch;
    nvds_add_frame_meta_to_batch(batch, frame);
    if (output && index == 0)
      g_assert_true(
          hm::stitching::add_stitched_output_generation_meta(frame, output->generation, output->authorization));
  }
  NvDsMeta* meta =
      gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
  g_assert_nonnull(meta);
  meta->meta_type = NVDS_BATCH_GST_META;
  return buffer;
}

// A stand-in stitcher between a pad that feeds it and one that takes what leaves it, with what left in its
// order: frames, the tracker's two events, a flush's two and the stream's end.
struct Graph {
  Stand* stand = reinterpret_cast<Stand*>(gst_object_ref_sink(g_object_new(stand_get_type(), nullptr)));
  GstPad* feeder = gst_pad_new("src", GST_PAD_SRC);
  GstPad* receiver = gst_pad_new("sink", GST_PAD_SINK);
  GstBus* bus = gst_bus_new();
  std::vector<std::string> left;
  // The batches the stitcher will not hand on, as the count at its pads would say.
  std::atomic<uint64_t> lost{0};
  // The outputs the watch said the run is on.
  std::vector<Output> played;

  Graph() {
    gst_pad_set_element_private(receiver, this);
    gst_pad_set_chain_function(receiver, [](GstPad* pad, GstObject*, GstBuffer* buffer) {
      static_cast<Graph*>(gst_pad_get_element_private(pad))->left.push_back("frame");
      gst_buffer_unref(buffer);
      return GST_FLOW_OK;
    });
    gst_pad_set_event_function(receiver, [](GstPad* pad, GstObject*, GstEvent* event) -> gboolean {
      auto* graph = static_cast<Graph*>(gst_pad_get_element_private(pad));
      const auto type = static_cast<guint>(GST_EVENT_TYPE(event));
      if (type == static_cast<guint>(GST_NVEVENT_PAD_DELETED))
        graph->left.push_back("deleted");
      else if (type == static_cast<guint>(GST_NVEVENT_PAD_ADDED))
        graph->left.push_back("added");
      else if (type == GST_EVENT_FLUSH_START)
        graph->left.push_back("flush-start");
      else if (type == GST_EVENT_FLUSH_STOP)
        graph->left.push_back("flush-stop");
      else if (type == GST_EVENT_EOS)
        graph->left.push_back("end");
      gst_event_unref(event);
      return TRUE;
    });
    gst_element_set_bus(GST_ELEMENT(stand), bus);
    g_assert_true(gst_pad_set_active(receiver, TRUE) && gst_pad_set_active(feeder, TRUE));
    g_assert_cmpint(gst_pad_link(feeder, stand->sink), ==, GST_PAD_LINK_OK);
    g_assert_cmpint(gst_pad_link(stand->src, receiver), ==, GST_PAD_LINK_OK);
    g_assert_cmpint(gst_element_set_state(GST_ELEMENT(stand), GST_STATE_PLAYING), ==, GST_STATE_CHANGE_SUCCESS);
    Begin();
  }
  Graph(const Graph&) = delete;
  Graph& operator=(const Graph&) = delete;
  ~Graph() {
    gst_element_set_state(GST_ELEMENT(stand), GST_STATE_NULL);
    for (GstPad* pad : {feeder, receiver}) {
      gst_pad_set_active(pad, FALSE);
      gst_object_unref(pad);
    }
    gst_element_set_bus(GST_ELEMENT(stand), nullptr);
    gst_object_unref(bus);
    gst_object_unref(stand);
  }

  // The events a stream begins with.
  void Begin() {
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    GstCaps* caps = gst_caps_new_empty_simple("video/x-raw");
    gst_pad_push_event(feeder, gst_event_new_stream_start("turned-output-test"));
    gst_pad_push_event(feeder, gst_event_new_caps(caps));
    gst_pad_push_event(feeder, gst_event_new_segment(&segment));
    gst_caps_unref(caps);
  }

  TurnedOutput::Parts Parts() {
    TurnedOutput::Parts parts;
    parts.not_handed_on = [this] { return lost.load(); };
    parts.played = [this](const Output& output) { played.push_back(output); };
    return parts;
  }
  std::unique_ptr<TurnedOutput> Watch() {
    return TurnedOutput::Watch(GST_ELEMENT(stand), Parts());
  }

  void Give(const std::string& epoch) {
    g_object_set(stand, "stitched-output-epoch", epoch.c_str(), nullptr);
  }
  // A frame of `output` leaves the stitcher. Returns what left since the call before, joined.
  std::string Push(const Output& output) {
    left.clear();
    g_assert_cmpint(gst_pad_push(feeder, Frame(&output)), ==, GST_FLOW_OK);
    return Left();
  }
  // The stitcher takes a batch and hands none on: one more it will not hand on.
  void Drop(const Output& output, uint64_t batches = 1) {
    stand->drops = TRUE;
    for (uint64_t batch = 0; batch < batches; ++batch)
      g_assert_cmpint(gst_pad_push(feeder, Frame(&output)), ==, GST_FLOW_OK);
    stand->drops = FALSE;
    lost += batches;
  }
  // A flush, as a seek sends one, with `gave_up` batches the stitcher gives up in it; and the events a new
  // run of pairs begins with.
  void Flush(uint64_t gave_up) {
    gst_pad_push_event(feeder, gst_event_new_flush_start());
    lost += gave_up;
    gst_pad_push_event(feeder, gst_event_new_flush_stop(TRUE));
    Begin();
  }
  std::string Left() const {
    std::string joined;
    for (const std::string& one : left)
      joined += (joined.empty() ? "" : " ") + one;
    return joined;
  }
};

const Output kLaunch{OutputOf(2), ""};

// ---- What is watched ----

void TestWhatIsWatched() {
  Expect(!TurnedOutput::Watch(nullptr, {}), "no element is not watched");
  GstElement* filter = GST_ELEMENT(gst_object_ref_sink(gst_element_factory_make("capsfilter", nullptr)));
  Expect(!TurnedOutput::Watch(filter, {}), "an element without the epoch's property is not watched");
  gst_object_unref(filter);
  GstElement* numbered = GST_ELEMENT(gst_object_ref_sink(g_object_new(numbered_get_type(), nullptr)));
  Expect(!TurnedOutput::Watch(numbered, {}), "an element whose property of that name is no text is not watched");
  gst_object_unref(numbered);
  Stand* padless = reinterpret_cast<Stand*>(gst_object_ref_sink(g_object_new(stand_get_type(), nullptr)));
  gst_element_remove_pad(GST_ELEMENT(padless), padless->src);
  Expect(!TurnedOutput::Watch(GST_ELEMENT(padless), {}), "an element without its pad `src` is not watched");
  gst_object_unref(padless);
  padless = reinterpret_cast<Stand*>(gst_object_ref_sink(g_object_new(stand_get_type(), nullptr)));
  gst_element_remove_pad(GST_ELEMENT(padless), padless->sink);
  Expect(!TurnedOutput::Watch(GST_ELEMENT(padless), {}), "an element without its pad `sink` is not watched");
  gst_object_unref(padless);

  // A run that is never turned: nothing is pending, no batch counts, and the tracker's stream is left alone.
  Graph graph;
  auto watch = graph.Watch();
  Expect(watch != nullptr, "the stand-in stitcher is watched");
  if (!watch)
    return;
  Expect(
      !watch->Pending() && watch->Played() == Output{} && watch->NotComing() == 0 && watch->Dropped() == 0 &&
          watch->DroppedRecord().empty(),
      "before anything flows nothing is pending and nothing is counted");
  Expect(
      graph.Push(kLaunch) == "frame" && watch->Played() == kLaunch && !watch->Pending(),
      "a frame of the launch's output is the output the run is on");
  Expect(graph.played == std::vector<Output>{kLaunch}, "and the run's first frame says so");
  graph.Push(kLaunch);
  Expect(graph.played.size() == 1, "a frame of the same output says nothing again");
  // A batch that is lost in a run nobody turned is the source's to end the run for: it is not counted here,
  // and the tracker's stream is not started again for it.
  graph.Drop(kLaunch, 2);
  Expect(watch->NotComing() == 0 && watch->Dropped() == 0, "a batch lost in a run that was not turned is not counted");
  Expect(graph.Push(kLaunch) == "frame", "and no stream is started again behind it");
  // A frame that names no output, and a batch of two frames, are no frame of an output.
  graph.left.clear();
  g_assert_cmpint(gst_pad_push(graph.feeder, Frame(nullptr)), ==, GST_FLOW_OK);
  g_assert_cmpint(gst_pad_push(graph.feeder, Frame(&kLaunch, 2)), ==, GST_FLOW_OK);
  Expect(
      graph.Left() == "frame frame" && watch->Played() == kLaunch && graph.played.size() == 1,
      "a buffer that names no output, or holds two frames, changes nothing");
}

// ---- A turn ----

void TestATurn() {
  Graph graph;
  auto watch = graph.Watch();
  graph.Push(kLaunch);
  const Output turned{OutputOf(5), "a1"};

  // The angle the output has, sent without an authorization: pending for the one frame that names it.
  graph.Give(Epoch(2, ""));
  Expect(!watch->Pending(), "the launch's own angle without an authorization is the output the run is on");
  // An epoch of another angle under an authorization: pending from the set to the frame that names it.
  graph.Give(Epoch(5, "a1", "0,0,0,0,0,0,0,0"));
  Expect(watch->Pending(), "an epoch of another angle is pending when it is given");
  Expect(
      graph.Push(kLaunch) == "frame" && watch->Pending(), "a frame of the output the run is leaving keeps it pending");
  // The same angle under another authorization is not the epoch's frame, and neither is another angle
  // under the epoch's authorization.
  graph.Push(Output{OutputOf(5), "another"});
  Expect(watch->Pending(), "a frame of that angle under another authorization keeps it pending");
  graph.Push(Output{OutputOf(6), "a1"});
  Expect(watch->Pending(), "a frame of another angle under that authorization keeps it pending");
  graph.played.clear();
  Expect(
      graph.Push(turned) == "frame" && !watch->Pending() && watch->Played() == turned,
      "the frame that names the epoch ends the turn");
  Expect(graph.played == std::vector<Output>{turned}, "and says the output the run is on");
  Expect(
      watch->NotComing() == 0 && watch->Dropped() == 0 && watch->DroppedRecord().empty(),
      "a turn that dropped nothing counts nothing");

  // The same epoch given again, with corners chosen on the turned output: no other output, nothing pending.
  graph.Give(Epoch(5, "a1", "1,2,3,4,5,6,7,8"));
  Expect(!watch->Pending(), "the epoch the stitcher has, given again with other corners, is not pending");
  // The turned output's angle sent again without an authorization: its frames name it so.
  graph.Give(Epoch(5, ""));
  Expect(watch->Pending(), "the same angle without its authorization is pending until a frame names it");
  graph.Push(Output{OutputOf(5), ""});
  Expect(!watch->Pending(), "and a frame of that angle without an authorization ends it");

  // A value that does not read is no epoch, and neither is one the stitcher refuses.
  graph.Give("not an epoch");
  Expect(!watch->Pending(), "a value that does not read is no epoch");
  graph.stand->refuses = TRUE;
  graph.Give(Epoch(9, "a9"));
  graph.stand->refuses = FALSE;
  Expect(!watch->Pending(), "an epoch the stitcher did not take is none");

  // A superseded epoch: the newer one is the one a frame has to name.
  graph.Give(Epoch(7, "b1"));
  graph.Give(Epoch(8, "b2"));
  graph.Push(Output{OutputOf(7), "b1"});
  Expect(watch->Pending(), "a frame of a superseded epoch keeps the newer one pending");
  graph.Push(Output{OutputOf(8), "b2"});
  Expect(!watch->Pending(), "and a frame of the newer one ends it");
}

// ---- The batches that will not come ----

void TestTheCount() {
  Graph graph;
  auto watch = graph.Watch();
  graph.Push(kLaunch);
  // Lost before any authorized epoch: not counted then, and not counted once one is given.
  graph.Drop(kLaunch, 1);
  graph.Give(Epoch(2, ""));
  graph.Drop(kLaunch, 1);
  Expect(watch->NotComing() == 0, "an epoch without an authorization counts no batch");
  graph.Give(Epoch(5, "a1"));
  Expect(watch->NotComing() == 0 && watch->Dropped() == 0, "what was lost before an authorized epoch stays uncounted");
  Expect(graph.Push(kLaunch) == "frame", "and starts no stream again");
  // Dropped under the turn: counted, and the tracker's stream is started again ahead of the next frame,
  // in the stream's own order.
  graph.Drop(kLaunch, 3);
  Expect(watch->NotComing() == 3 && watch->Dropped() == 3, "the batches the stitcher drops under a turn are counted");
  Expect(
      watch->DroppedRecord() == "HSTREAM_AMD_ROTATION status=dropped pairs=3", "and said: " + watch->DroppedRecord());
  const Output turned{OutputOf(5), "a1"};
  Expect(
      graph.Push(turned) == "deleted added frame",
      "the tracker's stream is ended and started again ahead of the first frame behind them: " + graph.Left());
  Expect(graph.Push(turned) == "frame", "and not again for the frame behind it");
  // A later turn counts on.
  graph.Give(Epoch(7, "a2"));
  graph.Drop(turned, 2);
  Expect(watch->NotComing() == 5 && watch->Dropped() == 5, "a later turn's batches are counted with the first one's");
  Expect(
      graph.Push(Output{OutputOf(7), "a2"}) == "deleted added frame", "with the tracker's two events: " + graph.Left());

  // A flush, as a seek's: the batches the stitcher gives up in it are not a turn's. The source's count
  // begins again, the run's dropped pairs stay, and the seek starts the tracker's stream again itself.
  graph.Drop(Output{OutputOf(7), "a2"}, 1);
  graph.left.clear();
  graph.Flush(4);
  Expect(graph.Left() == "flush-start flush-stop", "a flush passes the stitcher: " + graph.Left());
  Expect(watch->NotComing() == 0, "after a flush the source's count begins again");
  Expect(
      watch->Dropped() == 6 && watch->DroppedRecord() == "HSTREAM_AMD_ROTATION status=dropped pairs=6",
      "and the run's dropped pairs are the ones before it: " + watch->DroppedRecord());
  Expect(graph.Push(Output{OutputOf(7), "a2"}) == "frame", "no stream is started again for a flush's batches");
  graph.Drop(Output{OutputOf(7), "a2"}, 2);
  Expect(watch->NotComing() == 2 && watch->Dropped() == 8, "and a drop behind the flush counts in both");
  Expect(graph.Push(Output{OutputOf(7), "a2"}) == "deleted added frame", "with its two events: " + graph.Left());

  // The stream's end: the batches still inside will not come, and count.
  graph.left.clear();
  graph.lost += 3;
  gst_pad_push_event(graph.feeder, gst_event_new_eos());
  Expect(
      graph.Left() == "end" && watch->NotComing() == 5 && watch->Dropped() == 11,
      "the batches the stream's end leaves inside are counted");
}

void TestAFlushInATurn() {
  // While a flush is under way the count stands where the flush began: what the stitcher gives up before
  // the flush's end is asked about is not added for a moment either.
  Graph graph;
  auto watch = graph.Watch();
  graph.Push(kLaunch);
  graph.Give(Epoch(5, "a1"));
  graph.Drop(kLaunch, 2);
  gst_pad_push_event(graph.feeder, gst_event_new_flush_start());
  graph.lost += 4;
  Expect(watch->NotComing() == 2 && watch->Dropped() == 2, "during a flush the count stands where the flush began");
  // A second start changes nothing.
  gst_pad_push_event(graph.feeder, gst_event_new_flush_start());
  graph.lost += 1;
  Expect(watch->NotComing() == 2, "a second start of a flush is not a second flush");
  gst_pad_push_event(graph.feeder, gst_event_new_flush_stop(TRUE));
  graph.Begin();
  Expect(watch->NotComing() == 0 && watch->Dropped() == 2, "and its end begins the source's count again");
  // A flush in a run that was not turned counts nothing.
  Graph plain;
  auto unturned = plain.Watch();
  plain.Push(kLaunch);
  plain.Flush(3);
  Expect(
      unturned->NotComing() == 0 && unturned->Dropped() == 0 && unturned->DroppedRecord().empty(),
      "a flush in a run that was not turned counts nothing");
}

// ---- A turn in a run that replays ----

void TestAReplay() {
  Graph graph;
  TurnedOutput::Parts parts = graph.Parts();
  parts.replays_at = 2;
  auto watch = TurnedOutput::Watch(GST_ELEMENT(graph.stand), std::move(parts));
  graph.Push(kLaunch);
  // The recording's own angle, sent again, is no turn.
  graph.Give(Epoch(2, ""));
  GstMessage* none = gst_bus_timed_pop_filtered(graph.bus, 200 * GST_MSECOND, GST_MESSAGE_ERROR);
  Expect(none == nullptr, "the recording's own angle ends nothing");
  if (none)
    gst_message_unref(none);
  // Another angle ends the run by name, as the stitcher's error.
  graph.Give(Epoch(5, "a1"));
  GstMessage* message = gst_bus_timed_pop_filtered(graph.bus, 10 * GST_SECOND, GST_MESSAGE_ERROR);
  Expect(message != nullptr, "a turn in a run that replays is the stitcher's error");
  if (message) {
    GError* error = nullptr;
    gst_message_parse_error(message, &error, nullptr);
    Expect(
        GST_MESSAGE_SRC(message) == GST_OBJECT(graph.stand) && error &&
            g_error_matches(error, GST_STREAM_ERROR, GST_STREAM_ERROR_FAILED) &&
            std::string(error->message) == TurnedOutput::kTurnedUnderAReplay,
        std::string("in the launcher's words: ") + (error ? error->message : "no error"));
    g_clear_error(&error);
    gst_message_unref(message);
  }
  Expect(
      std::string(TurnedOutput::kTurnedUnderAReplay) ==
          "The stitched output is not turned while a recording is replayed: its detections are of the output it was "
          "recorded from",
      "the words are the launcher's");
  // A run that replays nothing is never ended for a turn.
  Graph plain;
  auto unreplayed = plain.Watch();
  plain.Give(Epoch(5, "a1"));
  GstMessage* quiet = gst_bus_timed_pop_filtered(plain.bus, 200 * GST_MSECOND, GST_MESSAGE_ERROR);
  Expect(quiet == nullptr, "a run that replays nothing takes a turn");
  if (quiet)
    gst_message_unref(quiet);
}

// ---- The watch's life ----

void TestTheWatchsLife() {
  // An epoch the stitcher has when the watch begins is the one a frame has to name.
  {
    Graph graph;
    graph.Give(Epoch(5, "a1"));
    auto watch = graph.Watch();
    Expect(watch->Pending(), "an epoch given before the watch began is pending");
    graph.Drop(kLaunch, 2);
    Expect(watch->NotComing() == 2, "and counts from the watch's beginning");
    graph.Push(Output{OutputOf(5), "a1"});
    Expect(!watch->Pending(), "until its frame leaves");
  }
  // A watch that ends takes its probes and its notification with it.
  {
    Graph graph;
    auto watch = graph.Watch();
    graph.Push(kLaunch);
    watch.reset();
    graph.played.clear();
    graph.Give(Epoch(5, "a1"));
    graph.lost += 2;
    Expect(
        graph.Push(Output{OutputOf(5), "a1"}) == "frame" && graph.played.empty(),
        "a watch that has ended says nothing and starts no stream again");
    // The element outlives its watch, and a second watch begins anew.
    auto second = graph.Watch();
    Expect(
        second && second->Pending() && second->NotComing() == 0,
        "a second watch begins with the epoch the stitcher has");
  }
  // An element that goes while it is watched: the watch keeps it until the watch ends.
  {
    Stand* stand = reinterpret_cast<Stand*>(gst_object_ref_sink(g_object_new(stand_get_type(), nullptr)));
    auto watch = TurnedOutput::Watch(GST_ELEMENT(stand), {});
    gst_object_unref(stand);
    Expect(watch && !watch->Pending() && watch->NotComing() == 0, "the watch keeps its element");
    watch.reset();
  }
  // No count handed in: nothing is ever counted, and a turn is still followed.
  {
    Graph graph;
    auto watch = TurnedOutput::Watch(GST_ELEMENT(graph.stand), {});
    graph.Give(Epoch(5, "a1"));
    graph.lost += 3;
    Expect(watch->Pending() && watch->NotComing() == 0 && watch->DroppedRecord().empty(), "a watch without a count");
    Expect(graph.Push(Output{OutputOf(5), "a1"}) == "frame" && !watch->Pending(), "follows a turn all the same");
  }
}

// An epoch is given on one thread while frames leave on another.
void TestTwoThreads() {
  Graph graph;
  auto watch = graph.Watch();
  std::atomic<bool> go{true};
  std::thread desk([&] {
    for (int turn = 0; turn < 300; ++turn) {
      graph.Give(Epoch(turn % 2 ? 5 : 7, turn % 2 ? "a1" : "a2"));
      (void)watch->Pending();
      (void)watch->NotComing();
    }
    go = false;
  });
  uint64_t frames = 0;
  while (go) {
    g_assert_cmpint(gst_pad_push(graph.feeder, Frame(&kLaunch)), ==, GST_FLOW_OK);
    ++frames;
    (void)watch->Dropped();
  }
  desk.join();
  // The last epoch given is of 5 degrees under a1.
  Expect(watch->Pending(), "after the last epoch a turn is pending");
  graph.Push(Output{OutputOf(5), "a1"});
  Expect(!watch->Pending() && watch->Dropped() == 0 && frames > 0, "and its frame ends it");
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  Expect(!OutputOf(2).empty() && OutputOf(2) != OutputOf(5), "the test's outputs have names");
  TestWhatIsWatched();
  TestATurn();
  TestTheCount();
  TestAFlushInATurn();
  TestAReplay();
  TestTheWatchsLife();
  TestTwoThreads();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
