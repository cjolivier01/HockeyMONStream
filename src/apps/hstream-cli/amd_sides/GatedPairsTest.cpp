// The count of the pictures a bin took and does not hand on (GatedPairs.h), around a stand-in for the
// detector: an element that hands each picture on, lets it go or fails as a case tells it, inside a bin with
// the two ghost pads the detector's bin has, between a pad that gives the bin pictures and a pad that takes
// or refuses what it hands on. A gate stands where the player scan's stands, at the element's own pad
// `sink`. And the detector's bin as the sides' own builder makes it, around a kept detector that is housed
// twice. No detector, no picture and no device.
// docs/gpu-backend-one-application-plan.md, unit 31f.
#include <gst/gst.h>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

#include "src/apps/hstream-cli/amd_sides/DetectorRequest.h"
#include "src/apps/hstream-cli/amd_sides/GatedPairs.h"
#include "src/apps/hstream-cli/amd_sides/PreparedDetector.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBins.h"

namespace {
namespace fs = std::filesystem;
using hm::application::amd::scan::GatedPairs;

int failures = 0;
int checks = 0;
// What GLib and GStreamer complained of while the test ran.
std::atomic<int> complaints{0};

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

bool Is(const absl::Status& status, absl::StatusCode code, const std::string& message) {
  return status.code() == code && status.message() == message;
}

// What the stand-in does with a picture it is given.
enum class Does {
  kHandsOn, // Pushes it on and answers what it was answered.
  kLetsGo, // Lets it go and answers that it took it.
  kFails, // Lets it go and fails.
  kHandsOnTwice, // Pushes it on and a second picture behind it.
  kHandsOnAList, // Pushes on a list of two.
  kHidesARefusal, // Pushes it on and answers that it took it, whatever it was answered.
  kFailsBehind, // Pushes it on, is answered, and fails.
};

// The stand-in: one pad `sink`, one pad `src`, and what a case tells it to do with the next pictures. It
// works inside the call that gives it a picture, as the panorama's detector does.
struct StandIn {
  GstElement element;
  GstPad* sink;
  GstPad* source;
  std::function<Does(GstBuffer*)>* does;
  std::atomic<int>* given;
};
struct StandInClass {
  GstElementClass element_class;
};
G_DEFINE_TYPE(StandIn, stand_in, GST_TYPE_ELEMENT)

GstStaticPadTemplate sink_template = GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
GstStaticPadTemplate source_template = GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);

GstFlowReturn Work(GstPad*, GstObject* parent, GstBuffer* picture) {
  auto* self = reinterpret_cast<StandIn*>(parent);
  ++*self->given;
  switch (*self->does ? (*self->does)(picture) : Does::kHandsOn) {
    case Does::kLetsGo:
      gst_buffer_unref(picture);
      return GST_FLOW_OK;
    case Does::kFails:
      gst_buffer_unref(picture);
      return GST_FLOW_ERROR;
    case Does::kHandsOnTwice: {
      const GstFlowReturn first = gst_pad_push(self->source, gst_buffer_ref(picture));
      const GstFlowReturn second = gst_pad_push(self->source, picture);
      return first == GST_FLOW_OK ? second : first;
    }
    case Does::kHandsOnAList: {
      GstBufferList* list = gst_buffer_list_new();
      gst_buffer_list_add(list, gst_buffer_ref(picture));
      gst_buffer_list_add(list, picture);
      return gst_pad_push_list(self->source, list);
    }
    case Does::kHidesARefusal:
      gst_pad_push(self->source, picture);
      return GST_FLOW_OK;
    case Does::kFailsBehind:
      gst_pad_push(self->source, picture);
      return GST_FLOW_ERROR;
    case Does::kHandsOn:
      break;
  }
  return gst_pad_push(self->source, picture);
}

void stand_in_finalize(GObject* object) {
  auto* self = reinterpret_cast<StandIn*>(object);
  delete self->does;
  delete self->given;
  G_OBJECT_CLASS(stand_in_parent_class)->finalize(object);
}

void stand_in_class_init(StandInClass* klass) {
  G_OBJECT_CLASS(klass)->finalize = stand_in_finalize;
  gst_element_class_add_static_pad_template(GST_ELEMENT_CLASS(klass), &sink_template);
  gst_element_class_add_static_pad_template(GST_ELEMENT_CLASS(klass), &source_template);
}

void stand_in_init(StandIn* self) {
  self->does = new std::function<Does(GstBuffer*)>();
  self->given = new std::atomic<int>(0);
  self->sink = gst_pad_new_from_static_template(&sink_template, "sink");
  gst_pad_set_chain_function(self->sink, Work);
  gst_element_add_pad(GST_ELEMENT(self), self->sink);
  self->source = gst_pad_new_from_static_template(&source_template, "src");
  gst_element_add_pad(GST_ELEMENT(self), self->source);
}

