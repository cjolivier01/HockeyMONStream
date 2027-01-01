// The stereo source element (VaStereoSourceElement.h), as far as it goes without a device: what it is
// made from and refuses, what it answers before it starts, that an element that never started is
// finished, interrupted and dropped at once, what an element that never ran leaves, takes and gives
// back of a lent reader, that what it was given comes back once, to one of two threads that ask at once,
// and whether the chapters of a lent reader are still the files they were, on files of the test's own.
// What it plays, and a reader that is lent, is va_stereo_source_element_graph_test's.
//
// No device is asked here, by this process or by a thread of it: nothing of this file calls the GPU's
// runtime (the render node of a device, which only that runtime names, is the graph test's to ask), no
// element is started, and the one plugin that is loaded is the converter's, by its file.
#include "hstream/src/libs/program/VaStereoSourceElement.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "hstream/src/apps/apps-common/HStreamLosslessMux.h"

namespace {
using hm::program::ReadVaStereoChapters;
using hm::program::VaStereoChapterIdentity;
using hm::program::VaStereoChaptersAre;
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

// How many descriptors of this process are open on a device's file: a DRM node, which the GPU's runtime and
// GStreamer's VA plugin open, or the GPU runtime's own device.
int OpenDeviceFiles() {
  int open = 0;
  std::error_code ignored;
  for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd", ignored)) {
    std::error_code gone;
    const std::string target = std::filesystem::read_symlink(entry.path(), gone).string();
    if (!gone && (target.rfind("/dev/dri/", 0) == 0 || target == "/dev/kfd"))
      ++open;
  }
  return open;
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
  Expect(
      !VaStereoSourceElement::GivenReaderConfig(element) && !VaStereoSourceElement::GivenReaderConfig(other) &&
          !VaStereoSourceElement::GivenReaderConfig(nullptr),
      "and an element that was given none holds none");
  Expect(
      !VaStereoSourceElement::GivenReaderPlace(element) && !VaStereoSourceElement::GivenReaderPlace(other) &&
          !VaStereoSourceElement::GivenReaderPlace(nullptr),
      "nor the place of one");
  Expect(
      !VaStereoSourceElement::UsedGivenReaderWhereItStood(element) &&
          !VaStereoSourceElement::UsedGivenReaderWhereItStood(other) &&
          !VaStereoSourceElement::UsedGivenReaderWhereItStood(nullptr),
      "and nothing has used a reader where it stood");
  // What is given to another bin, or to nothing, comes back as it was.
  VaStereoLentReader lent;
  lent.config.frame_offsets = {1.5, 0};
  auto back = VaStereoSourceElement::GiveReader(other, std::move(lent));
  Expect(back && back->config.frame_offsets[0] == 1.5, "a reader given to another bin comes back");
  if (back)
    back = VaStereoSourceElement::GiveReader(nullptr, std::move(*back));
  Expect(back && back->config.frame_offsets[0] == 1.5, "a reader given to nothing comes back");
  Expect(
      !VaStereoSourceElement::GivenReaderConfig(other) && !VaStereoSourceElement::GivenReaderConfig(element),
      "and no element holds what came back");
  // An element that has not started takes it: it is its thread's from then on, and is not what the
  // thread leaves.
  if (back)
    Expect(
        !VaStereoSourceElement::GiveReader(element, std::move(*back)),
        "an element that has not started takes what it is given");
  Expect(!VaStereoSourceElement::TakeReader(element), "what an element was given is not what its thread left");
  Expect(!VaStereoSourceElement::UsedGivenReader(element), "and nothing has used it before a thread runs");
  // What it holds is told by what the reader was made from.
  const auto given_offset = [&]() -> double {
    const auto held = VaStereoSourceElement::GivenReaderConfig(element);
    return held ? held->frame_offsets[0] : -1;
  };
  Expect(given_offset() == 1.5, "the element holds the reader it was given, told by what it was made from");
  Expect(
      !VaStereoSourceElement::GivenReaderPlace(element),
      "a reader that a source left has no place: the element that takes it places it");
  // A second one takes the first one's place. It was made ahead of the source and stands at a place
  // (unit 24c): the element says where.
  VaStereoLentReader second;
  second.config.frame_offsets = {2.5, 0};
  second.placed = 60 * GST_SECOND;
  Expect(!VaStereoSourceElement::GiveReader(element, std::move(second)), "a second reader in the first one's place");
  Expect(given_offset() == 2.5, "and the element holds the second");
  Expect(
      VaStereoSourceElement::GivenReaderPlace(element) == std::optional<GstClockTime>(60 * GST_SECOND),
      "with the place it stands at");
  // A place of nought is a place: the recording's beginning.
  VaStereoLentReader third;
  third.config.frame_offsets = {3.5, 0};
  third.placed = 0;
  Expect(!VaStereoSourceElement::GiveReader(element, std::move(third)), "a third, that stands at the beginning");
  Expect(
      VaStereoSourceElement::GivenReaderPlace(element) == std::optional<GstClockTime>(0) && given_offset() == 3.5,
      "a reader that stands at the recording's beginning has a place, which is nought");
  Expect(
      !VaStereoSourceElement::UsedGivenReader(element) && !VaStereoSourceElement::UsedGivenReaderWhereItStood(element),
      "and no thread has used it, where it stood or otherwise");
  // What was given comes back, once (TakeGivenReader): the reader of an element that has not started is
  // its giver's to take back, and the element holds none from then on.
  Expect(
      !VaStereoSourceElement::TakeGivenReader(other) && !VaStereoSourceElement::TakeGivenReader(nullptr),
      "nothing comes back from another bin or from nothing");
  const auto came_back = VaStereoSourceElement::TakeGivenReader(element);
  Expect(
      came_back && came_back->config.frame_offsets[0] == 3.5 && came_back->placed == std::optional<GstClockTime>(0),
      "what an element that has not started was given comes back as it was given, with its place");
  Expect(
      !VaStereoSourceElement::GivenReaderConfig(element) && !VaStereoSourceElement::GivenReaderPlace(element),
      "and the element holds none from then on");
  Expect(!VaStereoSourceElement::TakeGivenReader(element), "it comes back once: a second taking finds none");
  Expect(!VaStereoSourceElement::TakeReader(element), "and what came back is not what a thread left");
  // The giver's word is the thread's to say, where it takes the reader for its own. No thread runs here, so
  // no word is said: not where the reader is taken back, not where a later giving takes its place, not for
  // a reader that another bin hands back, and not where the element goes with what it holds.
  int said = 0;
  VaStereoLentReader fourth;
  fourth.config.frame_offsets = {4.5, 0};
  Expect(
      !VaStereoSourceElement::GiveReader(element, std::move(fourth), [&said] { ++said; }),
      "a reader given with its giver's word");
  const auto again = VaStereoSourceElement::TakeGivenReader(element);
  Expect(again && again->config.frame_offsets[0] == 4.5 && said == 0, "taken back, its word is not said");
  VaStereoLentReader fifth, sixth, seventh;
  fifth.config.frame_offsets = {5.5, 0};
  sixth.config.frame_offsets = {6.5, 0};
  seventh.config.frame_offsets = {7.5, 0};
  Expect(
      !VaStereoSourceElement::GiveReader(element, std::move(fifth), [&said] { ++said; }) &&
          !VaStereoSourceElement::GiveReader(element, std::move(sixth), [&said] { said += 10; }),
      "a fifth with a word, and a sixth in its place with another");
  Expect(given_offset() == 6.5 && said == 0, "a giving that takes another's place says no word");
  const auto refused = VaStereoSourceElement::GiveReader(other, std::move(seventh), [&said] { said += 100; });
  Expect(
      refused && refused->config.frame_offsets[0] == 7.5 && said == 0,
      "what another bin is given comes back, and its word is not said");
  // Dropped before it starts, the element lets go of what it was given, at once.
  Expect(
      Milliseconds([&] { gst_object_unref(element); }) < 2000,
      "an element that was given a reader and never started is dropped at once");
  Expect(said == 0, "and an element that goes with a reader says no word");
  gst_object_unref(other);
}

