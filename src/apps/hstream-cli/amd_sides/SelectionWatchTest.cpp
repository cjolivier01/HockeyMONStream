// Whether the scoreboard's selection is pending in the run's pipeline (SelectionWatch.h), against a stand-in
// cropper: an element with the cropper's readable `waiting-for-user-input` and its write-only
// `scoreboard-reselect`. The page as the phase's two edges say it, nested and out of order; the cropper's own
// word before its phase is said; the first picture owed from the making of the sources, before the pipeline
// has its cropper, and owed no more; a pipeline made while the cropper of the one before is asked; a
// pipeline without a cropper; a cropper that is gone; an element without the property; a pipeline made
// again; that a request is not seen; the lines for the log; and edges and questions from several threads at
// once.
//
// No plugin is loaded, no pipeline is made and no GPU is asked.
// docs/gpu-backend-one-application-plan.md, unit 30d.
#include <gst/gst.h>

#include <atomic>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <string>
#include <thread>

#include "src/apps/hstream-cli/amd_sides/SelectionWatch.h"

namespace {
using hm::application::amd::SelectionWatch;
using Pending = SelectionWatch::Pending;

int failures = 0;
int checked = 0;

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
    // A sweep of single edits asks one thing of a run: whether anything fails.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checked << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

// The stand-in: the two properties of the shared cropper that a selection has.
struct StandInCropper {
  GstElement parent;
  gint waiting;
  gint requested;
};
struct StandInCropperClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(StandInCropper, stand_in_cropper, GST_TYPE_ELEMENT)
enum { kWaiting = 1, kReselect };

// What happens, once, while the stand-in is asked for its word: a row puts a pipeline's making there,
// between the watch's two looks.
std::function<void()> while_asked;

void stand_in_get(GObject* object, guint id, GValue* value, GParamSpec* spec) {
  if (id == kWaiting) {
    if (while_asked) {
      const std::function<void()> once = std::move(while_asked);
      while_asked = nullptr;
      once();
    }
    g_value_set_boolean(value, g_atomic_int_get(&reinterpret_cast<StandInCropper*>(object)->waiting) != 0);
  } else {
    G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, spec);
  }
}
void stand_in_set(GObject* object, guint id, const GValue* value, GParamSpec* spec) {
  if (id == kReselect)
    g_atomic_int_set(&reinterpret_cast<StandInCropper*>(object)->requested, g_value_get_boolean(value));
  else
    G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, spec);
}
void stand_in_cropper_class_init(StandInCropperClass* type) {
  GObjectClass* const object = G_OBJECT_CLASS(type);
  object->get_property = stand_in_get;
  object->set_property = stand_in_set;
  // As the shared element installs them: the first readable alone, the second writable alone.
  g_object_class_install_property(
      object,
      kWaiting,
      g_param_spec_boolean(
          "waiting-for-user-input", "", "", FALSE, GParamFlags(G_PARAM_READABLE | G_PARAM_STATIC_STRINGS)));
  g_object_class_install_property(
      object,
      kReselect,
      g_param_spec_boolean(
          "scoreboard-reselect", "", "", FALSE, GParamFlags(G_PARAM_WRITABLE | G_PARAM_STATIC_STRINGS)));
}
void stand_in_cropper_init(StandInCropper*) {}

StandInCropper* MakeCropper() {
  return reinterpret_cast<StandInCropper*>(gst_object_ref_sink(g_object_new(stand_in_cropper_get_type(), nullptr)));
}
void Waits(StandInCropper* cropper, bool waiting) {
  g_atomic_int_set(&cropper->waiting, waiting);
}

// A pipeline made whole: its sources, then the rest with its cropper.
void Make(SelectionWatch& watch, GstElement* cropper, bool asks_at_first_picture) {
  watch.Begin(asks_at_first_picture);
  watch.Cropper(cropper);
}

std::atomic<int> notified{0};
void Notified(GObject*, GParamSpec*, gpointer) {
  ++notified;
}

void ThePage() {
  SelectionWatch& watch = SelectionWatch::OfTheRun();
  StandInCropper* const cropper = MakeCropper();
  Make(watch, GST_ELEMENT(cropper), false);
  Expect(watch.Now(0) == Pending::kNone && watch.Now(7) == Pending::kNone, "nothing is pending in a run that plays");
  watch.Phase(true);
  Expect(watch.Now(0) == Pending::kOpen && watch.Now(7) == Pending::kOpen, "the phase began: the page is open");
  watch.Phase(false);
  Expect(watch.Now(7) == Pending::kNone, "the phase ended");
  // Phases nest: open until the one that began first has ended.
  watch.Phase(true);
  watch.Phase(true);
  watch.Phase(false);
  Expect(watch.Now(7) == Pending::kOpen, "one of two phases ended");
  watch.Phase(false);
  Expect(watch.Now(7) == Pending::kNone, "both ended");
  // An end without a beginning is nothing, and does not take a later beginning away.
  watch.Phase(false);
  watch.Phase(false);
  Expect(watch.Now(7) == Pending::kNone, "an end without a beginning");
  watch.Phase(true);
  Expect(watch.Now(7) == Pending::kOpen, "a beginning behind ends that had none");
  watch.Phase(false);
  Expect(watch.Now(7) == Pending::kNone, "and its end");
  // The cropper says a selection begun before its phase's message is posted, and until its flag is down.
  Waits(cropper, true);
  Expect(watch.Now(7) == Pending::kOpen, "the cropper's own word, with no phase said");
  watch.Phase(true);
  Waits(cropper, false);
  Expect(watch.Now(7) == Pending::kOpen, "the phase said, the cropper's flag down");
  watch.Phase(false);
  Expect(watch.Now(7) == Pending::kNone, "neither");
  watch.Forget();
  gst_object_unref(cropper);
}