StandIn* NewStandIn() {
  return reinterpret_cast<StandIn*>(g_object_new(stand_in_get_type(), nullptr));
}

// A bin named `name` that holds `inside` alone and shows its two pads as its own, as the sides' builder
// houses a detector (ProgramBins.cpp).
GstElement* BinAround(GstElement* inside, const char* name) {
  GstElement* bin = gst_bin_new(name);
  gst_bin_add(GST_BIN(bin), inside);
  for (const char* pad_name : {"sink", "src"}) {
    GstPad* pad = gst_element_get_static_pad(inside, pad_name);
    gst_element_add_pad(bin, gst_ghost_pad_new(pad_name, pad));
    gst_object_unref(pad);
  }
  return bin;
}

// A picture with a number of the case's own.
GstBuffer* Picture(guint64 number) {
  GstBuffer* picture = gst_buffer_new();
  GST_BUFFER_OFFSET(picture) = number;
  return picture;
}

// A bin between a pad that gives it pictures and a pad that takes what it hands on, playing.
struct Graph {
  GstElement* bin = nullptr;
  GstPad* feeder = nullptr;
  GstPad* collector = nullptr;
  std::atomic<int> collected{0};
  // What the collector answers a picture with, and what a case looks at while a picture is there.
  GstFlowReturn answer = GST_FLOW_OK;
  std::function<void()> look;

  // Stands at both ends of `bin`, whose reference is the graph's from here on, and opens the stream.
  explicit Graph(GstElement* around) : bin(GST_ELEMENT(gst_object_ref_sink(around))) {
    feeder = GST_PAD(gst_object_ref_sink(gst_pad_new("feeder", GST_PAD_SRC)));
    collector = GST_PAD(gst_object_ref_sink(gst_pad_new("collector", GST_PAD_SINK)));
    gst_pad_set_element_private(collector, this);
    gst_pad_set_chain_function(
        collector, +[](GstPad* pad, GstObject*, GstBuffer* picture) {
          auto* self = static_cast<Graph*>(gst_pad_get_element_private(pad));
          if (self->look)
            self->look();
          gst_buffer_unref(picture);
          if (self->answer == GST_FLOW_OK)
            ++self->collected;
          return self->answer;
        });
    gst_pad_set_event_function(
        collector, +[](GstPad*, GstObject*, GstEvent* event) -> gboolean {
          gst_event_unref(event);
          return TRUE;
        });
    gst_pad_set_active(collector, TRUE);
    gst_pad_set_active(feeder, TRUE);
    gst_element_set_state(bin, GST_STATE_PLAYING);
    GstPad* in = gst_element_get_static_pad(bin, "sink");
    GstPad* out = gst_element_get_static_pad(bin, "src");
    gst_pad_link(feeder, in);
    gst_pad_link(out, collector);
    gst_object_unref(in);
    gst_object_unref(out);
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    gst_pad_push_event(feeder, gst_event_new_stream_start("gated-pairs-test"));
    gst_pad_push_event(feeder, gst_event_new_segment(&segment));
  }

  ~Graph() {
    gst_pad_set_active(feeder, FALSE);
    gst_element_set_state(bin, GST_STATE_NULL);
    gst_pad_set_active(collector, FALSE);
    gst_object_unref(feeder);
    gst_object_unref(collector);
    gst_object_unref(bin);
  }
  Graph(const Graph&) = delete;
  Graph& operator=(const Graph&) = delete;

  GstFlowReturn Push(guint64 number) {
    return gst_pad_push(feeder, Picture(number));
  }
};

// A stand-in in a bin of its own, in a graph, with a gate at the stand-in's own pad `sink`: the place the
// player scan's gate has. `drops` says which pictures the gate drops, by their numbers.
struct Gated {
  StandIn* inside = NewStandIn();
  Graph graph;
  std::function<bool(guint64)> drops;

  explicit Gated(const char* name = "primary_gie_bin") : graph(BinAround(GST_ELEMENT(inside), name)) {
    gst_pad_add_probe(
        inside->sink,
        GST_PAD_PROBE_TYPE_BUFFER,
        +[](GstPad*, GstPadProbeInfo* info, gpointer data) {
          auto* self = static_cast<Gated*>(data);
          return self->drops && self->drops(GST_BUFFER_OFFSET(GST_PAD_PROBE_INFO_BUFFER(info))) ? GST_PAD_PROBE_DROP
                                                                                                : GST_PAD_PROBE_OK;
        },
        this,
        nullptr);
  }
  int given() const {
    return inside->given->load();
  }
  void does(Does what) {
    *inside->does = [what](GstBuffer*) { return what; };
  }
};

