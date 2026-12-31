// The stereo source element (VaStereoSourceElement.h), as far as it goes without a device: what it is
// made from and refuses, what it answers before it starts, that an element that never started is
// finished, interrupted and dropped at once, and what an element that never ran leaves, takes and gives
// back of a lent reader. What it plays, and a reader that is lent, is va_stereo_source_element_graph_test's.
#include "hstream/src/libs/program/VaStereoSourceElement.h"

#include <chrono>
#include <iostream>
#include <string>

#include "hstream/src/apps/apps-common/HStreamLosslessMux.h"

namespace {
using hm::program::VaStereoLentReader;
using hm::program::VaStereoPairLimit;
using hm::program::VaStereoSourceElement;
using hm::program::VaStereoSourceSettings;

long checks = 0;
int failures = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

VaStereoSourceSettings Settings() {
  VaStereoSourceSettings settings{};
  settings.cameras[0] = {
      {"/nowhere/left-1.mp4", "/nowhere/left-2.mp4"}, {}, hm::gpu::VaVideoCodec::kHevc, 384, 192, 25, 1};
  settings.cameras[1] = {{"/nowhere/right.mp4"}, {}, hm::gpu::VaVideoCodec::kHevc, 256, 128, 50, 1};
  settings.gpu_id = 0;
  settings.decoded_format = GST_VIDEO_FORMAT_P010_10LE;
  settings.queued_pairs = 2;
  settings.reader_pool_frames = 8;
  settings.operation_timeout = 5 * GST_SECOND;
  settings.cancellation_poll = GST_MSECOND;
  return settings;
}

// How long a call takes, in milliseconds.
template <class Call>
long Milliseconds(Call call) {
  const auto began = std::chrono::steady_clock::now();
  call();
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
}

void TestMade() {
  auto made = VaStereoSourceElement::Create(Settings());
  Expect(made.ok(), "a source of two cameras: " + made.status().ToString());
  if (!made.ok())
    return;
  GstElement* element = *made;
  Expect(g_object_is_floating(element), "a new element floats");
  gst_object_ref_sink(element);
  Expect(VaStereoSourceElement::Is(element) && GST_IS_BIN(element), "the element is a bin of its own type");
  Expect(std::string(GST_ELEMENT_NAME(element)) == "multi_src_bin", "the element's name");
  // What it was made from can be asked, value for value.
  const VaStereoSourceSettings given = Settings();
  const VaStereoSourceSettings* kept = VaStereoSourceElement::Settings(element);
  Expect(kept != nullptr, "the element says what it was made from");
  if (kept) {
    for (size_t camera = 0; camera < 2; ++camera) {
      const auto& mine = given.cameras[camera];
      const auto& its = kept->cameras[camera];
      Expect(
          its.chapters == mine.chapters && its.codec == mine.codec && its.display_width == mine.display_width &&
              its.display_height == mine.display_height && its.fps_n == mine.fps_n && its.fps_d == mine.fps_d &&
              its.correction.horizontal == mine.correction.horizontal &&
              its.correction.vertical == mine.correction.vertical,
          "camera " + std::to_string(camera) + " as given");
    }
    Expect(
        kept->gpu_id == given.gpu_id && kept->decoded_format == given.decoded_format &&
            kept->queued_pairs == given.queued_pairs && kept->reader_pool_frames == given.reader_pool_frames &&
            kept->operation_timeout == given.operation_timeout && kept->cancellation_poll == given.cancellation_poll &&
            !kept->pairs_out,
        "the device, the format, the queue, the pool and the waits as given, and no count asked for");
  }
  GstPad* out = gst_element_get_static_pad(element, "src");
  Expect(out && GST_PAD_DIRECTION(out) == GST_PAD_SRC && GST_IS_GHOST_PAD(out), "the element has a source pad");
  if (out)
    gst_object_unref(out);
  GstElement* mux = VaStereoSourceElement::Mux(element);
  Expect(mux && is_hstream_lossless_nvstreammux(mux), "the element's mux is the lossless one");
  Expect(mux && gst_object_has_as_ancestor(GST_OBJECT(mux), GST_OBJECT(element)), "the mux is inside the element");
  Expect(mux == VaStereoSourceElement::Mux(element), "the mux is one object");

  // Before it starts.
  uint64_t pairs = 7;
  Expect(VaStereoSourceElement::Limit(element, &pairs) == VaStereoPairLimit::kNone && pairs == 0, "no bound");
  Expect(VaStereoSourceElement::Limit(element) == VaStereoPairLimit::kNone, "no bound, and no place for the number");
  Expect(VaStereoSourceElement::Pairs(element) == 0, "no pair taken");
  Expect(!VaStereoSourceElement::FirstPairTime(element) && !VaStereoSourceElement::FirstPair(element), "no first pair");
  Expect(absl::IsInvalidArgument(VaStereoSourceElement::BoundPairs(element, 0)), "a bound of no pair");
  Expect(VaStereoSourceElement::Limit(element) == VaStereoPairLimit::kNone, "a refused bound is none");
  Expect(VaStereoSourceElement::BoundPairs(element, 16).ok(), "a bound of sixteen pairs");
  Expect(
      VaStereoSourceElement::Limit(element, &pairs) == VaStereoPairLimit::kPending && pairs == 16, "sixteen pending");
  Expect(VaStereoSourceElement::BoundPairs(element, 3).ok(), "another bound before the start");
  Expect(VaStereoSourceElement::Limit(element, &pairs) == VaStereoPairLimit::kPending && pairs == 3, "three pending");
  Expect(VaStereoSourceElement::Position(element, 270 * GST_SECOND, {1.062687, 0}).ok(), "a start and two offsets");
  Expect(
      absl::IsInvalidArgument(VaStereoSourceElement::Position(element, GST_CLOCK_TIME_NONE, {0, 0})),
      "a start at no time");

  // Never started: nothing to finish, to interrupt or to wait for.
  Expect(
      Milliseconds([&] { VaStereoSourceElement::Finish(element, 30 * GST_SECOND); }) < 2000,
      "a finish with nothing at work");
  VaStereoSourceElement::Interrupt(element);
  VaStereoSourceElement::Interrupt(element);
  Expect(
      VaStereoSourceElement::Pairs(element) == 0 &&
          VaStereoSourceElement::Limit(element) == VaStereoPairLimit::kPending,
      "an interruption before the start changes no answer");
  // Never started: a hold has no thread to wait for, either way, and the element keeps no clock it was
  // not given.
  Expect(
      Milliseconds([&] {
        Expect(VaStereoSourceElement::Hold(element, true, 30 * GST_SECOND), "a hold with nothing at work");
      }) < 2000,
      "a hold with nothing at work returns at once");
  Expect(VaStereoSourceElement::Held(element), "the element says that it is held");
  Expect(VaStereoSourceElement::Hold(element, true, 0), "a second hold, with no time to wait");
  Expect(VaStereoSourceElement::Hold(element, false, 0), "a hold let go with nothing at work");
  Expect(!VaStereoSourceElement::Held(element), "and that it is held no longer");
  Expect(kept && !kept->wait_clock && !kept->pairs_out, "a source made with no clock and no count keeps none");
  // An end of stream for an element that is not at work is the bin's to hand on, not this element's
  // to keep: nothing waits for it afterwards.
  gst_element_send_event(element, gst_event_new_eos());
  Expect(
      Milliseconds([&] { VaStereoSourceElement::Finish(element, 30 * GST_SECOND); }) < 2000,
      "a finish after that event");
  // What goes with the element: its mux, of which it keeps a reference of its own, and the pad inside it
  // that its source pad stands for, which its making looked at.
  gpointer watched[2] = {mux, nullptr};
  if (GstPad* outer = gst_element_get_static_pad(element, "src")) {
    if (GstPad* inner = gst_ghost_pad_get_target(GST_GHOST_PAD(outer))) {
      watched[1] = inner;
      gst_object_unref(inner);
    }
    gst_object_unref(outer);
  }
  Expect(watched[0] && watched[1], "the element has a mux, and its source pad stands for a pad inside it");
  for (gpointer& object : watched)
    if (object)
      g_object_add_weak_pointer(G_OBJECT(object), &object);
  Expect(Milliseconds([&] { gst_object_unref(element); }) < 2000, "an element that never started is dropped at once");
  Expect(!watched[0] && !watched[1], "the mux and the pad inside go with the element");
  for (gpointer& object : watched)
    if (object)
      g_object_remove_weak_pointer(G_OBJECT(object), &object);

  // The converters are on the device the element is made for: each camera's has the settings' device.
  VaStereoSourceSettings elsewhere = Settings();
  elsewhere.gpu_id = 3;
  auto other = VaStereoSourceElement::Create(elsewhere);
  Expect(other.ok(), "a source for another device: " + other.status().ToString());
  if (!other.ok())
    return;
  gst_object_ref_sink(*other);
  int converters = 0, on_the_device = 0;
  GstIterator* inside = gst_bin_iterate_recurse(GST_BIN(*other));
  GValue item = G_VALUE_INIT;
  while (gst_iterator_next(inside, &item) == GST_ITERATOR_OK) {
    GstElement* part = GST_ELEMENT(g_value_get_object(&item));
    GstElementFactory* factory = gst_element_get_factory(part);
    if (factory && std::string(GST_OBJECT_NAME(factory)) == "dsxvideoconvert") {
      guint device = 0;
      g_object_get(part, "gpu-id", &device, nullptr);
      ++converters;
      on_the_device += device == 3;
    }
    g_value_reset(&item);
  }
  g_value_unset(&item);
  gst_iterator_free(inside);
  Expect(
      converters == 2 && on_the_device == 2,
      "each camera's converter is on the element's device: " + std::to_string(on_the_device) + " of " +
          std::to_string(converters));
  gst_object_unref(*other);
}

void TestRefused() {
  // Each refusal in its own words: the element's for what it reads itself, and its chain's for a camera's
  // size.
  const auto refused = [](VaStereoSourceSettings settings, const char* what, const char* words) {
    const auto made = VaStereoSourceElement::Create(settings);
    Expect(
        absl::IsInvalidArgument(made.status()) && made.status().message() == words,
        std::string(what) + ": " + made.status().ToString());
    if (made.ok())
      gst_object_unref(gst_object_ref_sink(*made));
  };
  const char* const chapters = "A stereo source requires chapters for both cameras";
  const char* const rate = "A stereo source requires each camera's frame rate";
  const char* const waits = "A stereo source requires its queue, its pools and its two waits";
  auto settings = Settings();
  settings.cameras[1].chapters.clear();
  refused(settings, "a camera without chapters", chapters);
  settings = Settings();
  settings.cameras[0].fps_n = 0;
  refused(settings, "a camera without a rate", rate);
  settings = Settings();
  settings.cameras[1].fps_d = -1;
  refused(settings, "a camera with a rate below zero", rate);
  settings = Settings();
  settings.decoded_format = GST_VIDEO_FORMAT_I420;
  refused(settings, "a format the converters do not take", "A stereo source decodes to P010 or to NV12");
  settings = Settings();
  settings.queued_pairs = 0;
  refused(settings, "no queue", waits);
  settings = Settings();
  settings.reader_pool_frames = 0;
  refused(settings, "no pool", waits);
  settings = Settings();
  settings.operation_timeout = 0;
  refused(settings, "no time for an operation", waits);
  settings = Settings();
  settings.operation_timeout = GST_CLOCK_TIME_NONE;
  refused(settings, "an operation's time that is no time", waits);
  settings = Settings();
  settings.cancellation_poll = 0;
  refused(settings, "no time between two looks for a stop", waits);
  settings = Settings();
  settings.cancellation_poll = GST_CLOCK_TIME_NONE;
  refused(settings, "a time between two looks that is no time", waits);
  settings = Settings();
  settings.cameras[0].display_height = 0;
  refused(settings, "a camera without a size", "The stereo source requires positive calibrated camera dimensions");
  // Eight bits are as good as ten here: what the converters give for each is the graph test's.
  settings = Settings();
  settings.decoded_format = GST_VIDEO_FORMAT_NV12;
  const auto eight = VaStereoSourceElement::Create(settings);
  Expect(eight.ok(), "a source that decodes to NV12: " + eight.status().ToString());
  if (eight.ok())
    gst_object_unref(gst_object_ref_sink(*eight));
}

void TestOtherElements() {
  GstElement* other = gst_bin_new("multi_src_bin");
  gst_object_ref_sink(other);
  uint64_t pairs = 7;
  Expect(!VaStereoSourceElement::Is(other) && !VaStereoSourceElement::Is(nullptr), "another bin is no stereo source");
  Expect(!VaStereoSourceElement::Mux(other) && !VaStereoSourceElement::Mux(nullptr), "another bin has no mux to give");
  Expect(
      !VaStereoSourceElement::Settings(other) && !VaStereoSourceElement::Settings(nullptr),
      "another bin was made from nothing a stereo source is made from");
  const auto no_source = [](const absl::Status& status) {
    return absl::IsInvalidArgument(status) && status.message() == "Not a stereo source element";
  };
  Expect(no_source(VaStereoSourceElement::Position(other, 0, {0, 0})), "another bin is not positioned");
  Expect(no_source(VaStereoSourceElement::Position(nullptr, 0, {0, 0})), "nothing is not positioned");
  Expect(no_source(VaStereoSourceElement::BoundPairs(other, 1)), "another bin is not bounded");
  Expect(no_source(VaStereoSourceElement::BoundPairs(nullptr, 1)), "nothing is not bounded");
  Expect(
      VaStereoSourceElement::Limit(other, &pairs) == VaStereoPairLimit::kNone && pairs == 0,
      "another bin has no bound");
  Expect(
      VaStereoSourceElement::Pairs(other) == 0 && !VaStereoSourceElement::FirstPairTime(other) &&
          !VaStereoSourceElement::FirstPair(other) && !VaStereoSourceElement::FirstPair(nullptr),
      "another bin took no pair");
  Expect(
      Milliseconds([&] { VaStereoSourceElement::Finish(other, 30 * GST_SECOND); }) < 2000,
      "another bin is not waited for");
  VaStereoSourceElement::Interrupt(other);
  VaStereoSourceElement::Interrupt(nullptr);
  Expect(
      Milliseconds([&] {
        Expect(
            VaStereoSourceElement::Hold(other, true, 30 * GST_SECOND) &&
                VaStereoSourceElement::Hold(nullptr, true, 30 * GST_SECOND) &&
                VaStereoSourceElement::Hold(other, false, 0),
            "another bin is not held");
      }) < 2000,
      "another bin is not waited for by a hold");
  Expect(
      !VaStereoSourceElement::Held(other) && !VaStereoSourceElement::Held(nullptr),
      "and answers that nothing holds it");
  gst_object_unref(other);
}

// A lent reader without a device: no reader can be made here, so what is lent is told by what it was made
// from. The reader's own way from one element to the next is the graph test's.
void TestALentReader() {
  auto made = VaStereoSourceElement::Create(Settings());
  Expect(made.ok(), "a source to give a reader to: " + made.status().ToString());
  if (!made.ok())
    return;
  GstElement* element = *made;
  gst_object_ref_sink(element);
  GstElement* other = gst_bin_new("multi_src_bin");
  gst_object_ref_sink(other);
  // Nothing is taken from an element that never ran, from another bin or from nothing.
  Expect(!VaStereoSourceElement::TakeReader(element), "an element that never ran left no reader");
  Expect(
      !VaStereoSourceElement::TakeReader(other) && !VaStereoSourceElement::TakeReader(nullptr),
      "another bin leaves no reader");
  Expect(
      !VaStereoSourceElement::UsedGivenReader(element) && !VaStereoSourceElement::UsedGivenReader(other) &&
          !VaStereoSourceElement::UsedGivenReader(nullptr),
      "nothing has used a reader it was given");
  // What is given to another bin, or to nothing, comes back as it was.
  VaStereoLentReader lent;
  lent.config.frame_offsets = {1.5, 0};
  auto back = VaStereoSourceElement::GiveReader(other, std::move(lent));
  Expect(back && back->config.frame_offsets[0] == 1.5, "a reader given to another bin comes back");
  if (back)
    back = VaStereoSourceElement::GiveReader(nullptr, std::move(*back));
  Expect(back && back->config.frame_offsets[0] == 1.5, "a reader given to nothing comes back");
  // An element that has not started takes it: it is its thread's from then on, and is not what the
  // thread leaves.
  if (back)
    Expect(
        !VaStereoSourceElement::GiveReader(element, std::move(*back)),
        "an element that has not started takes what it is given");
  Expect(!VaStereoSourceElement::TakeReader(element), "what an element was given is not what its thread left");
  Expect(!VaStereoSourceElement::UsedGivenReader(element), "and nothing has used it before a thread runs");
  // A second one takes the first one's place.
  VaStereoLentReader second;
  second.config.frame_offsets = {2.5, 0};
  Expect(!VaStereoSourceElement::GiveReader(element, std::move(second)), "a second reader in the first one's place");
  // Dropped before it starts, the element lets go of what it was given, at once.
  Expect(
      Milliseconds([&] { gst_object_unref(element); }) < 2000,
      "an element that was given a reader and never started is dropped at once");
  gst_object_unref(other);
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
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
  TestMade();
  TestRefused();
  TestOtherElements();
  TestALentReader();
  gst_object_unref(plugin);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
