// The count of the batches a stitcher took and does not hand on (CalibrationPairs.h), at the two pads of
// a stand-in for the stitcher: an element that keeps what it is given and hands on, drops or outruns its
// batches as each case tells it. No stitcher, no picture and no device.
// docs/gpu-backend-one-application-plan.md, unit 30a.
#include <gst/gst.h>

#include <atomic>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/CalibrationPairs.h"

namespace {
using hm::application::amd::calibration::StitcherPairs;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
    // A sweep of single edits asks one thing of a run: whether anything fails. With this variable set the
    // test ends at its first failure, and does not wait out what would fail after it.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checks << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

// The stand-in: one pad `sink`, one pad `src`. It keeps each batch it is given, oldest first, until the
// case hands it on or drops it; events pass through as an element's default passes them.
struct StandIn {
  GstElement element;
  GstPad* sink;
  GstPad* source;
  std::deque<GstBuffer*>* inside;
  GMutex lock;
};
struct StandInClass {
  GstElementClass element_class;
};
G_DEFINE_TYPE(StandIn, stand_in, GST_TYPE_ELEMENT)

GstStaticPadTemplate sink_template = GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
GstStaticPadTemplate source_template = GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);

GstFlowReturn Keep(GstPad*, GstObject* parent, GstBuffer* buffer) {
  auto* self = reinterpret_cast<StandIn*>(parent);
  g_mutex_lock(&self->lock);
  self->inside->push_back(buffer);
  g_mutex_unlock(&self->lock);
  return GST_FLOW_OK;
}

GstFlowReturn KeepList(GstPad* pad, GstObject* parent, GstBufferList* list) {
  for (guint index = 0; index < gst_buffer_list_length(list); ++index)
    Keep(pad, parent, gst_buffer_ref(gst_buffer_list_get(list, index)));
  gst_buffer_list_unref(list);
  return GST_FLOW_OK;
}

void stand_in_finalize(GObject* object) {
  auto* self = reinterpret_cast<StandIn*>(object);
  for (GstBuffer* buffer : *self->inside)
    gst_buffer_unref(buffer);
  delete self->inside;
  g_mutex_clear(&self->lock);
  G_OBJECT_CLASS(stand_in_parent_class)->finalize(object);
}

void stand_in_class_init(StandInClass* klass) {
  G_OBJECT_CLASS(klass)->finalize = stand_in_finalize;
  gst_element_class_add_static_pad_template(GST_ELEMENT_CLASS(klass), &sink_template);
  gst_element_class_add_static_pad_template(GST_ELEMENT_CLASS(klass), &source_template);
}

void stand_in_init(StandIn* self) {
  self->inside = new std::deque<GstBuffer*>();
  g_mutex_init(&self->lock);
  self->sink = gst_pad_new_from_static_template(&sink_template, "sink");
  gst_pad_set_chain_function(self->sink, Keep);
  gst_pad_set_chain_list_function(self->sink, KeepList);
  gst_element_add_pad(GST_ELEMENT(self), self->sink);
  self->source = gst_pad_new_from_static_template(&source_template, "src");
  gst_element_add_pad(GST_ELEMENT(self), self->source);
}

// A stand-in between a pad that gives it batches and a pad that takes what it hands on.
struct Graph {
  StandIn* stitcher;
  GstPad* feeder;
  GstPad* collector;
  std::atomic<int> collected{0};