// The four answers of a count, as one text.
std::string Counts(const GatedPairs& count) {
  return std::to_string(count.Taken()) + " taken, " + std::to_string(count.HandedOn()) + " handed on, " +
      std::to_string(count.NotHandedOn()) + " not handed on, " + std::to_string(count.Inside()) + " inside";
}
bool Says(const GatedPairs& count, uint64_t taken, uint64_t handed_on, uint64_t not_handed_on, uint64_t inside = 0) {
  return count.Taken() == taken && count.HandedOn() == handed_on && count.NotHandedOn() == not_handed_on &&
      count.Inside() == inside;
}

// The two functions a pad is given pictures with.
struct Functions {
  GstPadChainFunction chain;
  GstPadChainListFunction list;
  bool operator==(const Functions& other) const {
    return chain == other.chain && list == other.list;
  }
};
Functions FunctionsOf(GstPad* pad) {
  return {GST_PAD_CHAINFUNC(pad), GST_PAD_CHAINLISTFUNC(pad)};
}
// The functions a ghost pad `sink` and the inner half of a ghost pad `src` are made with.
bool GhostPadsOwn(GstPad* pad) {
  return FunctionsOf(pad) == Functions{gst_proxy_pad_chain_default, gst_proxy_pad_chain_list_default};
}
// Whether a bin's two pads have the functions they were made with: nobody counts at them.
bool Uncounted(GstElement* bin) {
  GstPad* sink = gst_element_get_static_pad(bin, "sink");
  GstPad* source = gst_element_get_static_pad(bin, "src");
  GstPad* inner = GST_PAD(gst_proxy_pad_get_internal(GST_PROXY_PAD(source)));
  const bool own = GhostPadsOwn(sink) && GhostPadsOwn(inner);
  for (GstPad* pad : {sink, source, inner})
    gst_object_unref(pad);
  return own;
}

void TestACountIsBegun() {
  Gated gated;
  GstElement* bin = gated.graph.bin;
  // Before a count is begun nothing is counted and nothing is changed.
  Expect(!GatedPairs::Of(bin).has_value(), "a bin nobody counts at has no count");
  Expect(Uncounted(bin), "and its pads have the functions they were made with");
  Expect(gated.graph.Push(0) == GST_FLOW_OK && gated.graph.collected == 1, "a picture passes a bin without a count");
  Expect(!GatedPairs::Of(bin).has_value(), "and asking begins none");

  const auto begun = GatedPairs::Begin(bin);
  Expect(begun.ok(), "a count is begun at a bin with two ghost pads: " + begun.status().ToString());
  if (!begun.ok())
    return;
  Expect(Says(*begun, 0, 0, 0), "a count begins at nought: " + Counts(*begun));
  Expect(!Uncounted(bin), "the bin's pads have the count's functions");
  const auto found = GatedPairs::Of(bin);
  Expect(found.has_value(), "the bin has its count");

  // A picture that is handed on.
  Expect(gated.graph.Push(1) == GST_FLOW_OK && gated.graph.collected == 2, "a picture passes a bin with a count");
  Expect(Says(*begun, 1, 1, 0), "a picture that is handed on: " + Counts(*begun));
  Expect(found && Says(*found, 1, 1, 0), "the count the bin answers with is the one that was begun");

  // Begun twice is begun once: the same count, and each picture counted once.
  const auto again = GatedPairs::Begin(bin);
  Expect(again.ok() && Says(*again, 1, 1, 0), "a count that is begun again is the count that was there");
  Expect(gated.graph.Push(2) == GST_FLOW_OK, "a picture passes a bin whose count was begun twice");
  Expect(
      Says(*begun, 2, 2, 0) && again.ok() && Says(*again, 2, 2, 0), "and is counted once, in both: " + Counts(*begun));
  Expect(gated.given() == 3, "the element inside was given each picture once");
}