void TheFirstPicture() {
  SelectionWatch& watch = SelectionWatch::OfTheRun();
  StandInCropper* const cropper = MakeCropper();
  // Owed from the making of the sources: the application makes them before the cropper.
  watch.Begin(true);
  Expect(watch.Now(0) == Pending::kFirstPicture, "the sources are made: the first picture is owed");
  watch.Cropper(GST_ELEMENT(cropper));
  Expect(watch.Now(0) == Pending::kFirstPicture, "the pipeline is built, and no picture is out");
  Expect(watch.Now(0) == Pending::kFirstPicture, "asked again");
  // The page of that picture: open comes first.
  watch.Phase(true);
  Expect(watch.Now(0) == Pending::kOpen, "its page is open");
  watch.Phase(false);
  Expect(watch.Now(0) == Pending::kFirstPicture, "answered, and the picture not out yet");
  Expect(watch.Now(1) == Pending::kNone, "the first picture is out");
  // A seek's new run of pairs counts from nought again: the first picture is not owed a second time.
  Expect(watch.Now(0) == Pending::kNone, "a count of nought behind a picture that came out");
  // A launch that does not ask owes nothing.
  Make(watch, GST_ELEMENT(cropper), false);
  Expect(watch.Now(0) == Pending::kNone, "a launch whose board has its corners");
  // A pipeline made again owes its first picture again, and what was told of the one before is forgotten:
  // its phase, and its cropper until the new pipeline is built.
  Make(watch, GST_ELEMENT(cropper), true);
  watch.Phase(true);
  Waits(cropper, true);
  watch.Begin(true);
  Expect(watch.Now(0) == Pending::kFirstPicture, "sources made again: the first picture, and nothing of the old");
  Waits(cropper, false);
  watch.Cropper(GST_ELEMENT(cropper));
  Expect(watch.Now(3) == Pending::kNone, "and out");
  // The pipeline goes with its first picture still owed.
  Make(watch, GST_ELEMENT(cropper), true);
  watch.Forget();
  Expect(watch.Now(0) == Pending::kNone, "nothing is watched and nothing is owed");
  gst_object_unref(cropper);
}

// A pipeline that is made while the cropper of the one before is asked: the watch asks the cropper with its
// lock free, so a making can stand between its two looks. What was read of the old pipeline's cropper, and
// the count of the old pipeline's pictures, then say nothing of the new one.
void APipelineMadeMeanwhile() {
  SelectionWatch& watch = SelectionWatch::OfTheRun();
  StandInCropper* const cropper = MakeCropper();
  // The old pipeline's cropper says that its page is open; the new pipeline asks nobody.
  Make(watch, GST_ELEMENT(cropper), false);
  Waits(cropper, true);
  while_asked = [&] { watch.Begin(false); };
  Expect(watch.Now(7) == Pending::kNone, "the old cropper's word says nothing of a pipeline made meanwhile");
  Expect(!while_asked, "the pipeline was made while the cropper was asked");
  // The old pipeline has pictures out; the new one owes its first.
  Waits(cropper, false);
  Make(watch, GST_ELEMENT(cropper), false);
  while_asked = [&] { watch.Begin(true); };
  Expect(
      watch.Now(7) == Pending::kFirstPicture,
      "the old pipeline's pictures say nothing of the first picture a pipeline made meanwhile owes");
  Expect(watch.Now(0) == Pending::kFirstPicture, "which stays owed");
  Expect(watch.Now(1) == Pending::kNone, "until a picture of the new pipeline is out");
  watch.Forget();
  gst_object_unref(cropper);
}

