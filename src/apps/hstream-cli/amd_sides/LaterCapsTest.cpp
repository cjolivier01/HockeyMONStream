// A batch demux's later caps, handed on to its source pads (LaterCaps.h): the batch demux itself, given
// events alone. What the demux makes of a caps event behind its `update-caps` event by itself, which is
// nothing, is held first: the hand-on stands on it. Then the hand-on: the pad's own caps at the later size,
// which are another text than the later event's; a size that differs in one dimension; a hand-on that cannot
// be placed, which says one line. Then the two functions Stitched's channel sizes a caps event with: the
// size a pad's caps name, and a caps event at another size. No picture and no device.
// docs/gpu-backend-one-application-plan.md, unit 30m.
#include <gst/gst.h>

#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include <gst-nvevent.h>

#include "hstream/src/apps/apps-common/HStreamBatchDemux.h"
#include "src/apps/hstream-cli/amd_sides/LaterCaps.h"

namespace {
using hm::application::amd::CapsEventAtSize;
using hm::application::amd::HandOnLaterCaps;
using hm::application::amd::SizeSaidAt;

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

// The cameras' size, which a stitcher that starts without its maps says first, and two canvases.
constexpr int kCameraWidth = 7680, kCameraHeight = 4320;
constexpr int kCanvasWidth = 1926, kCanvasHeight = 614;
constexpr int kOtherWidth = 2048, kOtherHeight = 652;

std::string Size(int width, int height) {
  return std::to_string(width) + "x" + std::to_string(height);
}

// A picture's caps as a stitcher says them, at a size: a batch of one picture, or of `batch`; and with one
// more field, named `with`, where the caller has one.
GstCaps* Picture(int width, int height, unsigned batch = 1, const char* with = nullptr) {
  GstStructure* fields = gst_structure_new(
      "video/x-raw",
      "format",
      G_TYPE_STRING,
      "RGBA",
      "width",
      G_TYPE_INT,
      width,
      "height",
      G_TYPE_INT,
      height,
      "framerate",
      GST_TYPE_FRACTION,
      60000,
      1001,
      "batch-size",
      G_TYPE_UINT,
      batch,
      nullptr);
  if (with)
    gst_structure_set(fields, with, G_TYPE_STRING, "progressive", nullptr);
  return gst_caps_new_full(fields, nullptr);
}

GstCaps* Nvmm(GstCaps* caps) {
  gst_caps_set_features(caps, 0, gst_caps_features_from_string("memory:NVMM"));
  return caps;
}

// The caps events a source pad was sent, each as its size, in their order.
GstPadProbeReturn Said(GstPad*, GstPadProbeInfo* info, gpointer data) {
  GstEvent* event = GST_PAD_PROBE_INFO_EVENT(info);
  if (GST_EVENT_TYPE(event) == GST_EVENT_CAPS) {
    GstCaps* caps = nullptr;
    gst_event_parse_caps(event, &caps);
    const GstStructure* fields = gst_caps_get_structure(caps, 0);
    int width = 0, height = 0;
    gst_structure_get_int(fields, "width", &width);
    gst_structure_get_int(fields, "height", &height);
    static_cast<std::vector<std::string>*>(data)->push_back(Size(width, height));
  }
  return GST_PAD_PROBE_OK;
}

// The batch demux with `pads` source pads, each before a sink that takes anything, in a pipeline that
// plays; and what each source pad was sent.
struct Graph {
  GstElement* pipeline = nullptr;
  GstElement* demux = nullptr;
  GstPad* sink = nullptr;
  std::vector<GstPad*> sources;
  std::vector<std::vector<std::string>> said;