// The taking back is under the element's lock. One thread gives, a reader at a time and each told by its
// number, whenever the element holds none; two threads take back; all three from one start, with nothing
// between two calls. Every reader that was given came back once: none to both threads, and none lost. The
// element's lock is what this holds, and it holds it as far as the threads meet: how often a taking back
// without the lock fails it is in the plan's section.
void TestTakenBackOnce() {
  auto made = VaStereoSourceElement::Create(Settings());
  Expect(made.ok(), "a source to give readers to and take them back from: " + made.status().ToString());
  if (!made.ok())
    return;
  GstElement* element = *made;
  gst_object_ref_sink(element);
  constexpr int kGiven = 20000;
  std::atomic<bool> go{false}, giving{true};
  std::array<std::vector<int>, 2> back;
  std::vector<std::thread> threads;
  for (size_t taker = 0; taker < back.size(); ++taker)
    threads.emplace_back([&, taker] {
      back[taker].reserve(kGiven);
      while (!go.load())
        std::this_thread::yield();
      for (;;) {
        // Asked ahead of the taking: a taking that finds none behind the last giving is the last.
        const bool more = giving.load();
        if (const auto reader = VaStereoSourceElement::TakeGivenReader(element))
          back[taker].push_back(static_cast<int>(reader->config.frame_offsets[0]));
        else if (!more)
          break;
      }
    });
  threads.emplace_back([&] {
    while (!go.load())
      std::this_thread::yield();
    for (int number = 0; number < kGiven; ++number) {
      // A giving replaces what the element holds: it waits until the reader before it was taken back.
      while (VaStereoSourceElement::GivenReaderConfig(element))
        std::this_thread::yield();
      VaStereoLentReader lent;
      lent.config.frame_offsets = {static_cast<double>(number), 0};
      VaStereoSourceElement::GiveReader(element, std::move(lent));
    }
    giving.store(false);
  });
  go.store(true);
  for (auto& thread : threads)
    thread.join();
  std::vector<int> times(kGiven, 0);
  bool known = true;
  for (const auto& taken : back)
    for (const int number : taken) {
      if (number < 0 || number >= kGiven)
        known = false;
      else
        ++times[static_cast<size_t>(number)];
    }
  int once = 0, twice = 0, never = 0;
  for (const int count : times) {
    once += count == 1;
    twice += count > 1;
    never += count == 0;
  }
  Expect(
      known && once == kGiven && !VaStereoSourceElement::GivenReaderConfig(element),
      "every reader one thread gave came back once, to one of the two threads that took back: " +
          std::to_string(once) + " once, " + std::to_string(twice) + " more than once, " + std::to_string(never) +
          " never, of " + std::to_string(kGiven));
  std::cout << "two threads took back " << kGiven << " readers a third gave: " << back[0].size() << " and "
            << back[1].size() << std::endl;
  gst_object_unref(element);
}