void WithoutACropper() {
  SelectionWatch& watch = SelectionWatch::OfTheRun();
  // A stitched playback and a pass of a calibration have no cropper, and the sources' side says so where it
  // makes their sources: no first picture is owed.
  Make(watch, nullptr, false);
  Expect(watch.Now(0) == Pending::kNone, "a pipeline without a cropper owes no first picture");
  watch.Phase(true);
  Expect(watch.Now(0) == Pending::kOpen, "a phase the application says is a page all the same");
  watch.Phase(false);
  // A cropper that is gone: the watch kept it alive for nothing, and reads nothing of it.
  StandInCropper* cropper = MakeCropper();
  Make(watch, GST_ELEMENT(cropper), false);
  Waits(cropper, true);
  Expect(watch.Now(4) == Pending::kOpen, "the cropper waits");
  Expect(GST_OBJECT_REFCOUNT_VALUE(cropper) == 1, "the watch holds no reference of the cropper");
  gst_object_unref(cropper);
  Expect(watch.Now(4) == Pending::kNone, "a cropper that is gone waits for nobody");
  Expect(watch.Now(4) == Pending::kNone, "asked again");
  // An element that has no such property says nothing.
  GstElement* const plain = GST_ELEMENT(gst_object_ref_sink(g_object_new(GST_TYPE_BIN, nullptr)));
  Make(watch, plain, false);
  Expect(watch.Now(4) == Pending::kNone, "an element without the cropper's property");
  Make(watch, plain, true);
  Expect(watch.Now(0) == Pending::kFirstPicture && watch.Now(1) == Pending::kNone, "and its first picture");
  watch.Forget();
  gst_object_unref(plain);
}

// What the watch cannot see: a request. The cropper's property is write-only, and no notification is raised
// for one.
void ARequestIsNotSeen() {
  SelectionWatch& watch = SelectionWatch::OfTheRun();
  StandInCropper* const cropper = MakeCropper();
  g_signal_connect(cropper, "notify", G_CALLBACK(Notified), nullptr);
  Make(watch, GST_ELEMENT(cropper), false);
  g_object_set(cropper, "scoreboard-reselect", TRUE, nullptr);
  Expect(g_atomic_int_get(&cropper->requested) == 1, "the stand-in took the request");
  Expect(notified == 0, "a write-only property raises no notification");
  Expect(watch.Now(5) == Pending::kNone, "a request is not pending to the watch until its page is said");
  watch.Forget();
  gst_object_unref(cropper);
}

void TheLines() {
  Expect(SelectionWatch::WhyNoSeek(Pending::kNone) == nullptr, "no line where nothing is pending");
  Expect(
      std::string(SelectionWatch::WhyNoSeek(Pending::kOpen)) ==
          "A seek is not taken while the scoreboard's corners are being chosen: the selector is open\n",
      "the line of an open page");
  Expect(
      std::string(SelectionWatch::WhyNoSeek(Pending::kFirstPicture)) ==
          "A seek is not taken before the first picture of a launch that asks for the scoreboard's corners there\n",
      "the line of a first picture that is owed");
}

// Edges from one thread, questions from another, and the cropper's flag from a third: every answer is one of
// the three, and when all is quiet again nothing is pending.
void TwoThreads() {
  SelectionWatch& watch = SelectionWatch::OfTheRun();
  StandInCropper* const cropper = MakeCropper();
  Make(watch, GST_ELEMENT(cropper), true);
  std::atomic<bool> stop{false};
  std::atomic<int> wrong{0};
  std::thread edges([&] {
    for (int turn = 0; turn < 20000; ++turn) {
      watch.Phase(true);
      watch.Phase(false);
    }
  });
  std::thread flag([&] {
    for (int turn = 0; turn < 20000; ++turn)
      Waits(cropper, turn % 2 == 0);
    Waits(cropper, false);
  });
  std::thread asks([&] {
    while (!stop) {
      const Pending now = watch.Now(0);
      if (now != Pending::kOpen && now != Pending::kFirstPicture)
        ++wrong;
    }
  });
  edges.join();
  flag.join();
  stop = true;
  asks.join();
  Expect(wrong == 0, "with no picture out the answer is the page or the first picture: " + std::to_string(wrong));
  Expect(watch.Now(0) == Pending::kFirstPicture, "quiet again: the first picture is owed");
  Expect(watch.Now(2) == Pending::kNone, "and out");
  watch.Forget();
  gst_object_unref(cropper);
}

} // namespace

int main(int argc, char* argv[]) {
  // No plugin is asked for: GStreamer is given no path to scan and a registry of the test's own.
  const char* const scratch = std::getenv("TEST_TMPDIR");
  const std::string registry = std::string(scratch && *scratch ? scratch : "/tmp") + "/selection-watch-registry.bin";
  g_setenv("GST_REGISTRY", registry.c_str(), TRUE);
  g_setenv("GST_PLUGIN_SYSTEM_PATH_1_0", "", TRUE);
  g_setenv("GST_PLUGIN_PATH_1_0", "", TRUE);
  g_setenv("GST_REGISTRY_FORK", "no", TRUE);
  gst_init(&argc, &argv);
  ThePage();
  TheFirstPicture();
  APipelineMadeMeanwhile();
  WithoutACropper();
  ARequestIsNotSeen();
  TheLines();
  TwoThreads();
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