  explicit Graph(unsigned pads) : said(pads) {
    pipeline = gst_pipeline_new(nullptr);
    demux = gst_element_factory_make("hstreambatchdemux", nullptr);
    Expect(pipeline && demux, "the batch demux is made");
    if (!pipeline || !demux)
      std::exit(1);
    gst_bin_add(GST_BIN(pipeline), demux);
    sink = gst_element_get_static_pad(demux, "sink");
    for (unsigned pad = 0; pad < pads; ++pad) {
      GstPad* source = gst_element_request_pad_simple(demux, ("src_" + std::to_string(pad)).c_str());
      GstElement* taker = gst_element_factory_make("fakesink", nullptr);
      Expect(source && taker, "a source pad of the demux, and a sink behind it");
      if (!source || !taker)
        std::exit(1);
      g_object_set(taker, "async", FALSE, "sync", FALSE, nullptr);
      gst_bin_add(GST_BIN(pipeline), taker);
      GstPad* into = gst_element_get_static_pad(taker, "sink");
      Expect(gst_pad_link(source, into) == GST_PAD_LINK_OK, "the source pad is linked");
      gst_object_unref(into);
      gst_pad_add_probe(source, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, Said, &said[pad], nullptr);
      sources.push_back(source);
    }
    Expect(
        gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "the pipeline plays");
    Expect(gst_pad_send_event(sink, gst_event_new_stream_start("a-stitched-stream")), "the stream starts");
  }

  ~Graph() {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    for (GstPad* source : sources) {
      gst_element_release_request_pad(demux, source);
      gst_object_unref(source);
    }
    gst_object_unref(sink);
    gst_object_unref(pipeline);
  }

  // A caps event of a size comes to the demux's pad `sink`.
  bool Caps(int width, int height, unsigned batch = 1, const char* with = nullptr) {
    GstCaps* caps = Nvmm(Picture(width, height, batch, with));
    const bool taken = gst_pad_send_event(sink, gst_event_new_caps(caps));
    gst_caps_unref(caps);
    return taken;
  }

  // The mux's `update-caps` event for a camera's stream: it names the camera's size.
  bool UpdateCaps(unsigned stream) {
    GstCaps* camera = Picture(kCameraWidth, kCameraHeight);
    std::string name = "camera-" + std::to_string(stream);
    GstEvent* event = gst_nvevent_new_update_caps(
        stream, kCameraWidth, kCameraHeight, gst_caps_get_structure(camera, 0), name.data(), FALSE);
    gst_caps_unref(camera);
    return gst_pad_send_event(sink, event);
  }