void TestTheGate() {
  Gated gated;
  const auto begun = GatedPairs::Begin(gated.graph.bin);
  Expect(begun.ok(), "a count is begun: " + begun.status().ToString());
  if (!begun.ok())
    return;
  const GatedPairs& count = *begun;

  // The gate drops every picture: each is known not to come when its own push returns.
  gated.drops = [](guint64) { return true; };
  for (guint64 number = 0; number < 5; ++number) {
    Expect(gated.graph.Push(number) == GST_FLOW_OK, "a picture the gate drops is taken");
    Expect(
        Says(count, number + 1, 0, number + 1),
        "a picture the gate drops will not come, said when its push returns: " + Counts(count));
  }
  Expect(gated.given() == 0 && gated.graph.collected == 0, "the element was given none of them and none came out");

  // A sample among dropped pictures, and the last picture dropped: nothing comes behind it to say so.
  gated.drops = [](guint64 number) { return number % 4 != 0; };
  for (guint64 number = 8; number < 16; ++number)
    gated.graph.Push(number);
  Expect(Says(count, 13, 2, 11), "two samples among eight pictures, the last one dropped: " + Counts(count));
  Expect(gated.given() == 2 && gated.graph.collected == 2, "the samples were inferred and came out");

  // While a sample is on its way nothing says that it will not come, and it is inside.
  gated.drops = nullptr;
  std::string on_its_way;
  gated.graph.look = [&] { on_its_way = Counts(count); };
  gated.graph.Push(16);
  Expect(
      on_its_way == "14 taken, 2 handed on, 11 not handed on, 1 inside",
      "a picture that has reached the next element is inside until its push returns: " + on_its_way);
  Expect(Says(count, 14, 3, 11), "and is handed on when it has: " + Counts(count));
  gated.graph.look = nullptr;
}

void TestWhatIsNotHandedOn() {
  Gated gated;
  const auto begun = GatedPairs::Begin(gated.graph.bin);
  Expect(begun.ok(), "a count is begun: " + begun.status().ToString());
  if (!begun.ok())
    return;
  const GatedPairs& count = *begun;

  gated.does(Does::kLetsGo);
  Expect(gated.graph.Push(0) == GST_FLOW_OK, "a picture the element lets go is taken");
  Expect(Says(count, 1, 0, 1), "a picture the element lets go will not come: " + Counts(count));

  gated.does(Does::kFails);
  Expect(gated.graph.Push(1) == GST_FLOW_ERROR, "an element's failure is its bin's answer");
  Expect(Says(count, 2, 0, 2), "a picture the element fails on will not come: " + Counts(count));

  // What the next element refuses does not come, whatever it refuses it with.
  gated.does(Does::kHandsOn);
  uint64_t refused = 2;
  for (const GstFlowReturn answer : {GST_FLOW_ERROR, GST_FLOW_FLUSHING, GST_FLOW_EOS, GST_FLOW_NOT_NEGOTIATED}) {
    gated.graph.answer = answer;
    Expect(gated.graph.Push(2) == answer, std::string("a refusal is the bin's answer: ") + gst_flow_get_name(answer));
    ++refused;
    Expect(
        Says(count, refused, 0, refused),
        std::string("a picture the next element refuses will not come (") + gst_flow_get_name(answer) +
            "): " + Counts(count));
  }
  // Also where the element hides the refusal: the picture left the bin and was not taken there.
  gated.graph.answer = GST_FLOW_ERROR;
  gated.does(Does::kHidesARefusal);
  Expect(gated.graph.Push(3) == GST_FLOW_OK, "an element that hides a refusal answers that it took the picture");
  Expect(Says(count, 7, 0, 7), "a refused picture will not come, though its push was taken: " + Counts(count));
  // And a picture whose own push fails, though it left the bin and was taken there.
  gated.graph.answer = GST_FLOW_OK;
  gated.does(Does::kFailsBehind);
  Expect(gated.graph.Push(4) == GST_FLOW_ERROR && gated.graph.collected == 1, "the element fails behind its picture");
  Expect(Says(count, 8, 0, 8), "a picture whose push fails counts as one that will not come: " + Counts(count));

  // One picture in and two out is one picture handed on.
  gated.does(Does::kHandsOnTwice);
  Expect(gated.graph.Push(5) == GST_FLOW_OK && gated.graph.collected == 3, "two pictures come out for one");
  Expect(Says(count, 9, 1, 8), "one picture is handed on: " + Counts(count));
  gated.does(Does::kHandsOnAList);
  Expect(gated.graph.Push(6) == GST_FLOW_OK && gated.graph.collected == 5, "a list of two comes out for one");
  Expect(Says(count, 10, 2, 8), "one picture is handed on by a list: " + Counts(count));
  // A list that is refused at its second picture has handed its first on.
  int taken_of_the_list = 0;
  gated.graph.look = [&] { gated.graph.answer = ++taken_of_the_list == 1 ? GST_FLOW_OK : GST_FLOW_ERROR; };
  Expect(gated.graph.Push(7) == GST_FLOW_ERROR && gated.graph.collected == 6, "a list is refused at its second");
  Expect(Says(count, 11, 2, 9), "its picture's own push failed, so it will not come: " + Counts(count));
  gated.graph.look = nullptr;
  gated.graph.answer = GST_FLOW_OK;
}