  Graph() {
    stitcher = reinterpret_cast<StandIn*>(g_object_ref_sink(g_object_new(stand_in_get_type(), nullptr)));
    feeder = GST_PAD(gst_object_ref_sink(gst_pad_new("feeder", GST_PAD_SRC)));
    collector = GST_PAD(gst_object_ref_sink(gst_pad_new("collector", GST_PAD_SINK)));
    gst_pad_set_element_private(collector, this);
    gst_pad_set_chain_function(
        collector, +[](GstPad* pad, GstObject*, GstBuffer* buffer) {
          static_cast<Graph*>(gst_pad_get_element_private(pad))->collected++;
          gst_buffer_unref(buffer);
          return GST_FLOW_OK;
        });
    gst_pad_set_chain_list_function(
        collector, +[](GstPad* pad, GstObject*, GstBufferList* list) {
          static_cast<Graph*>(gst_pad_get_element_private(pad))->collected +=
              static_cast<int>(gst_buffer_list_length(list));
          gst_buffer_list_unref(list);
          return GST_FLOW_OK;
        });
    gst_pad_set_event_function(
        collector, +[](GstPad*, GstObject*, GstEvent* event) -> gboolean {
          gst_event_unref(event);
          return TRUE;
        });
    gst_pad_set_active(collector, TRUE);
    gst_pad_set_active(feeder, TRUE);
    gst_element_set_state(GST_ELEMENT(stitcher), GST_STATE_PLAYING);
    gst_pad_link(feeder, stitcher->sink);
    gst_pad_link(stitcher->source, collector);
    Begin();
  }

  ~Graph() {
    gst_pad_set_active(feeder, FALSE);
    if (stitcher) {
      gst_element_set_state(GST_ELEMENT(stitcher), GST_STATE_NULL);
      gst_object_unref(stitcher);
    }
    gst_pad_set_active(collector, FALSE);
    gst_object_unref(feeder);
    gst_object_unref(collector);
  }

  // What a stream begins with, and begins with again after a flush.
  void Begin() {
    gst_pad_push_event(feeder, gst_event_new_stream_start("calibration-pairs-test"));
    GstCaps* caps = gst_caps_new_empty_simple("video/x-raw");
    gst_pad_push_event(feeder, gst_event_new_caps(caps));
    gst_caps_unref(caps);
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    gst_pad_push_event(feeder, gst_event_new_segment(&segment));
  }

  static GstBuffer* Batch(GstClockTime time) {
    GstBuffer* buffer = gst_buffer_new();
    GST_BUFFER_PTS(buffer) = time;
    return buffer;
  }

  // The stitcher is given a batch of this time.
  void Give(GstClockTime time) {
    gst_pad_push(feeder, Batch(time));
  }

  // It hands on its oldest batch.
  void HandOn() {
    g_mutex_lock(&stitcher->lock);
    GstBuffer* buffer = stitcher->inside->front();
    stitcher->inside->pop_front();
    g_mutex_unlock(&stitcher->lock);
    gst_pad_push(stitcher->source, buffer);
  }

  // It drops its oldest batch, as a stitcher drops a batch it took for its calibration.
  void Drop() {
    g_mutex_lock(&stitcher->lock);
    GstBuffer* buffer = stitcher->inside->front();
    stitcher->inside->pop_front();
    g_mutex_unlock(&stitcher->lock);
    gst_buffer_unref(buffer);
  }

  // It hands on a picture of its own.
  void Insert(GstClockTime time) {
    gst_pad_push(stitcher->source, Batch(time));
  }
};

// The four counts as one text, and whether they add up.
std::string Counts(const StitcherPairs& pairs) {
  return std::to_string(pairs.Taken()) + " taken, " + std::to_string(pairs.HandedOn()) + " handed on, " +
      std::to_string(pairs.NotHandedOn()) + " not handed on, " + std::to_string(pairs.Inside()) + " inside";
}

void ExpectCounts(
    const StitcherPairs& pairs,
    uint64_t taken,
    uint64_t handed,
    uint64_t lost,
    uint64_t inside,
    const std::string& what) {
  Expect(
      pairs.Taken() == taken && pairs.HandedOn() == handed && pairs.NotHandedOn() == lost && pairs.Inside() == inside,
      what + ": " + Counts(pairs));
  Expect(pairs.Taken() == pairs.HandedOn() + pairs.NotHandedOn() + pairs.Inside(), what + ": the counts add up");
}

constexpr GstClockTime kFrame = 16683333;