  // The size a source pad's caps name now, or `none`.
  std::string Has(unsigned pad) const {
    GstCaps* caps = gst_pad_get_current_caps(sources[pad]);
    if (!caps)
      return "none";
    const GstStructure* fields = gst_caps_get_structure(caps, 0);
    int width = 0, height = 0;
    gst_structure_get_int(fields, "width", &width);
    gst_structure_get_int(fields, "height", &height);
    gst_caps_unref(caps);
    return Size(width, height);
  }
};

std::string Joined(const std::vector<std::string>& said) {
  std::string joined;
  for (const std::string& one : said)
    joined += (joined.empty() ? "" : " ") + one;
  return joined.empty() ? "nothing" : joined;
}

const std::string kCamera = Size(kCameraWidth, kCameraHeight);
const std::string kCanvas = Size(kCanvasWidth, kCanvasHeight);
const std::string kOther = Size(kOtherWidth, kOtherHeight);

// The demux by itself: a source pad's caps are made at the `update-caps` event, at the size of the sink
// caps it holds then, and a caps event behind that makes nothing. The hand-on stands on this: a pin whose
// demux makes source caps of a later caps event by itself fails here, and the hand-on goes then.
void TestTheDemuxByItself() {
  Graph graph(1);
  Expect(graph.Caps(kCameraWidth, kCameraHeight), "the demux takes the stitcher's first caps");
  Expect(graph.Has(0) == "none", "a caps event makes no source caps: " + graph.Has(0));
  Expect(graph.UpdateCaps(0), "the demux takes the mux's update-caps event");
  Expect(
      Joined(graph.said[0]) == kCamera && graph.Has(0) == kCamera,
      "the source pad's caps are made at the update-caps event, at the sink caps' size: " + Joined(graph.said[0]));
  Expect(graph.Caps(kCanvasWidth, kCanvasHeight), "the demux takes the stitcher's second caps");
  Expect(
      Joined(graph.said[0]) == kCamera && graph.Has(0) == kCamera,
      "and by itself it makes nothing of them: the source pad keeps the first size: " + Joined(graph.said[0]));
}

// Handed on: the second caps event reaches the source pad, as the pad's own caps at the new size. The two
// caps events are two texts beyond their sizes, as they are in the application: both say a batch of four,
// where the demux writes a batch of one into the caps it makes, and each has a field the other has not. So
// the pad's own caps at the new size are another text than the second event's own caps, and the row tells
// which of the two was pushed.
void TestHandedOn() {
  Graph graph(1);
  Expect(HandOnLaterCaps(graph.demux), "the hand-on is placed");
  Expect(
      graph.Caps(kCameraWidth, kCameraHeight, 4, "interlace-mode") && graph.UpdateCaps(0),
      "the first caps and the update-caps event");
  Expect(Joined(graph.said[0]) == kCamera, "the first caps are the demux's own: " + Joined(graph.said[0]));
  GstCaps* first = gst_pad_get_current_caps(graph.sources[0]);
  Expect(graph.Caps(kCanvasWidth, kCanvasHeight, 4, "colorimetry"), "the second caps are taken");
  Expect(
      Joined(graph.said[0]) == kCamera + " " + kCanvas && graph.Has(0) == kCanvas,
      "the source pad is sent caps at the canvas's size: " + Joined(graph.said[0]));
  // Everything but the size is the pad's own: what the demux made of the first.
  GstCaps* second = gst_pad_get_current_caps(graph.sources[0]);
  if (first && second) {
    GstCaps* expected = gst_caps_copy(first);
    gst_caps_set_simple(expected, "width", G_TYPE_INT, kCanvasWidth, "height", G_TYPE_INT, kCanvasHeight, nullptr);
    gchar* text = gst_caps_to_string(second);
    Expect(
        gst_caps_is_strictly_equal(expected, second),
        std::string("the caps are the pad's own at that size: ") + text);
    // And so not the second event's: the pad's batch is the demux's one, it has the first caps' field and
    // not the second's.
    const GstStructure* fields = gst_caps_get_structure(second, 0);
    guint batch = 0;
    Expect(
        gst_structure_get_uint(fields, "batch-size", &batch) && batch == 1 &&
            gst_structure_has_field(fields, "interlace-mode") && !gst_structure_has_field(fields, "colorimetry"),
        std::string("the caps are not the second event's own: ") + text);
    GstCaps* events = Nvmm(Picture(kCanvasWidth, kCanvasHeight, 4, "colorimetry"));
    Expect(!gst_caps_is_equal(events, second), std::string("nor equal to them: ") + text);
    gst_caps_unref(events);
    g_free(text);
    gst_caps_unref(expected);
  } else {
    Expect(false, "the source pad has caps before and after");
  }
  if (first)
    gst_caps_unref(first);
  if (second)
    gst_caps_unref(second);
  // The same size again changes nothing; another size is handed on again.
  Expect(graph.Caps(kCanvasWidth, kCanvasHeight), "caps of the same size are taken");
  Expect(
      Joined(graph.said[0]) == kCamera + " " + kCanvas,
      "caps of the size the source pad has are not handed on: " + Joined(graph.said[0]));
  Expect(graph.Caps(kOtherWidth, kOtherHeight), "caps of a third size are taken");
  Expect(
      Joined(graph.said[0]) == kCamera + " " + kCanvas + " " + kOther && graph.Has(0) == kOther,
      "a third size is handed on: " + Joined(graph.said[0]));
  // The demux keeps the last caps it was sent: an update-caps event behind them makes the pad's caps at
  // that size, as it does at a seek's new source.
  Expect(graph.UpdateCaps(0), "a second update-caps event is taken");
  Expect(graph.Has(0) == kOther, "the demux makes its caps at the size it holds: " + graph.Has(0));
}

// A later size that differs from the pad's in one dimension is another size: in its height alone, as a
// canvas as wide as the cameras' picture has it, and in its width alone.
void TestOneDimension() {
  const std::string lower = Size(kCameraWidth, kCanvasHeight), narrower = Size(kCanvasWidth, kCanvasHeight);
  Graph graph(1);
  Expect(HandOnLaterCaps(graph.demux), "the hand-on is placed");
  Expect(graph.Caps(kCameraWidth, kCameraHeight) && graph.UpdateCaps(0), "the first caps and the update-caps event");
  Expect(graph.Caps(kCameraWidth, kCanvasHeight), "caps of the same width and another height are taken");
  Expect(
      Joined(graph.said[0]) == kCamera + " " + lower && graph.Has(0) == lower,
      "a size of another height alone is handed on: " + Joined(graph.said[0]));
  Expect(graph.Caps(kCanvasWidth, kCanvasHeight), "caps of the same height and another width are taken");
  Expect(
      Joined(graph.said[0]) == kCamera + " " + lower + " " + narrower && graph.Has(0) == narrower,
      "a size of another width alone is handed on: " + Joined(graph.said[0]));
}

// Before the `update-caps` event no source pad has caps: nothing is handed on, and the demux makes the
// pad's caps at the size it holds when that event comes.
void TestBeforeTheUpdate() {
  Graph graph(1);
  Expect(HandOnLaterCaps(graph.demux), "the hand-on is placed");
  Expect(
      graph.Caps(kCameraWidth, kCameraHeight) && graph.Caps(kCanvasWidth, kCanvasHeight),
      "two caps events before the update-caps event");
  Expect(Joined(graph.said[0]) == "nothing", "nothing is handed on to a pad without caps: " + Joined(graph.said[0]));
  Expect(graph.UpdateCaps(0), "the update-caps event is taken");
  Expect(
      Joined(graph.said[0]) == kCanvas && graph.Has(0) == kCanvas,
      "the demux makes the caps once, at the canvas's size: " + Joined(graph.said[0]));
}

// Two source pads: each that has caps is handed the new size; one that has none is left to the demux.
void TestTwoPads() {
  Graph graph(2);
  Expect(HandOnLaterCaps(graph.demux), "the hand-on is placed");
  Expect(graph.Caps(kCameraWidth, kCameraHeight) && graph.UpdateCaps(0), "the first caps, and one stream's update");
  Expect(graph.Has(0) == kCamera && graph.Has(1) == "none", "one pad has caps: " + graph.Has(0) + ", " + graph.Has(1));
  Expect(graph.Caps(kCanvasWidth, kCanvasHeight), "the second caps are taken");
  Expect(
      Joined(graph.said[0]) == kCamera + " " + kCanvas && Joined(graph.said[1]) == "nothing",
      "the pad with caps is handed the size, the other nothing: " + Joined(graph.said[0]) + "; " +
          Joined(graph.said[1]));
  Expect(graph.UpdateCaps(1), "the other stream's update is taken");
  Expect(
      Joined(graph.said[1]) == kCanvas && graph.Has(1) == kCanvas,
      "the demux makes the other pad's caps at the size it holds: " + Joined(graph.said[1]));
  Expect(graph.Caps(kOtherWidth, kOtherHeight), "caps of a third size are taken");
  Expect(
      graph.Has(0) == kOther && graph.Has(1) == kOther && graph.said[0].size() == 3 && graph.said[1].size() == 2,
      "both pads are handed the third size: " + Joined(graph.said[0]) + "; " + Joined(graph.said[1]));
}

// What is no caps event of a picture's size changes nothing, and nothing is placed where there is no pad.
void TestNothingToHandOn() {
  // A hand-on that cannot be placed says one line, on the error stream: nobody reads its answer.
  static std::string said;
  g_set_printerr_handler(+[](const gchar* text) { said += text; });
  Expect(!HandOnLaterCaps(nullptr), "no element: nothing is placed");
  Expect(
      said == "A batch demux's later caps cannot be handed on: there is no demux\n",
      "and that is said in one line: " + said);
  said.clear();
  GstElement* source = gst_element_factory_make("fakesrc", nullptr);
  Expect(source && !HandOnLaterCaps(source), "an element without a pad `sink`: nothing is placed");
  Expect(
      said == "A batch demux's later caps cannot be handed on: the demux has no pad named sink\n",
      "and that is said in one line: " + said);
  said.clear();
  if (source)
    gst_object_unref(gst_object_ref_sink(source));
  Graph graph(1);
  Expect(HandOnLaterCaps(graph.demux), "the hand-on is placed");
  Expect(said.empty(), "a hand-on that is placed says nothing: " + said);
  g_set_printerr_handler(nullptr);
  Expect(graph.Caps(kCameraWidth, kCameraHeight) && graph.UpdateCaps(0), "the first caps and the update-caps event");
  gst_pad_send_event(graph.sink, gst_event_new_tag(gst_tag_list_new_empty()));
  Expect(
      Joined(graph.said[0]) == kCamera,
      "an event that is no caps is not handed on as caps: " + Joined(graph.said[0]));
  // The hand-on placed twice hands on once: the second finds the pad at the size already.
  Expect(HandOnLaterCaps(graph.demux), "the hand-on is placed a second time");
  Expect(graph.Caps(kCanvasWidth, kCanvasHeight), "the second caps are taken");
  Expect(
      Joined(graph.said[0]) == kCamera + " " + kCanvas,
      "placed twice, the size is handed on once: " + Joined(graph.said[0]));
}
} // namespace