void TestLists() {
  Gated gated;
  const auto begun = GatedPairs::Begin(gated.graph.bin);
  Expect(begun.ok(), "a count is begun: " + begun.status().ToString());
  if (!begun.ok())
    return;
  const GatedPairs& count = *begun;
  const auto list = [](guint64 first, guint length) {
    GstBufferList* pictures = gst_buffer_list_new();
    for (guint index = 0; index < length; ++index)
      gst_buffer_list_add(pictures, Picture(first + index));
    return pictures;
  };

  // A list is its pictures: the gate drops two of five.
  gated.drops = [](guint64 number) { return number == 1 || number == 4; };
  Expect(gst_pad_push_list(gated.graph.feeder, list(0, 5)) == GST_FLOW_OK, "a list is taken");
  Expect(Says(count, 5, 3, 2), "a list of five of which the gate drops two: " + Counts(count));
  Expect(gated.given() == 3 && gated.graph.collected == 3, "the element was given the three, one by one");

  // A list whose third picture is refused: two came out, and the rest is never given.
  gated.drops = nullptr;
  int reached = 0;
  gated.graph.look = [&] { gated.graph.answer = ++reached == 3 ? GST_FLOW_NOT_NEGOTIATED : GST_FLOW_OK; };
  Expect(
      gst_pad_push_list(gated.graph.feeder, list(10, 5)) == GST_FLOW_NOT_NEGOTIATED,
      "a refusal inside a list is the list's answer");
  Expect(Says(count, 10, 5, 5), "a list of five refused at its third: " + Counts(count));
  Expect(gated.given() == 6 && gated.graph.collected == 5, "the element was given three of it and two came out");
  gated.graph.look = nullptr;
  gated.graph.answer = GST_FLOW_OK;

  // A list of none.
  Expect(gst_pad_push_list(gated.graph.feeder, gst_buffer_list_new()) == GST_FLOW_OK, "a list of none is taken");
  Expect(Says(count, 10, 5, 5), "and counts for nothing: " + Counts(count));
}

void TestWhatStandsInFront() {
  Gated gated;
  GstElement* bin = gated.graph.bin;
  const auto begun = GatedPairs::Begin(bin);
  Expect(begun.ok(), "a count is begun: " + begun.status().ToString());
  if (!begun.ok())
    return;
  const GatedPairs& count = *begun;
  GstPad* sink = gst_element_get_static_pad(bin, "sink");
  GstPad* source = gst_element_get_static_pad(bin, "src");
  const GstPadProbeCallback drop = +[](GstPad*, GstPadProbeInfo*, gpointer) { return GST_PAD_PROBE_DROP; };

  // A probe at the bin's own pad `sink` that drops a picture keeps it from being taken: the reason a gate
  // stands behind that pad.
  gulong probe = gst_pad_add_probe(sink, GST_PAD_PROBE_TYPE_BUFFER, drop, nullptr, nullptr);
  Expect(gated.graph.Push(0) == GST_FLOW_OK, "a picture a probe at the bin's own pad sink drops");
  Expect(Says(count, 0, 0, 0), "is not taken: " + Counts(count));
  gst_pad_remove_probe(sink, probe);

  // A pad that turns a picture away has not taken it.
  gst_pad_send_event(sink, gst_event_new_flush_start());
  Expect(gated.graph.Push(1) == GST_FLOW_FLUSHING, "a pad that is flushing turns a picture away");
  Expect(Says(count, 0, 0, 0), "and the picture is not taken: " + Counts(count));
  gst_pad_send_event(sink, gst_event_new_flush_stop(TRUE));
  GstSegment segment;
  gst_segment_init(&segment, GST_FORMAT_TIME);
  gst_pad_push_event(gated.graph.feeder, gst_event_new_segment(&segment));

  // A probe at the bin's own pad `src` that drops a picture: the picture has left the element.
  probe = gst_pad_add_probe(source, GST_PAD_PROBE_TYPE_BUFFER, drop, nullptr, nullptr);
  Expect(gated.graph.Push(2) == GST_FLOW_OK && gated.graph.collected == 0, "a probe at the bin's own pad src drops");
  Expect(Says(count, 1, 1, 0), "what a probe at the bin's own pad src drops counts as handed on: " + Counts(count));
  gst_pad_remove_probe(source, probe);
  gst_object_unref(sink);
  gst_object_unref(source);
}

