// The count of the pairs a cropper took and does not hand on, from its own end on, and the cameras' ends
// sent ahead of that end (CropperPairs.h), at the two pads of a stand-in for the cropper: an element that
// keeps what it is given and hands on, ends its own stream with a plain end or consumes as each case tells
// it. What leaves it is collected in its order. No cropper, no picture and no device.
// docs/gpu-backend-one-application-plan.md, unit 31i.
#include <gst-nvevent.h>
#include <gst/gst.h>

#include <atomic>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "src/apps/hstream-cli/amd_sides/CropperPairs.h"

namespace {
using hm::application::amd::CropperPairs;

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

// The stand-in: one pad `sink`, one pad `src`. It keeps each pair it is given, oldest first, until the case
// hands it on or consumes it; events pass through as an element's default passes them.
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

// A stand-in between a pad that gives it pairs and a pad that takes what it hands on.
struct Graph {
  StandIn* cropper;
  GstPad* feeder;
  GstPad* collector;
  std::atomic<int> collected{0};
  std::atomic<int> ends{0};
  // What reached the collector, in its order: "picture", a camera's end as "end-N", the plain end as "end".
  std::mutex order_lock;
  std::string order;

  void Arrived(const std::string& what) {
    std::lock_guard lock(order_lock);
    order += (order.empty() ? "" : " ") + what;
  }
  std::string Order() {
    std::lock_guard lock(order_lock);
    return order;
  }
  void Forget() {
    std::lock_guard lock(order_lock);
    order.clear();
  }