// The size a pad's caps name now, which Stitched's channel asks of the stitcher's source pad: none before
// the pad has said caps, the size of the caps it said last from then on, and none for caps without a size.
void TestTheSizeAPadSays() {
  int width = 11, height = 12;
  Expect(!SizeSaidAt(nullptr, &width, &height) && width == 11 && height == 12, "no pad says no size");
  GstPad* pad = gst_pad_new("src", GST_PAD_SRC);
  gst_pad_set_active(pad, TRUE);
  Expect(
      !SizeSaidAt(pad, &width, &height) && width == 11 && height == 12,
      "a pad that has said no caps yet says no size, and the numbers stand");
  const auto say = [&](GstCaps* caps) {
    const bool kept = gst_pad_store_sticky_event(pad, gst_event_new_caps(caps)) == GST_FLOW_OK;
    gst_caps_unref(caps);
    return kept;
  };
  Expect(gst_pad_store_sticky_event(pad, gst_event_new_stream_start("a-stitcher")) == GST_FLOW_OK, "the start");
  Expect(say(Nvmm(Picture(kCameraWidth, kCameraHeight))), "the pad says the cameras' size");
  Expect(
      SizeSaidAt(pad, &width, &height) && Size(width, height) == Size(kCameraWidth, kCameraHeight),
      "the size of the caps it said: " + Size(width, height));
  Expect(say(Nvmm(Picture(kCanvasWidth, kCanvasHeight))), "the pad says the canvas's size");
  Expect(
      SizeSaidAt(pad, &width, &height) && Size(width, height) == Size(kCanvasWidth, kCanvasHeight),
      "the size of the caps it said last: " + Size(width, height));
  Expect(say(gst_caps_new_empty_simple("audio/x-raw")), "the pad says caps without a size");
  Expect(
      !SizeSaidAt(pad, &width, &height) && Size(width, height) == Size(kCanvasWidth, kCanvasHeight),
      "caps without a size say none, and the numbers stand");
  gst_object_unref(pad);
}