void TestTwoBins() {
  Gated first("first");
  Gated second("second");
  const auto one = GatedPairs::Begin(first.graph.bin);
  const auto other = GatedPairs::Begin(second.graph.bin);
  Expect(one.ok() && other.ok(), "a count is begun at each of two bins");
  if (!one.ok() || !other.ok())
    return;
  first.drops = [](guint64) { return true; };
  first.graph.Push(0);
  second.graph.Push(0);
  second.graph.Push(1);
  first.graph.Push(1);
  first.graph.Push(2);
  Expect(Says(*one, 3, 0, 3), "the first bin's count is its own: " + Counts(*one));
  Expect(Says(*other, 2, 2, 0), "the second bin's count is its own: " + Counts(*other));
}

// A count is read while pictures are settled: what is read never says more pictures not to come than were
// taken, never fewer than before, and never more inside than the one picture of the one thread that pushes.
void TestAReader() {
  Gated gated;
  const auto begun = GatedPairs::Begin(gated.graph.bin);
  Expect(begun.ok(), "a count is begun: " + begun.status().ToString());
  if (!begun.ok())
    return;
  const GatedPairs count = *begun;
  gated.drops = [](guint64 number) { return number % 3 != 0; };
  std::atomic<bool> done{false};
  std::atomic<int> wrong{0};
  uint64_t looks = 0;
  std::thread reader([&] {
    uint64_t last = 0;
    while (!done) {
      const uint64_t not_handed_on = count.NotHandedOn();
      if (count.Inside() > 1 || not_handed_on < last || not_handed_on > count.Taken())
        ++wrong;
      last = not_handed_on;
      ++looks;
    }
  });
  constexpr guint64 kPictures = 30000;
  for (guint64 number = 0; number < kPictures; ++number)
    gated.graph.Push(number);
  done = true;
  reader.join();
  Expect(wrong == 0, "a reader beside the pushing thread reads no count that cannot be: " + std::to_string(wrong));
  Expect(looks > 0, "the reader looked");
  Expect(
      Says(count, kPictures, kPictures / 3, kPictures - kPictures / 3), "every picture is settled: " + Counts(count));
}