// The reader a source makes, from its settings (VaStereoReaderConfig): each camera's chapters and its
// decoder's settings on the device's node, and the cameras' offsets. It is what the element's thread makes
// its reader from and what a reader made ahead of a source is made from (unit 24c), so each value is named.
void TestTheReadersConfiguration() {
  VaStereoSourceSettings settings = Settings();
  settings.cameras[0].chapters = {"/left/one.mp4", "/left/two.mp4"};
  settings.cameras[1].chapters = {"/right/one.mp4"};
  settings.cameras[0].codec = hm::gpu::VaVideoCodec::kHevc;
  settings.cameras[1].codec = hm::gpu::VaVideoCodec::kH264;
  settings.decoded_format = GST_VIDEO_FORMAT_NV12;
  settings.queued_pairs = 3;
  settings.reader_pool_frames = 9;
  settings.operation_timeout = 7 * GST_SECOND;
  settings.cancellation_poll = 11 * GST_MSECOND;
  const auto config = hm::program::VaStereoReaderConfig(settings, "/dev/dri/the-node", {1.5, 2.5});
  Expect(
      config.chapters[0] == settings.cameras[0].chapters && config.chapters[1] == settings.cameras[1].chapters,
      "each camera's chapters");
  Expect(config.frame_offsets == (std::array<double, 2>{1.5, 2.5}), "the cameras' offsets");
  Expect(
      config.readers[0].codec == hm::gpu::VaVideoCodec::kHevc && config.readers[1].codec == hm::gpu::VaVideoCodec::kH264,
      "each camera's codec");
  for (size_t camera = 0; camera < 2; ++camera) {
    const auto& reader = config.readers[camera];
    Expect(
        reader.format == GST_VIDEO_FORMAT_NV12 && reader.render_node == "/dev/dri/the-node" &&
            reader.maximum_queued_frames == 3 && reader.maximum_output_surfaces == 9 &&
            reader.operation_timeout == 7 * GST_SECOND && reader.cancellation_poll_interval == 11 * GST_MSECOND &&
            reader.read_ahead.time == settings.read_ahead.time && reader.read_ahead.bytes == settings.read_ahead.bytes &&
            reader.read_ahead.buffers == settings.read_ahead.buffers,
        "camera " + std::to_string(camera) + "'s decoder: the format, the node, the queue, the pool, the two waits");
  }
  // The node itself is the GPU's runtime's to name (VaStereoRenderNode): asked where a device is, by the
  // graph test, and not here.
}