// A caps event at another size: the event's own caps with the size replaced and nothing else, under the
// event's number; nothing for an event that is no caps event, for caps without a size, for no size, and
// for the size the event has.
void TestACapsEventAtAnotherSize() {
  GstCaps* said = Nvmm(Picture(kCameraWidth, kCameraHeight));
  GstEvent* event = gst_event_new_caps(said);
  GstEvent* sized = CapsEventAtSize(event, kCanvasWidth, kCanvasHeight);
  Expect(sized != nullptr && sized != event, "an event of another size is made");
  if (sized) {
    GstCaps* has = nullptr;
    gst_event_parse_caps(sized, &has);
    GstCaps* expected = Nvmm(Picture(kCanvasWidth, kCanvasHeight));
    gchar* text = gst_caps_to_string(has);
    Expect(gst_caps_is_equal(has, expected), std::string("the event's own caps at the size asked for: ") + text);
    g_free(text);
    gst_caps_unref(expected);
    Expect(gst_event_get_seqnum(sized) == gst_event_get_seqnum(event), "under the event's number");
    gst_event_unref(sized);
  }
  GstCaps* still = nullptr;
  gst_event_parse_caps(event, &still);
  Expect(gst_caps_is_equal(still, said), "the event it was made from is as it was");
  Expect(CapsEventAtSize(event, kCameraWidth, kCameraHeight) == nullptr, "nothing for the size the event has");
  // A size that differs from the event's in one dimension is another size.
  for (const auto& [width, height] :
       {std::pair<int, int>{kCameraWidth, kCanvasHeight}, std::pair<int, int>{kCanvasWidth, kCameraHeight}}) {
    GstEvent* other = CapsEventAtSize(event, width, height);
    Expect(other != nullptr, "an event is made for a size of one other dimension: " + Size(width, height));
    if (other) {
      GstCaps* has = nullptr;
      gst_event_parse_caps(other, &has);
      int has_width = 0, has_height = 0;
      gst_structure_get_int(gst_caps_get_structure(has, 0), "width", &has_width);
      gst_structure_get_int(gst_caps_get_structure(has, 0), "height", &has_height);
      Expect(
          has_width == width && has_height == height,
          "at that size: " + Size(has_width, has_height) + " for " + Size(width, height));
      gst_event_unref(other);
    }
  }
  Expect(
      CapsEventAtSize(event, 0, kCanvasHeight) == nullptr && CapsEventAtSize(event, kCanvasWidth, -1) == nullptr,
      "nothing for a size that is none");
  Expect(CapsEventAtSize(nullptr, kCanvasWidth, kCanvasHeight) == nullptr, "nothing for no event");
  gst_event_unref(event);
  gst_caps_unref(said);
  GstEvent* start = gst_event_new_stream_start("a-stream");
  Expect(CapsEventAtSize(start, kCanvasWidth, kCanvasHeight) == nullptr, "nothing for an event that is no caps event");
  gst_event_unref(start);
  GstCaps* sound = gst_caps_new_empty_simple("audio/x-raw");
  GstEvent* unsized = gst_event_new_caps(sound);
  gst_caps_unref(sound);
  Expect(CapsEventAtSize(unsized, kCanvasWidth, kCanvasHeight) == nullptr, "nothing for caps that name no size");
  gst_event_unref(unsized);
}

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  // A critical or a warning of GLib's or of GStreamer's ends this test: an event pushed on a pad that is none
  // says a critical and nothing else, and a sticky event out of its order a warning.
  g_log_set_always_fatal(
      static_cast<GLogLevelFlags>(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING));
  Expect(register_hstream_batch_demux(), "the batch demux is registered");
  TestTheDemuxByItself();
  TestHandedOn();
  TestOneDimension();
  TestBeforeTheUpdate();
  TestTwoPads();
  TestNothingToHandOn();
  TestTheSizeAPadSays();
  TestACapsEventAtAnotherSize();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