void TestWhatIsRefused() {
  const auto begun_at = [](GstElement* bin) { return GatedPairs::Begin(bin).status(); };
  const std::string cannot = "The pairs of counted cannot be counted: ";
  Expect(
      Is(begun_at(nullptr), absl::StatusCode::kInvalidArgument, "The pairs of no bin cannot be counted"),
      "no bin: " + begun_at(nullptr).ToString());
  Expect(!GatedPairs::Of(nullptr).has_value(), "no bin has no count");

  const auto ghost = [](GstElement* bin, const char* name, GstElement* inside, const char* of) {
    GstPad* pad = gst_element_get_static_pad(inside, of);
    gst_element_add_pad(bin, gst_ghost_pad_new(name, pad));
    gst_object_unref(pad);
  };
  struct Row {
    std::string what;
    std::function<void(GstElement* bin, GstElement* inside)> pads;
    std::string refusal;
  };
  const std::vector<Row> rows = {
      {"a bin without pads", [](GstElement*, GstElement*) {}, "it has no pad sink"},
      {"a bin with a pad sink alone",
       [&](GstElement* bin, GstElement* inside) { ghost(bin, "sink", inside, "sink"); },
       "it has no pad src"},
      {"a bin with a pad src alone",
       [&](GstElement* bin, GstElement* inside) { ghost(bin, "src", inside, "src"); },
       "it has no pad sink"},
      {"a bin whose pad sink is no ghost pad",
       [&](GstElement* bin, GstElement* inside) {
         gst_element_add_pad(bin, gst_pad_new("sink", GST_PAD_SINK));
         ghost(bin, "src", inside, "src");
       },
       "its pad sink is no ghost pad"},
      {"a bin whose pad src is no ghost pad",
       [&](GstElement* bin, GstElement* inside) {
         ghost(bin, "sink", inside, "sink");
         gst_element_add_pad(bin, gst_pad_new("src", GST_PAD_SRC));
       },
       "its pad src is no ghost pad"},
      {"a bin whose pad sink hands pictures on",
       [&](GstElement* bin, GstElement* inside) {
         ghost(bin, "sink", inside, "src");
         gst_element_add_pad(bin, gst_ghost_pad_new_no_target("src", GST_PAD_SRC));
       },
       "its pad sink takes no pictures"},
      {"a bin whose pad src takes pictures",
       [&](GstElement* bin, GstElement* inside) {
         ghost(bin, "src", inside, "sink");
         gst_element_add_pad(bin, gst_ghost_pad_new_no_target("sink", GST_PAD_SINK));
       },
       "its pad src hands on no pictures"},
      {"a bin whose pad sink has a chain function of somebody's",
       [&](GstElement* bin, GstElement* inside) {
         ghost(bin, "sink", inside, "sink");
         ghost(bin, "src", inside, "src");
         GstPad* sink = gst_element_get_static_pad(bin, "sink");
         gst_pad_set_chain_function(
             sink, +[](GstPad* pad, GstObject* parent, GstBuffer* picture) {
               return gst_proxy_pad_chain_default(pad, parent, picture);
             });
         gst_object_unref(sink);
       },
       "its pad sink has other chain functions than a ghost pad's own"},
      {"a bin whose pad sink has a list function of somebody's",
       [&](GstElement* bin, GstElement* inside) {
         ghost(bin, "sink", inside, "sink");
         ghost(bin, "src", inside, "src");
         GstPad* sink = gst_element_get_static_pad(bin, "sink");
         gst_pad_set_chain_list_function(
             sink, +[](GstPad* pad, GstObject* parent, GstBufferList* list) {
               return gst_proxy_pad_chain_list_default(pad, parent, list);
             });
         gst_object_unref(sink);
       },
       "its pad sink has other chain functions than a ghost pad's own"},
      {"a bin whose pad src has a chain function of somebody's inside",
       [&](GstElement* bin, GstElement* inside) {
         ghost(bin, "sink", inside, "sink");
         ghost(bin, "src", inside, "src");
         GstPad* source = gst_element_get_static_pad(bin, "src");
         GstPad* inner = GST_PAD(gst_proxy_pad_get_internal(GST_PROXY_PAD(source)));
         gst_pad_set_chain_function(
             inner, +[](GstPad* pad, GstObject* parent, GstBuffer* picture) {
               return gst_proxy_pad_chain_default(pad, parent, picture);
             });
         gst_object_unref(inner);
         gst_object_unref(source);
       },
       "its pad src has other chain functions than a ghost pad's own"},
  };
  for (const Row& row : rows) {
    GstElement* inside = GST_ELEMENT(NewStandIn());
    GstElement* bin = GST_ELEMENT(gst_object_ref_sink(gst_bin_new("counted")));
    gst_bin_add(GST_BIN(bin), inside);
    row.pads(bin, inside);
    // What the bin's pads are given pictures with, before and after.
    const auto functions = [&] {
      std::vector<Functions> found;
      for (const char* name : {"sink", "src"}) {
        GstPad* pad = gst_element_get_static_pad(bin, name);
        if (!pad)
          continue;
        found.push_back(FunctionsOf(pad));
        if (GST_IS_GHOST_PAD(pad)) {
          GstPad* inner = GST_PAD(gst_proxy_pad_get_internal(GST_PROXY_PAD(pad)));
          found.push_back(FunctionsOf(inner));
          gst_object_unref(inner);
        }
        gst_object_unref(pad);
      }
      return found;
    };
    const std::vector<Functions> before = functions();
    const absl::Status refused = begun_at(bin);
    Expect(
        Is(refused, absl::StatusCode::kFailedPrecondition, cannot + row.refusal),
        row.what + " is refused: " + refused.ToString());
    Expect(!GatedPairs::Of(bin).has_value(), row.what + ": no count is begun");
    Expect(functions() == before, row.what + ": its pads' functions are as they were");
    gst_object_unref(bin);
  }
}