void TestNothingToWatch() {
  Expect(StitcherPairs::Watch(nullptr) == nullptr, "no element, no watch");
  // An element with one pad alone, either one: it is not watched, and its pad is held no more than before.
  for (const auto& [factory, pad_name] : {std::pair{"fakesink", "sink"}, std::pair{"fakesrc", "src"}}) {
    GstElement* element = GST_ELEMENT(gst_object_ref_sink(gst_element_factory_make(factory, nullptr)));
    GstPad* pad = gst_element_get_static_pad(element, pad_name);
    const int held = GST_OBJECT_REFCOUNT_VALUE(pad);
    Expect(
        StitcherPairs::Watch(element) == nullptr,
        std::string("an element without both pads is not watched: ") + factory);
    Expect(
        GST_OBJECT_REFCOUNT_VALUE(pad) == held, std::string("and its one pad is let go again: ") + factory);
    gst_object_unref(pad);
    gst_object_unref(element);
  }
}

void TestEveryBatchHandedOn() {
  Graph graph;
  const auto pairs = StitcherPairs::Watch(GST_ELEMENT(graph.stitcher));
  Expect(pairs != nullptr, "a stitcher with both pads is watched");
  if (!pairs)
    return;
  ExpectCounts(*pairs, 0, 0, 0, 0, "before anything flows");
  for (int index = 0; index < 5; ++index) {
    graph.Give(index * kFrame);
    graph.HandOn();
  }
  ExpectCounts(*pairs, 5, 5, 0, 0, "a stitcher that hands on every batch");
  Expect(graph.collected == 5, "and every batch went on");
}

void TestCalibration() {
  Graph graph;
  const auto pairs = StitcherPairs::Watch(GST_ELEMENT(graph.stitcher));
  // Three batches taken for a calibration: nothing has come out, and nothing says yet that none will.
  for (int index = 0; index < 3; ++index)
    graph.Give(index * kFrame);
  ExpectCounts(*pairs, 3, 0, 0, 3, "while a stitcher captures");
  // It drops two and hands on the third: only an output says of the older ones that they do not come.
  graph.Drop();
  graph.Drop();
  ExpectCounts(*pairs, 3, 0, 0, 3, "a batch dropped inside is not known outside");
  graph.HandOn();
  ExpectCounts(*pairs, 3, 1, 2, 0, "the first output says that the batches before it do not come");
  // From there every batch is handed on.
  for (int index = 3; index < 6; ++index) {
    graph.Give(index * kFrame);
    graph.HandOn();
  }
  ExpectCounts(*pairs, 6, 4, 2, 0, "the run after the calibration");
}

void TestBatchesInsideAnOutput() {
  Graph graph;
  const auto pairs = StitcherPairs::Watch(GST_ELEMENT(graph.stitcher));
  // The stitcher works behind its input: four batches are inside when the second comes out.
  for (int index = 0; index < 4; ++index)
    graph.Give(index * kFrame);
  graph.Drop();
  graph.HandOn();
  ExpectCounts(*pairs, 4, 1, 1, 2, "an output leaves the younger batches inside");
  graph.HandOn();
  graph.HandOn();
  ExpectCounts(*pairs, 4, 3, 1, 0, "and they come out");
}

void TestAPictureOfItsOwn() {
  Graph graph;
  const auto pairs = StitcherPairs::Watch(GST_ELEMENT(graph.stitcher));
  graph.Give(10 * kFrame);
  graph.Give(11 * kFrame);
  // Timed ahead of the oldest batch inside: no batch's.
  graph.Insert(10 * kFrame - 10 * GST_MSECOND);
  ExpectCounts(*pairs, 2, 0, 0, 2, "an output that is no batch's changes nothing");
  graph.HandOn();
  // Between two batches: the older one has come out already, and the younger one is not this output.
  graph.Insert(11 * kFrame - 10 * GST_MSECOND);
  ExpectCounts(*pairs, 2, 1, 0, 1, "nor does one between two batches");
  graph.HandOn();
  ExpectCounts(*pairs, 2, 2, 0, 0, "and the batches are handed on as they come");
}

void TestTheEnd() {
  Graph graph;
  const auto pairs = StitcherPairs::Watch(GST_ELEMENT(graph.stitcher));
  for (int index = 0; index < 3; ++index)
    graph.Give(index * kFrame);
  graph.HandOn();
  // The end leaves the stitcher with two batches inside.
  gst_pad_push_event(graph.feeder, gst_event_new_eos());
  ExpectCounts(*pairs, 3, 1, 2, 0, "the stream's end says that what is inside does not come");
}