// Waits until a change made now gets a later change time than `file` has. A file system stamps a change
// with its clock's last tick, so a change made within the tick of the one before it shows no other time.
bool AwaitALaterChangeTime(const std::filesystem::path& file) {
  struct stat was{};
  if (stat(file.c_str(), &was))
    return false;
  const auto probe = file.parent_path() / "the file system's clock";
  for (int tries = 0; tries < 4000; ++tries) {
    struct stat now{};
    std::ofstream(probe, std::ios::trunc) << tries;
    if (!utimensat(AT_FDCWD, probe.c_str(), nullptr, 0) && !stat(probe.c_str(), &now) &&
        (now.st_ctim.tv_sec > was.st_ctim.tv_sec ||
         (now.st_ctim.tv_sec == was.st_ctim.tv_sec && now.st_ctim.tv_nsec > was.st_ctim.tv_nsec))) {
      std::filesystem::remove(probe);
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return false;
}

// Whether the chapters of a lent reader are still the files they were (ReadVaStereoChapters,
// VaStereoChaptersAre): a source that is given a reader asks that of every chapter before it uses the
// reader, by a stat of each path. On files of the test's own, which hold no video: nothing here opens one.
void TestChapters() {
  namespace fs = std::filesystem;
  const char* scratch = std::getenv("TEST_TMPDIR");
  std::string pattern = (scratch && *scratch ? fs::path(scratch) : fs::temp_directory_path()) / "chapters-XXXXXX";
  if (!mkdtemp(pattern.data())) {
    Expect(false, "a directory for the test's own files");
    return;
  }
  const fs::path directory(pattern);
  const auto write = [](const fs::path& file, const std::string& text) {
    std::ofstream(file, std::ios::trunc) << text;
  };
  const fs::path first = directory / "left-1.mp4", second = directory / "left-2.mp4", right = directory / "right.mp4";
  write(first, "one chapter");
  write(second, "another chapter");
  write(right, "the other camera");
  const std::array<std::vector<fs::path>, 2> chapters{{{first, second}, {right}}};

  auto seen = ReadVaStereoChapters(chapters);
  Expect(seen && (*seen)[0].size() == 2 && (*seen)[1].size() == 1, "each camera's chapters are asked, in their order");
  if (!seen)
    return;
  Expect(
      (*seen)[0][0].size == 11 && (*seen)[0][1].size == 15 && (*seen)[1][0].size == 16 &&
          (*seen)[0][0].inode != (*seen)[0][1].inode && (*seen)[0][0].device == (*seen)[0][1].device,
      "a chapter is told by its own file: its size, its inode, its device");
  Expect(VaStereoChaptersAre(chapters, *seen), "chapters that nothing touched are what they were");
  Expect(ReadVaStereoChapters(chapters) == seen, "and are read the same a second time");
  // Reading a chapter changes none of the five things.
  {
    std::ifstream read(second);
    std::string text;
    std::getline(read, text);
    Expect(text == "another chapter" && VaStereoChaptersAre(chapters, *seen), "a chapter that was read is what it was");
  }

  // Each of the five things, and each half of the two times, tells two files apart.
  {
    const VaStereoChapterIdentity one{1, 2, 3, 4, 5, 6, 7};
    Expect(one == VaStereoChapterIdentity{1, 2, 3, 4, 5, 6, 7} && !(one != one), "a chapter is what it is");
    const VaStereoChapterIdentity others[] = {
        {9, 2, 3, 4, 5, 6, 7},
        {1, 9, 3, 4, 5, 6, 7},
        {1, 2, 9, 4, 5, 6, 7},
        {1, 2, 3, 9, 5, 6, 7},
        {1, 2, 3, 4, 9, 6, 7},
        {1, 2, 3, 4, 5, 9, 7},
        {1, 2, 3, 4, 5, 6, 9}};
    const char* which[] = {
        "device",
        "inode",
        "size",
        "modification time's seconds",
        "modification time's nanoseconds",
        "change time's seconds",
        "change time's nanoseconds"};
    for (size_t field = 0; field < 7; ++field)
      Expect(
          !(one == others[field]) && one != others[field], std::string("another ") + which[field] + " is another file");
  }

  // Touched: the second chapter of the first camera, which a reader that is placed in the first does not
  // open there, is given another time of modification.
  {
    struct stat was{};
    Expect(!stat(second.c_str(), &was), "the second chapter is there");
    const struct timespec times[2] = {{0, UTIME_OMIT}, {was.st_mtim.tv_sec + 2, was.st_mtim.tv_nsec}};
    Expect(!utimensat(AT_FDCWD, second.c_str(), times, 0), "the second chapter is given another time");
    Expect(!VaStereoChaptersAre(chapters, *seen), "a chapter whose time was moved is not what it was");
    const auto now = ReadVaStereoChapters(chapters);
    Expect(
        now && (*now)[0][0] == (*seen)[0][0] && (*now)[1][0] == (*seen)[1][0] && (*now)[0][1] != (*seen)[0][1] &&
            (*now)[0][1].modified_s == (*seen)[0][1].modified_s + 2 && (*now)[0][1].inode == (*seen)[0][1].inode,
        "and it is that chapter alone, by its time alone");
    seen = now;
  }
  Expect(seen && VaStereoChaptersAre(chapters, *seen), "the chapters as they are now are what they are");
  if (!seen)
    return;

  // Linked: a second name for the other camera's chapter changes the file's time of change and nothing
  // else of the five.
  {
    Expect(AwaitALaterChangeTime(right), "the file system's clock passes the chapter's last change");
    const fs::path name = directory / "a second name.mp4";
    Expect(!link(right.c_str(), name.c_str()), "the other camera's chapter is given a second name");
    Expect(!VaStereoChaptersAre(chapters, *seen), "a chapter that was linked is not what it was");
    const auto now = ReadVaStereoChapters(chapters);
    Expect(
        now && (*now)[0] == (*seen)[0] && (*now)[1][0].inode == (*seen)[1][0].inode &&
            (*now)[1][0].size == (*seen)[1][0].size && (*now)[1][0].modified_s == (*seen)[1][0].modified_s &&
            (*now)[1][0].modified_ns == (*seen)[1][0].modified_ns &&
            ((*now)[1][0].changed_s != (*seen)[1][0].changed_s || (*now)[1][0].changed_ns != (*seen)[1][0].changed_ns),
        "by its time of change alone");
    seen = now;
  }
  if (!seen)
    return;

  // Replaced: another file of the same size under the first chapter's name.
  {
    const fs::path other = directory / "another file.mp4";
    write(other, "ONE CHAPTER");
    Expect(fs::file_size(other) == fs::file_size(first), "another file of the chapter's size");
    std::error_code failed;
    fs::rename(other, first, failed);
    Expect(!failed, "is put under the chapter's name: " + failed.message());
    Expect(
        !VaStereoChaptersAre(chapters, *seen), "a chapter that was replaced by another of its size is not what it was");
    const auto now = ReadVaStereoChapters(chapters);
    Expect(
        now && (*now)[0][0].size == (*seen)[0][0].size && (*now)[0][0].inode != (*seen)[0][0].inode &&
            (*now)[0][1] == (*seen)[0][1] && (*now)[1] == (*seen)[1],
        "it is another inode of the same size, and the other chapters are what they were");
    seen = now;
  }
  if (!seen)
    return;

  // A chapter named through a link is the file the link names, as a private game names its chapters.
  {
    const fs::path through = directory / "through a link.mp4";
    std::error_code failed;
    fs::create_symlink(second, through, failed);
    Expect(!failed, "a link to the second chapter: " + failed.message());
    const std::array<std::vector<fs::path>, 2> linked{{{first, through}, {right}}};
    Expect(ReadVaStereoChapters(linked) == seen, "a chapter named through a link is the file the link names");
    Expect(VaStereoChaptersAre(linked, *seen), "and is what that file was");
    // The link turned to another file is another chapter.
    fs::remove(through, failed);
    fs::create_symlink(right, through, failed);
    Expect(!failed && !VaStereoChaptersAre(linked, *seen), "a link turned to another file names another chapter");
    fs::remove(through, failed);
  }

  // No open: a path that an open for reading would wait at for ever is asked at once.
  {
    const fs::path pipe = directory / "a pipe.mp4";
    Expect(!mkfifo(pipe.c_str(), 0600), "a named pipe, which an open for reading waits at");
    const std::array<std::vector<fs::path>, 2> piped{{{first, pipe}, {right}}};
    std::optional<hm::program::VaStereoChapterIdentities> asked;
    Expect(
        Milliseconds([&] { asked = ReadVaStereoChapters(piped); }) < 2000 && asked,
        "a chapter is asked without an open");
    bool same = false;
    Expect(
        asked && Milliseconds([&] { same = VaStereoChaptersAre(piped, *asked); }) < 2000 && same,
        "and held to what it was without one");
    fs::remove(pipe);
  }

  // What cannot be told is not what it was: a reader that keeps no chapters, fewer or more of them, a
  // camera's chapters under the other camera, and no chapters at all.
  {
    Expect(!VaStereoChaptersAre(chapters, {}), "a reader that keeps no chapter's file is not held to be unchanged");
    Expect(
        !VaStereoChaptersAre(chapters, VaStereoLentReader{}.chapters),
        "as a lent reader that was never made keeps none");
    auto fewer = *seen;
    fewer[0].pop_back();
    Expect(!VaStereoChaptersAre(chapters, fewer), "nor one that keeps a chapter fewer");
    auto more = *seen;
    more[1].push_back(more[1].front());
    Expect(!VaStereoChaptersAre(chapters, more), "nor one that keeps a chapter more");
    const std::array<std::vector<fs::path>, 2> swapped{{{right}, {first, second}}};
    Expect(!VaStereoChaptersAre(swapped, *seen), "nor the cameras exchanged");
    const auto exchanged = ReadVaStereoChapters(swapped);
    Expect(exchanged && VaStereoChaptersAre(swapped, *exchanged), "which are what they are under their own cameras");
    const std::array<std::vector<fs::path>, 2> none{};
    Expect(!VaStereoChaptersAre(none, {}), "and no chapters are no reader's");
    const auto empty = ReadVaStereoChapters(none);
    Expect(empty && (*empty)[0].empty() && (*empty)[1].empty(), "of which there is nothing to ask");
  }

  // Removed: the second chapter is gone.
  {
    std::error_code failed;
    Expect(fs::remove(second, failed) && !failed, "the second chapter is removed");
    Expect(!VaStereoChaptersAre(chapters, *seen), "a chapter that is gone is not what it was");
    Expect(!ReadVaStereoChapters(chapters), "and cannot be asked");
    // Another file under its name, with the same text, is another file.
    write(second, "another chapter");
    Expect(
        ReadVaStereoChapters(chapters) && !VaStereoChaptersAre(chapters, *seen),
        "nor is a new file of its name and text");
  }
  std::error_code ignored;
  fs::remove_all(directory, ignored);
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
  TestTakenBackOnce();
  TestTheReadersConfiguration();
  TestChapters();
  // What keeps this test off a card: no row asks the GPU's runtime, starts an element or loads GStreamer's
  // VA plugin. Where a card is in reach, each of those would leave one of these open.
  Expect(OpenDeviceFiles() == 0, "this process has no device's file open: " + std::to_string(OpenDeviceFiles()));
  gst_object_unref(plugin);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