// The detector's bin as the sides' builder makes it, around a detector that is kept from one pipeline to
// the next: the count is the bin's, and the kept detector comes into its next bin without one.
void TestAKeptDetectorHousedTwice(const fs::path& scratch) {
  using hm::application::amd::BuildDetectorBin;
  using hm::application::amd::DetectorMaker;
  using hm::application::amd::DetectorRequest;
  using hm::application::amd::DetectorRequestOfConfig;
  using hm::application::amd::KeepDetector;
  using hm::application::amd::ReleaseDetector;

  fs::create_directories(scratch);
  const std::string file = (scratch / "detector.yaml").string();
  std::ofstream(file) << "property: {}\n";
  NvDsGieConfig config{};
  config.config_file_path = const_cast<gchar*>(file.c_str());
  config.interval = 0;
  config.is_interval_set = TRUE;
  config.unique_id = 1;
  config.is_unique_id_set = TRUE;
  const auto request = DetectorRequestOfConfig(config);
  Expect(request.ok(), "the detector's section reads: " + request.status().ToString());
  if (!request.ok())
    return;
  int made = 0;
  const DetectorMaker make = [&](const DetectorRequest&) -> absl::StatusOr<GstElement*> {
    ++made;
    return absl::InternalError("no detector is made in this test");
  };

  ReleaseDetector();
  StandIn* kept = NewStandIn();
  KeepDetector(*request, GST_ELEMENT(kept));
  // What the kept element's own pads have, which the count leaves alone.
  struct Pads {
    Functions sink;
    Functions source;
    int sink_probes;
    int source_probes;
    bool operator==(const Pads& other) const {
      return sink == other.sink && source == other.source && sink_probes == other.sink_probes &&
          source_probes == other.source_probes;
    }
  };
  const auto element_pads = [&] {
    return Pads{
        FunctionsOf(kept->sink),
        FunctionsOf(kept->source),
        GST_PAD(kept->sink)->num_probes,
        GST_PAD(kept->source)->num_probes};
  };

  NvDsPrimaryGieBin first{};
  absl::Status built = BuildDetectorBin(&config, make, &first);
  Expect(
      built.ok() && made == 0 && first.primary_gie == GST_ELEMENT(kept),
      "the kept detector is housed: " + built.ToString());
  if (!built.ok())
    return;
  const Pads housed = element_pads();
  std::optional<GatedPairs> old;
  {
    Graph graph(first.bin);
    const auto begun = GatedPairs::Begin(first.bin);
    Expect(begun.ok(), "a count is begun at the detector's bin as its builder makes it: " + begun.status().ToString());
    if (!begun.ok())
      return;
    old = *begun;
    Expect(element_pads() == housed, "the count puts nothing on the detector's own pads");
    gulong gate = gst_pad_add_probe(
        kept->sink,
        GST_PAD_PROBE_TYPE_BUFFER,
        +[](GstPad*, GstPadProbeInfo* info, gpointer) {
          return GST_BUFFER_OFFSET(GST_PAD_PROBE_INFO_BUFFER(info)) % 2 ? GST_PAD_PROBE_DROP : GST_PAD_PROBE_OK;
        },
        nullptr,
        nullptr);
    for (guint64 number = 0; number < 6; ++number)
      graph.Push(number);
    gst_pad_remove_probe(kept->sink, gate);
    Expect(Says(*old, 6, 3, 3) && graph.collected == 3, "the bin's pictures are counted: " + Counts(*old));
    // The pipeline is destroyed: the graph lets go of the bin, and the slot still has the detector.
  }
  Expect(
      GST_OBJECT_PARENT(kept) == nullptr && element_pads() == housed,
      "the kept detector outlives its bin with its pads as they were");
  Expect(Says(*old, 6, 3, 3), "a copy of the count answers after its bin: " + Counts(*old));

  // The pipeline is built again: the same element in a new bin, which nobody counts at.
  NvDsPrimaryGieBin second{};
  built = BuildDetectorBin(&config, make, &second);
  Expect(
      built.ok() && made == 0 && second.primary_gie == GST_ELEMENT(kept),
      "the kept detector is housed again: " + built.ToString());
  if (!built.ok())
    return;
  {
    Graph graph(second.bin);
    Expect(!GatedPairs::Of(second.bin).has_value() && Uncounted(second.bin), "its next bin has no count");
    Expect(graph.Push(0) == GST_FLOW_OK && graph.collected == 1, "a picture passes the next bin");
    Expect(Says(*old, 6, 3, 3), "and the first bin's count is as it was: " + Counts(*old));
    const auto begun = GatedPairs::Begin(second.bin);
    Expect(begun.ok() && Says(*begun, 0, 0, 0), "a count begun at the next bin begins at nought");
    graph.Push(1);
    Expect(begun.ok() && Says(*begun, 1, 1, 0) && Says(*old, 6, 3, 3), "and is its own");
  }
  ReleaseDetector();
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  g_log_set_default_handler(
      [](const gchar* domain, GLogLevelFlags level, const gchar* message, gpointer) {
        if (level & (G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_ERROR)) {
          ++complaints;
          std::cerr << "COMPLAINT: " << (domain ? domain : "") << ": " << message << std::endl;
        }
      },
      nullptr);
  const char* tmp = std::getenv("TEST_TMPDIR");
  const fs::path scratch = fs::path(tmp && *tmp ? tmp : "/tmp") / ("amd-gated-pairs-" + std::to_string(getpid()));
  fs::remove_all(scratch);
  TestACountIsBegun();
  TestTheGate();
  TestWhatIsNotHandedOn();
  TestLists();
  TestWhatStandsInFront();
  TestTwoBins();
  TestAReader();
  TestWhatIsRefused();
  TestAKeptDetectorHousedTwice(scratch);
  Expect(complaints == 0, "GLib and GStreamer complained of nothing: " + std::to_string(complaints));
  fs::remove_all(scratch);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