void TestAFlush() {
  Graph graph;
  const auto pairs = StitcherPairs::Watch(GST_ELEMENT(graph.stitcher));
  for (int index = 0; index < 3; ++index)
    graph.Give(index * kFrame);
  gst_pad_push_event(graph.feeder, gst_event_new_flush_start());
  ExpectCounts(*pairs, 3, 0, 0, 3, "a flush that has begun says nothing yet");
  gst_pad_push_event(graph.feeder, gst_event_new_flush_stop(TRUE));
  ExpectCounts(*pairs, 3, 0, 3, 0, "a flush's end says that what is inside does not come");
  // The stand-in still holds them; a stitcher would have let them go.
  for (int index = 0; index < 3; ++index)
    graph.Drop();
  graph.Begin();
  // Times begin again behind a flush: an older time than the ones before it is a batch of its own.
  graph.Give(0);
  graph.HandOn();
  ExpectCounts(*pairs, 4, 1, 3, 0, "the batches behind a flush are counted on");
}

void TestBatchesWithoutATime() {
  Graph graph;
  const auto pairs = StitcherPairs::Watch(GST_ELEMENT(graph.stitcher));
  graph.Give(GST_CLOCK_TIME_NONE);
  graph.Give(GST_CLOCK_TIME_NONE);
  graph.HandOn();
  ExpectCounts(*pairs, 2, 1, 0, 1, "a batch without a time is handed on in its turn");
  // An output with a time meets a batch without one: the oldest is taken for it.
  graph.Drop();
  graph.Insert(5 * kFrame);
  ExpectCounts(*pairs, 2, 2, 0, 0, "an output takes the oldest batch where that has no time");
  // And an output without a time, a batch with one.
  graph.Give(7 * kFrame);
  graph.Drop();
  graph.Insert(GST_CLOCK_TIME_NONE);
  ExpectCounts(*pairs, 3, 3, 0, 0, "an output without a time hands on the oldest batch");
  graph.Insert(GST_CLOCK_TIME_NONE);
  ExpectCounts(*pairs, 3, 3, 0, 0, "and nothing where nothing is inside");
}

void TestALists() {
  Graph graph;
  const auto pairs = StitcherPairs::Watch(GST_ELEMENT(graph.stitcher));
  GstBufferList* given = gst_buffer_list_new();
  for (int index = 0; index < 3; ++index)
    gst_buffer_list_add(given, Graph::Batch(index * kFrame));
  gst_pad_push_list(graph.feeder, given);
  ExpectCounts(*pairs, 3, 0, 0, 3, "a list of batches is counted batch by batch");
  // The second and the third go on as a list.
  graph.Drop();
  GstBufferList* handed = gst_buffer_list_new();
  for (int index = 1; index < 3; ++index) {
    gst_buffer_list_add(handed, graph.stitcher->inside->front());
    graph.stitcher->inside->pop_front();
  }
  gst_pad_push_list(graph.stitcher->source, handed);
  ExpectCounts(*pairs, 3, 2, 1, 0, "and so is a list of outputs");
  Expect(graph.collected == 2, "the list went on");
}

// How many probes a pad has.
int Probes(GstPad* pad) {
  GST_OBJECT_LOCK(pad);
  const int probes = pad->num_probes;
  GST_OBJECT_UNLOCK(pad);
  return probes;
}