  Graph() {
    cropper = reinterpret_cast<StandIn*>(g_object_ref_sink(g_object_new(stand_in_get_type(), nullptr)));
    feeder = GST_PAD(gst_object_ref_sink(gst_pad_new("feeder", GST_PAD_SRC)));
    collector = GST_PAD(gst_object_ref_sink(gst_pad_new("collector", GST_PAD_SINK)));
    gst_pad_set_element_private(collector, this);
    gst_pad_set_chain_function(
        collector, +[](GstPad* pad, GstObject*, GstBuffer* buffer) {
          auto* graph = static_cast<Graph*>(gst_pad_get_element_private(pad));
          graph->collected++;
          graph->Arrived("picture");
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
        collector, +[](GstPad* pad, GstObject*, GstEvent* event) -> gboolean {
          auto* graph = static_cast<Graph*>(gst_pad_get_element_private(pad));
          if (GST_EVENT_TYPE(event) == GST_EVENT_EOS) {
            graph->ends++;
            graph->Arrived("end");
          } else if (static_cast<guint>(GST_EVENT_TYPE(event)) == static_cast<guint>(GST_NVEVENT_STREAM_EOS)) {
            guint camera = 0;
            gst_nvevent_parse_stream_eos(event, &camera);
            graph->Arrived("end-" + std::to_string(camera));
          }
          gst_event_unref(event);
          return TRUE;
        });
    gst_pad_set_active(collector, TRUE);
    gst_pad_set_active(feeder, TRUE);
    gst_element_set_state(GST_ELEMENT(cropper), GST_STATE_PLAYING);
    gst_pad_link(feeder, cropper->sink);
    gst_pad_link(cropper->source, collector);
    Begin();
  }

  ~Graph() {
    gst_pad_set_active(feeder, FALSE);
    if (cropper) {
      gst_element_set_state(GST_ELEMENT(cropper), GST_STATE_NULL);
      gst_object_unref(cropper);
    }
    gst_pad_set_active(collector, FALSE);
    gst_object_unref(feeder);
    gst_object_unref(collector);
  }

  // What a stream begins with, and begins with again after a flush.
  void Begin() {
    gst_pad_push_event(feeder, gst_event_new_stream_start("cropper-pairs-test"));
    GstCaps* caps = gst_caps_new_empty_simple("video/x-raw");
    gst_pad_push_event(feeder, gst_event_new_caps(caps));
    gst_caps_unref(caps);
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    gst_pad_push_event(feeder, gst_event_new_segment(&segment));
  }

  // The cropper is given a pair.
  GstFlowReturn Give() {
    return gst_pad_push(feeder, gst_buffer_new());
  }

  // It hands on its oldest pair.
  void HandOn() {
    g_mutex_lock(&cropper->lock);
    GstBuffer* buffer = cropper->inside->front();
    cropper->inside->pop_front();
    g_mutex_unlock(&cropper->lock);
    gst_pad_push(cropper->source, buffer);
  }

  // It consumes its oldest pair, as a cropper consumes a pair behind its own end.
  void Consume() {
    g_mutex_lock(&cropper->lock);
    GstBuffer* buffer = cropper->inside->front();
    cropper->inside->pop_front();
    g_mutex_unlock(&cropper->lock);
    gst_buffer_unref(buffer);
  }

  // It ends its own stream: the end leaves its pad `src`, and its pad `sink` goes on taking pairs, as the
  // cropper's does where its camera is cancelled.
  void EndItself() {
    gst_pad_push_event(cropper->source, gst_event_new_eos());
  }

  // The stream ends in order: the mux's end for each camera comes through the cropper, then the plain end.
  void EndInOrder() {
    gst_pad_push_event(feeder, gst_nvevent_new_stream_eos(0));
    gst_pad_push_event(feeder, gst_nvevent_new_stream_eos(1));
    gst_pad_push_event(feeder, gst_event_new_eos());
  }

  // A seek's flush through it, and the stream that begins behind one.
  void Flush() {
    gst_pad_push_event(feeder, gst_event_new_flush_start());
    gst_pad_push_event(feeder, gst_event_new_flush_stop(TRUE));
    Begin();
  }
};

std::string Counts(const CropperPairs& pairs) {
  return std::to_string(pairs.Taken()) + " taken, " + std::to_string(pairs.HandedOn()) + " handed on, " +
      (pairs.Ended() ? "ended, " : "not ended, ") + std::to_string(pairs.NotHandedOn()) + " not handed on";
}

void ExpectCounts(
    const CropperPairs& pairs,
    uint64_t taken,
    uint64_t handed,
    bool ended,
    uint64_t lost,
    const std::string& what) {
  Expect(
      pairs.Taken() == taken && pairs.HandedOn() == handed && pairs.Ended() == ended && pairs.NotHandedOn() == lost,
      what + ": " + Counts(pairs));
}

void TestNothingToWatch() {
  Expect(CropperPairs::Watch(nullptr, 2) == nullptr, "no element, no watch");
  // An element with one pad alone, either one: it is not watched, and its pad is held no more than before.
  for (const auto& [factory, pad_name] : {std::pair{"fakesink", "sink"}, std::pair{"fakesrc", "src"}}) {
    GstElement* element = GST_ELEMENT(gst_object_ref_sink(gst_element_factory_make(factory, nullptr)));
    GstPad* pad = gst_element_get_static_pad(element, pad_name);
    const int held = GST_OBJECT_REFCOUNT_VALUE(pad);
    Expect(
        CropperPairs::Watch(element, 2) == nullptr,
        std::string("an element without both pads is not watched: ") + factory);
    Expect(GST_OBJECT_REFCOUNT_VALUE(pad) == held, std::string("and its one pad is let go again: ") + factory);
    gst_object_unref(pad);
    gst_object_unref(element);
  }
}

void TestEveryPairHandedOn() {
  Graph graph;
  const auto pairs = CropperPairs::Watch(GST_ELEMENT(graph.cropper), 2);
  Expect(pairs != nullptr, "a cropper with both pads is watched");
  if (!pairs)
    return;
  ExpectCounts(*pairs, 0, 0, false, 0, "before anything flows");
  for (int index = 0; index < 5; ++index) {
    graph.Give();
    graph.HandOn();
  }
  ExpectCounts(*pairs, 5, 5, false, 0, "a cropper that hands on every pair");
  Expect(graph.collected == 5, "and every pair went on");
  // The stream's end through it, behind its last pair, in order: each camera's end, then the plain end.
  // Nothing is left that will not come, and the watch sends nothing: each end arrives once.
  graph.Forget();
  graph.EndInOrder();
  ExpectCounts(*pairs, 5, 5, true, 0, "the stream's end behind every pair");
  Expect(graph.ends == 1, "and the end went on");
  Expect(graph.Order() == "end-0 end-1 end", "an end in order arrives as it was sent: " + graph.Order());
  Expect(!pairs->SentCamerasEnds(), "and the watch sent no camera's end for it");
}

void TestNothingBeforeTheEnd() {
  Graph graph;
  const auto pairs = CropperPairs::Watch(GST_ELEMENT(graph.cropper), 2);
  // Three pairs inside a cropper that works on them: each will come out, and none counts.
  for (int index = 0; index < 3; ++index)
    graph.Give();
  ExpectCounts(*pairs, 3, 0, false, 0, "pairs inside a cropper that has not ended are pairs it works on");
  graph.HandOn();
  ExpectCounts(*pairs, 3, 1, false, 0, "one of them handed on");
  // A pair consumed inside is not known outside before the end.
  graph.Consume();
  ExpectCounts(*pairs, 3, 1, false, 0, "a pair consumed inside says nothing before the end");
}

void TestItsOwnEnd() {
  Graph graph;
  const auto pairs = CropperPairs::Watch(GST_ELEMENT(graph.cropper), 2);
  // The run plays: four pairs, three handed on and one the cropper works on when its camera is cancelled.
  for (int index = 0; index < 4; ++index)
    graph.Give();
  for (int index = 0; index < 3; ++index)
    graph.HandOn();
  ExpectCounts(*pairs, 4, 3, false, 0, "a pair in work before the cancellation");
  // The cancelled pair: the cropper takes it for its stream's end and sends the end on itself.
  graph.Consume();
  graph.EndItself();
  ExpectCounts(*pairs, 4, 3, true, 1, "the cropper's own end says that the pair inside does not come");
  Expect(graph.ends == 1 && graph.collected == 3, "the end went on behind the three pictures");
  // The cropper's own end is a plain one, which the demux behind it drops: each camera's end is sent ahead of
  // it, once, behind the last picture.
  Expect(
      graph.Order() == "picture picture picture end-0 end-1 end",
      "the last picture, each camera's end once, the plain end: " + graph.Order());
  Expect(pairs->SentCamerasEnds(), "the watch sent the cameras' ends for the cropper's own end");
  // The pairs that were under way reach it behind its end, and it consumes each: every one counts as it is
  // taken, which is what closes the source's count.
  for (int index = 0; index < 2; ++index) {
    Expect(graph.Give() == GST_FLOW_OK, "a cropper that ended its own stream still takes pairs");
    ExpectCounts(*pairs, 5 + index, 3, true, 2 + index, "a pair taken behind the end does not come");
    graph.Consume();
  }
  ExpectCounts(*pairs, 6, 3, true, 3, "three pairs in all that the source took and no sink sees");
  // The source's own end, queued behind those pairs, reaches the cropper and changes nothing: its pad has
  // ended, and nothing is sent a second time.
  graph.EndInOrder();
  ExpectCounts(*pairs, 6, 3, true, 3, "the stream's end behind them");
  Expect(
      graph.Order() == "picture picture picture end-0 end-1 end",
      "the source's real end behind the cropper's own adds nothing: " + graph.Order());
}

void TestTheEndBeforeAFirstPair() {
  Graph graph;
  const auto pairs = CropperPairs::Watch(GST_ELEMENT(graph.cropper), 2);
  // A stop before the first pair: the source hands its first pair on all the same, the cancelled cropper
  // takes it for its end, and that one pair is what the source waits for.
  graph.Give();
  ExpectCounts(*pairs, 1, 0, false, 0, "the first pair inside");
  graph.Consume();
  graph.EndItself();
  ExpectCounts(*pairs, 1, 0, true, 1, "a first pair that met a cancelled camera does not come");
  Expect(graph.collected == 0 && graph.ends == 1, "no picture went on, and the end did");
  Expect(
      graph.Order() == "end-0 end-1 end",
      "each camera's end ahead of the plain end, with no picture: " + graph.Order());
}

void TestNoCamera() {
  // A watch that is told of no camera counts as any other and sends nothing: the plain end goes on alone.
  Graph graph;
  const auto pairs = CropperPairs::Watch(GST_ELEMENT(graph.cropper), 0);
  graph.Give();
  graph.Consume();
  graph.EndItself();
  ExpectCounts(*pairs, 1, 0, true, 1, "a watch of no camera counts the pair that does not come");
  Expect(graph.Order() == "end", "and sends no camera's end: " + graph.Order());
  Expect(!pairs->SentCamerasEnds(), "none was sent for it");
}

void TestAFlush() {
  Graph graph;
  const auto pairs = CropperPairs::Watch(GST_ELEMENT(graph.cropper), 2);
  for (int index = 0; index < 3; ++index)
    graph.Give();
  graph.HandOn();
  // A seek's flush while two pairs are inside: they are the place the run left. The count begins anew, as
  // the source's own does with the seek's new source.
  gst_pad_push_event(graph.feeder, gst_event_new_flush_start());
  ExpectCounts(*pairs, 3, 1, false, 0, "a flush that has begun says nothing yet");
  gst_pad_push_event(graph.feeder, gst_event_new_flush_stop(TRUE));
  ExpectCounts(*pairs, 0, 0, false, 0, "a flush's end begins the count anew");
  // The stand-in still holds them; a cropper would have let them go.
  graph.Consume();
  graph.Consume();
  graph.Begin();
  for (int index = 0; index < 2; ++index) {
    graph.Give();
    graph.HandOn();
  }
  ExpectCounts(*pairs, 2, 2, false, 0, "the pairs behind a flush are counted from nought");
  // A flush behind the cropper's own end: its worker starts again, and what it consumed is the old place's.
  graph.Give();
  graph.Consume();
  graph.EndItself();
  ExpectCounts(*pairs, 3, 2, true, 1, "an end with a pair inside, behind a flush");
  Expect(pairs->SentCamerasEnds(), "the cameras' ends were sent for that end");
  graph.Flush();
  ExpectCounts(*pairs, 0, 0, false, 0, "a flush behind the cropper's own end begins the count anew too");
  Expect(!pairs->SentCamerasEnds(), "and what is known of the cameras' ends");
  graph.Forget();
  graph.Give();
  graph.HandOn();
  ExpectCounts(*pairs, 1, 1, false, 0, "and the cropper hands on again behind it");
  // Behind the flush the cropper ends its own stream once more: the cameras' ends are sent again, once.
  graph.Give();
  graph.Consume();
  graph.EndItself();
  Expect(
      graph.Order() == "picture end-0 end-1 end",
      "behind a flush the cropper's own end has its cameras' ends again: " + graph.Order());
  // And a flush between two streams that end in order: nothing is sent for either.
  graph.Flush();
  graph.Forget();
  graph.Give();
  graph.HandOn();
  graph.EndInOrder();
  Expect(graph.Order() == "picture end-0 end-1 end", "an end in order behind a flush: " + graph.Order());
  Expect(!pairs->SentCamerasEnds(), "for which the watch sent nothing");
}

void TestLists() {
  Graph graph;
  const auto pairs = CropperPairs::Watch(GST_ELEMENT(graph.cropper), 2);
  GstBufferList* given = gst_buffer_list_new();
  for (int index = 0; index < 3; ++index)
    gst_buffer_list_add(given, gst_buffer_new());
  gst_pad_push_list(graph.feeder, given);
  ExpectCounts(*pairs, 3, 0, false, 0, "a list of three pairs taken");
  GstBufferList* handed = gst_buffer_list_new();
  for (int index = 0; index < 2; ++index) {
    g_mutex_lock(&graph.cropper->lock);
    gst_buffer_list_add(handed, graph.cropper->inside->front());
    graph.cropper->inside->pop_front();
    g_mutex_unlock(&graph.cropper->lock);
  }
  gst_pad_push_list(graph.cropper->source, handed);
  ExpectCounts(*pairs, 3, 2, false, 0, "a list of two handed on");
  graph.Consume();
  graph.EndItself();
  ExpectCounts(*pairs, 3, 2, true, 1, "and the third behind the end");
}

void TestAWatchThatEnds() {
  Graph graph;
  auto pairs = CropperPairs::Watch(GST_ELEMENT(graph.cropper), 2);
  graph.Give();
  graph.HandOn();
  ExpectCounts(*pairs, 1, 1, false, 0, "one pair while the watch stands");
  pairs.reset();
  // The probes are gone: what flows now is counted by nobody, and nothing is written into counts that went.
  graph.Give();
  graph.HandOn();
  graph.EndItself();
  Expect(graph.collected == 2, "the pairs go on behind a watch that ended");
  // A second watch of the same element begins at nought.
  graph.Flush();
  const auto again = CropperPairs::Watch(GST_ELEMENT(graph.cropper), 2);
  Expect(again != nullptr, "the element is watched again");
  if (again)
    ExpectCounts(*again, 0, 0, false, 0, "a second watch begins at nought");
}

void TestAnElementThatGoesFirst() {
  auto* graph = new Graph();
  auto pairs = CropperPairs::Watch(GST_ELEMENT(graph->cropper), 2);
  graph->Give();
  graph->Consume();
  graph->EndItself();
  ExpectCounts(*pairs, 1, 0, true, 1, "one pair that does not come");
  // The graph goes, and the element with it: the watch keeps the two pads and its counts.
  delete graph;
  ExpectCounts(*pairs, 1, 0, true, 1, "the counts stand behind the element");
  pairs.reset();
}

void TestTwoThreads() {
  Graph graph;
  const auto pairs = CropperPairs::Watch(GST_ELEMENT(graph.cropper), 2);
  constexpr int kPairs = 2000;
  std::atomic<int> given{0};
  std::thread feeder([&] {
    for (int index = 0; index < kPairs; ++index) {
      graph.Give();
      given++;
    }
  });
  std::thread worker([&] {
    int handed = 0;
    while (handed < kPairs) {
      g_mutex_lock(&graph.cropper->lock);
      GstBuffer* buffer = graph.cropper->inside->empty() ? nullptr : graph.cropper->inside->front();
      if (buffer)
        graph.cropper->inside->pop_front();
      g_mutex_unlock(&graph.cropper->lock);
      if (!buffer) {
        std::this_thread::yield();
        continue;
      }
      gst_pad_push(graph.cropper->source, buffer);
      ++handed;
    }
  });
  // Asked all the while from a third thread, as the source's thread asks: a cropper that has not ended
  // says of no pair that it will not come.
  bool sound = true;
  while (given < kPairs) {
    sound = sound && pairs->NotHandedOn() == 0;
    std::this_thread::yield();
  }
  feeder.join();
  worker.join();
  Expect(sound, "two threads: nothing counts as not handed on while the cropper works");
  ExpectCounts(*pairs, kPairs, kPairs, false, 0, "two threads: every pair taken and handed on");
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  TestNothingToWatch();
  TestEveryPairHandedOn();
  TestNothingBeforeTheEnd();
  TestItsOwnEnd();
  TestTheEndBeforeAFirstPair();
  TestNoCamera();
  TestAFlush();
  TestLists();
  TestAWatchThatEnds();
  TestAnElementThatGoesFirst();
  TestTwoThreads();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