void TestTheWatchEnds() {
  Graph graph;
  const int sink = GST_OBJECT_REFCOUNT_VALUE(graph.stitcher->sink);
  const int source = GST_OBJECT_REFCOUNT_VALUE(graph.stitcher->source);
  const int sink_probes = Probes(graph.stitcher->sink), source_probes = Probes(graph.stitcher->source);
  auto pairs = StitcherPairs::Watch(GST_ELEMENT(graph.stitcher));
  Expect(
      GST_OBJECT_REFCOUNT_VALUE(graph.stitcher->sink) == sink + 1 &&
          GST_OBJECT_REFCOUNT_VALUE(graph.stitcher->source) == source + 1,
      "a watch holds each pad once");
  Expect(
      Probes(graph.stitcher->sink) == sink_probes + 1 && Probes(graph.stitcher->source) == source_probes + 1,
      "and has one probe at each");
  graph.Give(0);
  ExpectCounts(*pairs, 1, 0, 0, 1, "a watch that stands");
  pairs.reset();
  Expect(
      GST_OBJECT_REFCOUNT_VALUE(graph.stitcher->sink) == sink &&
          GST_OBJECT_REFCOUNT_VALUE(graph.stitcher->source) == source,
      "it lets both pads go when it ends");
  Expect(
      Probes(graph.stitcher->sink) == sink_probes && Probes(graph.stitcher->source) == source_probes,
      "and takes its probes away");
  // No probe is left: batches flow, and a second watch begins at nothing.
  graph.HandOn();
  graph.Give(kFrame);
  const auto second = StitcherPairs::Watch(GST_ELEMENT(graph.stitcher));
  ExpectCounts(*second, 0, 0, 0, 0, "a second watch begins at nothing");
  graph.HandOn();
  ExpectCounts(*second, 0, 0, 0, 0, "and an output of a batch it did not see is no batch's");
  graph.Give(2 * kFrame);
  graph.HandOn();
  ExpectCounts(*second, 1, 1, 0, 0, "it counts from where it began");
}

void TestTheElementGoesFirst() {
  // The watch keeps the pads and not the element: the element can go while the watch stands.
  auto* graph = new Graph();
  auto pairs = StitcherPairs::Watch(GST_ELEMENT(graph->stitcher));
  graph->Give(0);
  graph->Give(kFrame);
  graph->HandOn();
  Expect(GST_OBJECT_REFCOUNT(graph->stitcher) == 1, "the watch holds no reference to the element");
  delete graph;
  ExpectCounts(*pairs, 2, 1, 0, 1, "the counts stand when the element is gone");
  pairs.reset();
}

void TestTwoThreads() {
  // Batches are given on one thread while another hands them on, as a stitcher's worker does.
  Graph graph;
  const auto pairs = StitcherPairs::Watch(GST_ELEMENT(graph.stitcher));
  constexpr int kBatches = 2000;
  std::atomic<int> given{0};
  std::thread worker([&] {
    int handed = 0;
    while (handed < kBatches) {
      g_mutex_lock(&graph.stitcher->lock);
      const bool any = !graph.stitcher->inside->empty();
      g_mutex_unlock(&graph.stitcher->lock);
      if (!any) {
        std::this_thread::yield();
        continue;
      }
      // Every fifth batch is dropped inside.
      if (handed % 5 == 4)
        graph.Drop();
      else
        graph.HandOn();
      ++handed;
    }
  });
  for (int index = 0; index < kBatches; ++index) {
    graph.Give(index * kFrame);
    ++given;
  }
  worker.join();
  // The last batch was dropped, and no output behind it has said so: it is still counted inside.
  ExpectCounts(*pairs, kBatches, kBatches - kBatches / 5, kBatches / 5 - 1, 1, "two threads");
  gst_pad_push_event(graph.feeder, gst_event_new_eos());
  ExpectCounts(*pairs, kBatches, kBatches - kBatches / 5, kBatches / 5, 0, "two threads, at the end");
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  // A critical of GLib's or of GStreamer's ends this test: a probe that takes an event for a batch, and a
  // pad that is none handed to GStreamer, say nothing else.
  g_log_set_always_fatal(static_cast<GLogLevelFlags>(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL));
  TestNothingToWatch();
  TestEveryBatchHandedOn();
  TestCalibration();
  TestBatchesInsideAnOutput();
  TestAPictureOfItsOwn();
  TestTheEnd();
  TestAFlush();
  TestBatchesWithoutATime();
  TestALists();
  TestTheWatchEnds();
  TestTheElementGoesFirst();
  TestTwoThreads();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
