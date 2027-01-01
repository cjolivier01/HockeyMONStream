// The kept detector (PreparedDetector.h): who holds a reference when, what a take of another request
// leaves, what a second keep and a release let go, and the builder's own path: a builder is given the
// kept detector where it is free, and the slot keeps it for a graph that is made again; a builder that
// finds nothing kept for its request, or finds the kept detector in a bin, makes its detector and says so
// in one line; a release lets go of a kept detector only where it is free (unit 25b). The detectors here
// are stand-in elements that count their own ends. The launch's maker is asked only for what it refuses
// before it reaches a device: an inference file it cannot read, a stop, and what the AMD launcher's
// detector refuses of a file, which shows that the request's interval, component and tiling are what it
// compiles from. What it makes on a device is amd_program_bins_graph_test's. With a model cache the
// maker requires the launch's VA plugin first (unit 25b): asked here in a registry without that plugin
// and with a stand-in for it. The text streams' format state is kept over a detector's making (unit 30m's
// second part): asked with a stand-in that leaves the three streams as the SDK's compile leaves std::cout,
// and of the launch's maker through the one thing the launcher's detector calls back before a device.
// No GPU is needed, and GStreamer scans no plugin: its registry is this test's own and empty.
// docs/gpu-backend-one-application-plan.md, units 25 and 25b.
#include <glib/gstdio.h>
#include <gst/gst.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/PreparedDetector.h"

namespace {
namespace fs = std::filesystem;
using hm::application::amd::DetectorFor;
using hm::application::amd::DetectorHoused;
using hm::application::amd::DetectorMaker;
using hm::application::amd::DetectorRequest;
using hm::application::amd::KeepDetector;
using hm::application::amd::MakeWithStreamFormatsKept;
using hm::application::amd::PanoramaDetectorMaker;
using hm::application::amd::ReleaseDetector;
using hm::application::amd::ShareDetector;
using hm::application::amd::TakeDetector;

int failures = 0;
int checked = 0;
std::atomic<int> complaints{0};

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

// What `call` writes to stderr while it runs.
std::string Said(const std::function<void()>& call) {
  std::fflush(stderr);
  FILE* file = std::tmpfile();
  const int saved = dup(STDERR_FILENO);
  dup2(fileno(file), STDERR_FILENO);
  call();
  std::fflush(stderr);
  dup2(saved, STDERR_FILENO);
  close(saved);
  std::string text;
  std::rewind(file);
  char buffer[4096];
  for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, file)) > 0;)
    text.append(buffer, count);
  std::fclose(file);
  return text;
}

// A stand-in detector: an element that says when it ends.
std::atomic<int> ended{0};
GstElement* StandIn() {
  GstElement* element = gst_bin_new(nullptr);
  g_object_weak_ref(G_OBJECT(element), [](gpointer, GObject*) { ++ended; }, nullptr);
  return element;
}

int References(GstElement* element) {
  return GST_OBJECT_REFCOUNT_VALUE(element);
}

DetectorRequest Request(const std::string& file) {
  DetectorRequest request;
  request.inference_file = file;
  request.interval = 0;
  request.component = 1;
  return request;
}

void TestTheSlot() {
  const DetectorRequest request = Request("/detectors/one.yaml");
  ReleaseDetector();
  Expect(TakeDetector(request) == nullptr, "nothing is kept at first");

  // A new element: the slot's reference is the element's own first one.
  ended = 0;
  GstElement* first = StandIn();
  Expect(g_object_is_floating(first) && References(first) == 1, "a new element has its floating reference");
  KeepDetector(request, first);
  Expect(!g_object_is_floating(first) && References(first) == 1, "the slot holds a new element by its one reference");
  Expect(TakeDetector(request) == first, "the builder takes what was kept for its request");
  Expect(References(first) == 1 && ended == 0, "the reference is the builder's now, and the element lives");
  Expect(TakeDetector(request) == nullptr, "the slot is empty after a take");
  gst_object_unref(first);
  Expect(ended == 1, "the builder's reference was the last");

  // An element that somebody already holds: the slot holds one reference more.
  ended = 0;
  GstElement* held = GST_ELEMENT(gst_object_ref_sink(StandIn()));
  KeepDetector(request, held);
  Expect(References(held) == 2, "the slot holds an element that is held already by a reference of its own");
  ReleaseDetector();
  Expect(References(held) == 1 && ended == 0, "a release lets the slot's reference go and no other");
  ReleaseDetector();
  Expect(References(held) == 1, "a second release lets nothing go");
  Expect(TakeDetector(request) == nullptr, "nothing is kept after a release");
  gst_object_unref(held);
  Expect(ended == 1, "the holder's reference was the last");

  // A release ends a detector nobody took.
  ended = 0;
  KeepDetector(request, StandIn());
  Expect(ended == 0, "a kept detector lives");
  ReleaseDetector();
  Expect(ended == 1, "a release ends a detector nobody took");

  // Another request takes nothing and leaves what is kept.
  ended = 0;
  GstElement* kept = StandIn();
  KeepDetector(request, kept);
  DetectorRequest other = request;
  other.inference_file = "/detectors/other.yaml";
  Expect(TakeDetector(other) == nullptr, "another file's request takes nothing");
  other = request;
  other.interval = 2;
  Expect(TakeDetector(other) == nullptr, "another interval's request takes nothing");
  other = request;
  other.component.reset();
  Expect(TakeDetector(other) == nullptr, "a request without the component takes nothing");
  other = request;
  other.device = 1;
  Expect(TakeDetector(other) == nullptr, "another device's request takes nothing");
  other = request;
  other.tiling = hm::detection::TileInferenceSettings{0.2, 0.5f};
  Expect(TakeDetector(other) == nullptr, "a tiled request takes nothing");
  Expect(ended == 0 && References(kept) == 1, "what is kept stays through takes of other requests");
  Expect(TakeDetector(request) == kept, "and is there for its own request");
  gst_object_unref(kept);
  Expect(ended == 1, "the taken detector ends with the builder's reference");

  // A second keep lets the first go and is kept under its own request.
  ended = 0;
  GstElement* earlier = StandIn();
  GstElement* later = StandIn();
  const DetectorRequest second = Request("/detectors/two.yaml");
  KeepDetector(request, earlier);
  KeepDetector(second, later);
  Expect(ended == 1, "a second keep ends the detector kept before");
  Expect(TakeDetector(request) == nullptr, "the first request's detector is gone");
  Expect(TakeDetector(second) == later, "the second is kept under the second request");
  gst_object_unref(later);
  Expect(ended == 2, "both have ended");
}

void TestTheBuildersPath() {
  const DetectorRequest request = Request("/detectors/one.yaml");
  const std::string line =
      "The AMD application prepares the detector of /detectors/one.yaml as its bin is built: none was kept for it\n";
  int made = 0;
  DetectorRequest asked;
  GstElement* product = nullptr;
  const DetectorMaker make = [&](const DetectorRequest& wanted) -> absl::StatusOr<GstElement*> {
    ++made;
    asked = wanted;
    product = StandIn();
    return product;
  };

  // What model preparation kept is given to the builder: nothing is made and nothing is said. The slot
  // keeps its own reference beside the builder's.
  ended = 0;
  GstElement* kept = StandIn();
  KeepDetector(request, kept);
  absl::StatusOr<GstElement*> detector = nullptr;
  std::string said = Said([&] { detector = DetectorFor(request, make); });
  Expect(detector.ok() && *detector == kept && made == 0, "a builder is given the detector kept for its request");
  Expect(said.empty(), "and says nothing: " + said);
  Expect(
      References(kept) == 2 && !g_object_is_floating(kept),
      "by a reference of its own beside the slot's, and not floating");
  // The builder lets its reference go and says it is done: the detector is kept still, and free.
  gst_object_unref(kept);
  DetectorHoused(kept);
  Expect(References(kept) == 1 && ended == 0, "the slot's reference keeps it");
  Expect(TakeDetector(request) == kept, "and it is still the request's");
  gst_object_unref(kept);
  Expect(ended == 1, "the slot's reference was the last");

  // Nothing is kept: the builder makes its detector and says so in one line.
  ended = 0;
  said = Said([&] { detector = DetectorFor(request, make); });
  Expect(detector.ok() && made == 1 && *detector == product, "a builder with nothing kept makes its detector");
  Expect(asked == request, "from its own request");
  Expect(said == line, "and says so in one line: " + said);
  Expect(
      detector.ok() && References(*detector) == 1 && !g_object_is_floating(*detector),
      "what it made is the builder's by one reference that is not floating");
  Expect(TakeDetector(request) == nullptr, "what a builder makes for itself is not kept");
  gst_object_unref(*detector);
  Expect(ended == 1, "and ends with the builder's reference");

  // What is kept is another request's: the builder makes its own, and the kept one stays.
  ended = 0;
  made = 0;
  const DetectorRequest other = Request("/detectors/other.yaml");
  GstElement* others = StandIn();
  KeepDetector(other, others);
  said = Said([&] { detector = DetectorFor(request, make); });
  Expect(detector.ok() && made == 1 && *detector == product && *detector != others, "another request's is not taken");
  Expect(said == line, "the builder says that it makes its own: " + said);
  Expect(ended == 0 && References(others) == 1, "the other request's detector stays kept");
  gst_object_unref(*detector);
  Expect(TakeDetector(other) == others, "and is there for its request");
  gst_object_unref(others);
  Expect(ended == 2, "both have ended");

  // A maker that fails: its status, after the line; nothing is kept.
  const DetectorMaker fails = [](const DetectorRequest&) -> absl::StatusOr<GstElement*> {
    return absl::InvalidArgumentError("Program detector preparation: no such model");
  };
  said = Said([&] { detector = DetectorFor(request, fails); });
  Expect(
      detector.status().code() == absl::StatusCode::kInvalidArgument &&
          detector.status().message() == "Program detector preparation: no such model",
      "a maker's failure is the builder's: " + detector.status().ToString());
  Expect(said == line, "the line is said before the maker is asked: " + said);
  Expect(TakeDetector(request) == nullptr, "nothing is kept after a failure");

  // A maker that hands back no element.
  const DetectorMaker nothing = [](const DetectorRequest&) -> absl::StatusOr<GstElement*> { return nullptr; };
  said = Said([&] { detector = DetectorFor(request, nothing); });
  Expect(
      detector.status().code() == absl::StatusCode::kInternal &&
          detector.status().message() == "The detector of /detectors/one.yaml was made as no element",
      "a maker that hands back no element is refused: " + detector.status().ToString());
}

// A bin of a test's own around a kept detector, as a builder houses it: the bin holds a reference of its
// own, and the builder's is let go.
GstElement* Housed(GstElement* detector) {
  GstElement* bin = gst_bin_new(nullptr);
  const bool added = gst_bin_add(GST_BIN(bin), detector);
  gst_object_unref(detector);
  DetectorHoused(detector);
  Expect(added && GST_OBJECT_PARENT(detector) == GST_OBJECT(bin), "the detector stands in the builder's bin");
  return bin;
}

// The kept detector for a graph that is made again (unit 25b): the slot keeps it while its bin has it, a
// release lets go only of a detector that is free, and the builder of the next graph is given the same
// element.
void TestAGraphMadeAgain() {
  const DetectorRequest request = Request("/detectors/one.yaml");
  const std::string line =
      "The AMD application prepares the detector of /detectors/one.yaml as its bin is built: none was kept for it\n";
  int made = 0;
  GstElement* product = nullptr;
  const DetectorMaker make = [&](const DetectorRequest&) -> absl::StatusOr<GstElement*> {
    ++made;
    product = StandIn();
    return product;
  };
  ReleaseDetector();

  // The application's order around a graph that is made again: the models are prepared; the first graph
  // is built; the application releases what was prepared, before the graph plays; the graph is destroyed
  // and built again; the pass ends and the application releases again, behind the graph's destruction.
  {
    ended = 0;
    made = 0;
    GstElement* kept = StandIn();
    KeepDetector(request, kept);
    absl::StatusOr<GstElement*> detector = nullptr;
    std::string said = Said([&] { detector = DetectorFor(request, make); });
    Expect(detector.ok() && *detector == kept && made == 0 && said.empty(), "the first graph's builder is given it");
    GstElement* first = Housed(kept);
    Expect(References(kept) == 2, "the bin's reference and the slot's hold it");
    // The first release: the detector stands in the first graph and stays kept.
    ReleaseDetector();
    Expect(References(kept) == 2 && ended == 0, "a release while a bin has it lets nothing go");
    // While that graph stands a second builder is given none, and makes its own.
    said = Said([&] { detector = DetectorFor(request, make); });
    Expect(
        detector.ok() && *detector == product && *detector != kept && made == 1 && said == line,
        "a builder that asks while the first bin stands makes one and says so: " + said);
    gst_object_unref(*detector);
    Expect(ended == 1 && References(kept) == 2, "what it made is its own, and the kept one is as it was");
    // The graph is destroyed: the detector is free, and kept.
    gst_object_unref(first);
    Expect(ended == 1 && References(kept) == 1 && GST_OBJECT_PARENT(kept) == nullptr, "the slot keeps it past its bin");
    // The graph is built again: the same element, the maker not asked, nothing said.
    said = Said([&] { detector = DetectorFor(request, make); });
    Expect(
        detector.ok() && *detector == kept && made == 1 && said.empty(),
        "the builder of the graph made again is given the same element, and says nothing: " + said);
    GstElement* second = Housed(kept);
    // And a third time, as a second seek or a second restart does.
    gst_object_unref(second);
    said = Said([&] { detector = DetectorFor(request, make); });
    Expect(detector.ok() && *detector == kept && made == 1 && said.empty(), "and of a graph made a third time");
    GstElement* third = Housed(kept);
    gst_object_unref(third);
    Expect(ended == 1 && References(kept) == 1, "it is still kept when the last graph is gone");
    // The pass ends: the release finds it free and lets it go, with its last reference.
    ReleaseDetector();
    Expect(ended == 2, "the release at the pass's end lets it go: " + std::to_string(ended));
    Expect(TakeDetector(request) == nullptr, "and nothing is kept after it");
    ReleaseDetector();
    Expect(ended == 2, "a release with nothing kept lets nothing go");
  }
  // A detector no bin took is let go by the first release, as before.
  {
    ended = 0;
    KeepDetector(request, StandIn());
    ReleaseDetector();
    Expect(ended == 1, "a release lets go of a detector no builder asked for");
  }
  // A builder that was handed the detector and has not housed it yet: no other builder is given it and
  // no release lets it go, until the first says it is done.
  {
    ended = 0;
    made = 0;
    GstElement* kept = StandIn();
    KeepDetector(request, kept);
    GstElement* shared = ShareDetector(request);
    Expect(shared == kept && References(kept) == 2, "a builder is handed the kept detector");
    Expect(ShareDetector(request) == nullptr, "a second builder is handed nothing while the first has not housed it");
    ReleaseDetector();
    Expect(References(kept) == 2 && ended == 0, "and a release meanwhile lets nothing go");
    // The word of a builder about another element changes nothing.
    GstElement* other = GST_ELEMENT(gst_object_ref_sink(StandIn()));
    DetectorHoused(other);
    DetectorHoused(nullptr);
    Expect(ShareDetector(request) == nullptr, "another element's builder does not free it");
    gst_object_unref(other);
    // The first builder gives up: its reference goes, and the detector is free again.
    gst_object_unref(shared);
    DetectorHoused(kept);
    shared = ShareDetector(request);
    Expect(shared == kept, "once the builder says it is done, the next is handed it");
    gst_object_unref(shared);
    DetectorHoused(kept);
    // Another request's builder is handed nothing, whatever the detector's state.
    Expect(ShareDetector(Request("/detectors/other.yaml")) == nullptr, "another request is handed nothing");
    ReleaseDetector();
    Expect(ended == 2, "both stand-ins have ended: " + std::to_string(ended));
  }
  // Free is in no bin AND in NULL: a detector that has no parent and is not in NULL is neither handed to
  // a builder nor let go.
  {
    ended = 0;
    GstElement* kept = StandIn();
    KeepDetector(request, kept);
    Expect(
        gst_element_set_state(kept, GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS,
        "the stand-in goes to READY outside a bin");
    Expect(ShareDetector(request) == nullptr, "a detector that is not in NULL is handed to no builder");
    ReleaseDetector();
    Expect(ended == 0 && TakeDetector(request) == kept, "and a release keeps it");
    KeepDetector(request, kept);
    gst_object_unref(kept);
    gst_element_set_state(kept, GST_STATE_NULL);
    GstElement* shared = ShareDetector(request);
    Expect(shared == kept, "back in NULL it is free");
    gst_object_unref(shared);
    DetectorHoused(kept);
    ReleaseDetector();
    Expect(ended == 1, "and a release lets it go");
  }
  // A detector that is in NULL and on its way to another state is not free either.
  {
    ended = 0;
    GstElement* kept = StandIn();
    KeepDetector(request, kept);
    GST_OBJECT_LOCK(kept);
    GST_STATE_PENDING(kept) = GST_STATE_READY;
    GST_OBJECT_UNLOCK(kept);
    Expect(ShareDetector(request) == nullptr, "a detector with a change of state under way is handed to no builder");
    ReleaseDetector();
    Expect(ended == 0, "and a release keeps it");
    GST_OBJECT_LOCK(kept);
    GST_STATE_PENDING(kept) = GST_STATE_VOID_PENDING;
    GST_OBJECT_UNLOCK(kept);
    ReleaseDetector();
    Expect(ended == 1, "once the change is over a release lets it go");
  }
  // A detector kept anew while a builder was housing the one before: the new one is free for its builder.
  {
    ended = 0;
    GstElement* earlier = StandIn();
    KeepDetector(request, earlier);
    GstElement* shared = ShareDetector(request);
    Expect(shared == earlier, "a builder is handed the first");
    GstElement* later = StandIn();
    KeepDetector(request, later);
    GstElement* next = ShareDetector(request);
    Expect(next == later, "a detector kept anew is handed to its builder, whatever the first builder was about");
    // The first builder's word, late, is about an element that is no longer kept: it changes nothing.
    DetectorHoused(shared);
    Expect(ShareDetector(request) == nullptr, "the first builder's late word does not free the second for another");
    gst_object_unref(shared);
    Expect(ended == 1, "the first ends with its builder's reference");
    gst_object_unref(next);
    DetectorHoused(later);
    ReleaseDetector();
    Expect(ended == 2, "and the second with the release");
  }
  // A second pass keeps a detector anew while the first still stands in a graph: the first is let go of
  // by the slot and ends with its bin; the second is the one that is kept.
  {
    ended = 0;
    GstElement* earlier = StandIn();
    KeepDetector(request, earlier);
    GstElement* shared = ShareDetector(request);
    GstElement* bin = Housed(shared);
    GstElement* later = StandIn();
    KeepDetector(request, later);
    Expect(
        ended == 0 && References(earlier) == 1, "the detector kept before lives on in its bin, by the bin's reference");
    Expect(ShareDetector(request) == later, "the builder of the second pass is handed the second");
    gst_object_unref(later);
    DetectorHoused(later);
    gst_object_unref(bin);
    Expect(ended == 1, "the first ends with its bin");
    ReleaseDetector();
    Expect(ended == 2, "and the second with the release");
  }
}

// Two builders that ask at once for one kept detector: one is given it, the other makes its own.
void TestTwoBuildersAtOnce() {
  const DetectorRequest request = Request("/detectors/one.yaml");
  ReleaseDetector();
  ended = 0;
  const int before = complaints;
  constexpr int kRounds = 2000;
  std::atomic<int> made{0}, given{0}, wrong{0};
  const DetectorMaker make = [&](const DetectorRequest&) -> absl::StatusOr<GstElement*> {
    ++made;
    return StandIn();
  };
  for (int round = 0; round < kRounds; ++round) {
    GstElement* kept = StandIn();
    KeepDetector(request, kept);
    std::atomic<bool> go{false};
    std::atomic<int> asked{0};
    const auto build = [&] {
      while (!go)
        std::this_thread::yield();
      GstElement* detector = ShareDetector(request);
      if (detector) {
        ++given;
        if (detector != kept)
          ++wrong;
      } else {
        const absl::StatusOr<GstElement*> own = make(request);
        detector = GST_ELEMENT(gst_object_ref_sink(*own));
      }
      // Both have asked before either goes on: neither can be done before the other asks.
      ++asked;
      while (asked < 2)
        std::this_thread::yield();
      // The builder houses what it has in a bin of its own, says it is done, and its graph is destroyed.
      GstElement* bin = gst_bin_new(nullptr);
      if (!gst_bin_add(GST_BIN(bin), detector))
        ++wrong;
      gst_object_unref(detector);
      DetectorHoused(detector);
      gst_object_unref(bin);
    };
    std::thread one(build), two(build);
    go = true;
    one.join();
    two.join();
    ReleaseDetector();
  }
  Expect(
      given == kRounds && made == kRounds && wrong == 0,
      "of two builders at once one is given the kept detector and the other makes one, every time: given " +
          std::to_string(given) + ", made " + std::to_string(made) + ", wrong " + std::to_string(wrong));
  Expect(ended == 2 * kRounds, "and every detector ended once: " + std::to_string(ended));
  Expect(complaints == before, "and GLib complained of no reference and no parent");
}

// The slot under two threads' keeps, takes and releases: every stand-in ends once.
void TestTwoThreads() {
  ReleaseDetector();
  ended = 0;
  const int before = complaints;
  constexpr int kRounds = 3000;
  std::atomic<int> made{0};
  const auto work = [&](int thread) {
    const DetectorRequest own = Request("/detectors/" + std::to_string(thread) + ".yaml");
    for (int round = 0; round < kRounds; ++round) {
      GstElement* element = gst_bin_new(nullptr);
      g_object_weak_ref(G_OBJECT(element), [](gpointer, GObject*) { ++ended; }, nullptr);
      ++made;
      KeepDetector(own, element);
      if (GstElement* taken = TakeDetector(own))
        gst_object_unref(taken);
      if (round % 5 == 0)
        ReleaseDetector();
    }
  };
  std::vector<std::thread> threads;
  for (int thread = 0; thread < 4; ++thread)
    threads.emplace_back(work, thread);
  for (auto& thread : threads)
    thread.join();
  ReleaseDetector();
  Expect(made == 4 * kRounds && ended == made, "every detector of four threads ended once: " + std::to_string(ended));
  Expect(complaints == before, "and GLib complained of no reference");
}

void Write(const fs::path& file, const std::string& text) {
  fs::create_directories(file.parent_path());
  std::ofstream(file, std::ios::binary) << text;
}

// The launch's maker, as far as no device is asked.
void TestTheLaunchsMaker(const fs::path& directory) {
  const std::string properties =
      "property:\n  model-color-format: 0\n  network-type: 0\n  process-mode: 1\n  cluster-mode: 2\n"
      "  interval: 0\n  gie-unique-id: 1\n";
  Write(directory / "detector.yaml", properties + "class-attrs-all: {}\n");
  Write(directory / "prebuilt.yaml", properties + "class-attrs-all: {}\nhstream-prebuilt-precision: bf16\n");
  int stops = 0;
  const DetectorMaker make = PanoramaDetectorMaker(4096, std::nullopt, [&] {
    ++stops;
    return false;
  });
  const auto refused = [&](const DetectorRequest& request, absl::StatusCode code, const std::string& message) {
    absl::StatusOr<GstElement*> detector = make(request);
    Expect(
        detector.status().code() == code && detector.status().message() == message,
        "the launch's maker refuses with: " + detector.status().ToString());
  };

  DetectorRequest request;
  request.inference_file = directory / "absent.yaml";
  {
    const auto detector = make(request);
    Expect(
        detector.status().code() == absl::StatusCode::kInvalidArgument &&
            detector.status().message().rfind("The detector's inference file " + request.inference_file.string(), 0) ==
                0 &&
            stops == 0,
        "an inference file that cannot be read is refused before the detector is asked: " +
            detector.status().ToString());
  }
  // What the AMD launcher's detector refuses of a file, in its words.
  request.inference_file = directory / "prebuilt.yaml";
  refused(
      request,
      absl::StatusCode::kInvalidArgument,
      "Program detector preparation: AMD does not load prebuilt TensorRT precisions");
  Expect(stops > 0, "the launcher's detector asks whether the launch was stopped");
  // The request's component, interval and tiling are what it compiles from: each is refused where the
  // launcher's detector refuses it, and the file alone, which has neither fault, is not refused for them.
  request.inference_file = directory / "detector.yaml";
  request.component = 0;
  refused(
      request,
      absl::StatusCode::kInvalidArgument,
      "Program detector preparation: Primary detector ID must be positive");
  request.component.reset();
  request.interval = 3;
  request.tiling = hm::detection::TileInferenceSettings{0.2, 0.5f};
  refused(
      request,
      absl::StatusCode::kInvalidArgument,
      "Program detector preparation: Tiled primary inference requires interval zero and a nonreserved detector ID");
  request.tiling.reset();
  {
    const auto detector = make(request);
    const std::string message(detector.status().message());
    Expect(
        !detector.ok() && message.find("interval") == std::string::npos &&
            message.find("detector ID") == std::string::npos,
        "the file with an interval and no tiling is refused for neither: " + detector.status().ToString());
  }
  // A launch that was stopped.
  const DetectorMaker stopped = PanoramaDetectorMaker(4096, std::nullopt, [] { return true; });
  {
    const auto detector = stopped(request);
    Expect(
        detector.status().code() == absl::StatusCode::kCancelled &&
            detector.status().message() == "Detector preparation cancelled",
        "a stopped launch's detector is not made: " + detector.status().ToString());
  }
}

// The launch's VA plugin, required before the model cache is asked (unit 25b): the cache names a compiled
// detector by the libraries the process has loaded, and the AMD launcher has that plugin loaded when it
// asks. Every row above made its detector without a cache, in a registry that has no VA plugin: a launch
// without a cache requires nothing. With a cache the requirement comes first.
void TestTheVaPluginBeforeTheCache(const fs::path& directory) {
  using hm::application::amd::RequireVaPlugin;
  const fs::path cache_directory = directory / "model-cache";
  const hm::gpu::MigraphxCacheConfig cache{cache_directory, 1 << 20};
  int stops = 0;
  const DetectorMaker make = PanoramaDetectorMaker(4096, cache, [&] {
    ++stops;
    return false;
  });
  const std::string missing = "GStreamer plugin va is missing from the registry";
  {
    const absl::Status required = RequireVaPlugin();
    Expect(
        absl::IsNotFound(required) && required.message() == missing,
        "a registry without the VA plugin does not meet the requirement: " + required.ToString());
  }
  DetectorRequest request;
  // An inference file that cannot be read is refused before the plugin is required.
  request.inference_file = directory / "absent.yaml";
  {
    const auto detector = make(request);
    Expect(
        detector.status().code() == absl::StatusCode::kInvalidArgument &&
            detector.status().message().rfind("The detector's inference file " + request.inference_file.string(), 0) ==
                0,
        "an inference file that cannot be read comes before the plugin: " + detector.status().ToString());
  }
  // A file that reads: the requirement's own words, and the launcher's detector, which would refuse this
  // file, is not asked: it asks whether the launch was stopped, and nobody did. The cache is not made.
  request.inference_file = directory / "prebuilt.yaml";
  {
    const auto detector = make(request);
    Expect(
        absl::IsNotFound(detector.status()) && detector.status().message() == missing && stops == 0,
        "with a cache the VA plugin is required before the detector is asked: " + detector.status().ToString() +
            ", stops asked " + std::to_string(stops));
    Expect(!fs::exists(cache_directory), "and the cache is not asked");
  }
  // A VA plugin in the registry, a stand-in of this test's that counts as loaded: the requirement holds,
  // and the launcher's detector is asked next and refuses the file in its own words.
  Expect(
      gst_plugin_register_static(
          GST_VERSION_MAJOR,
          GST_VERSION_MINOR,
          "va",
          "A stand-in for the VA plugin",
          [](GstPlugin*) -> gboolean { return TRUE; },
          "1.0",
          "LGPL",
          "hstream",
          "hstream",
          "https://github.com/cjolivier01/HockeyMONStream"),
      "a stand-in VA plugin is registered");
  {
    const absl::Status required = RequireVaPlugin();
    Expect(required.ok(), "a registry with the VA plugin meets the requirement: " + required.ToString());
    const auto detector = make(request);
    Expect(
        detector.status().code() == absl::StatusCode::kInvalidArgument &&
            detector.status().message() ==
                "Program detector preparation: AMD does not load prebuilt TensorRT precisions" &&
            stops > 0,
        "with the plugin there the launcher's detector is asked: " + detector.status().ToString());
    Expect(!fs::exists(cache_directory), "which refuses the file before it asks the cache");
  }
}
} // namespace

// The process's three text streams, and the format state of each: its flags and its precision.
std::array<std::ostream*, 3> Streams() {
  return {&std::cout, &std::cerr, &std::clog};
}
struct Formats {
  std::array<std::ios_base::fmtflags, 3> flags;
  std::array<std::streamsize, 3> precision;
  bool operator==(const Formats& other) const {
    return flags == other.flags && precision == other.precision;
  }
};
Formats StreamFormats() {
  Formats formats;
  for (size_t index = 0; index < 3; ++index) {
    formats.flags[index] = Streams()[index]->flags();
    formats.precision[index] = Streams()[index]->precision();
  }
  return formats;
}
void PutBack(const Formats& formats) {
  for (size_t index = 0; index < 3; ++index) {
    Streams()[index]->flags(formats.flags[index]);
    Streams()[index]->precision(formats.precision[index]);
  }
}
// What the SDK's compile of a model leaves on std::cout, left on all three: fixed notation, two decimals. And
// one flag that is none of the notation's (the decimal point always shown), which the compile does not set:
// with it the rows hold that every flag is put back, and not the notation's alone.
void LeaveFixed() {
  for (std::ostream* stream : Streams())
    *stream << std::fixed << std::setprecision(2) << std::showpoint;
}
// A half as std::cout would write it now.
std::string AHalf() {
  std::ostringstream text;
  text.flags(std::cout.flags());
  text.precision(std::cout.precision());
  text << 0.5;
  return text.str();
}

// The text streams' format state over a detector's making (MakeWithStreamFormatsKept): what a maker leaves
// on std::cout, std::cerr and std::clog is put back behind it, whatever the maker returns or throws, so that
// a launch whose detector was compiled prints what one whose detector was loaded prints.
void TestTheStreamFormats(const fs::path& directory) {
  const DetectorRequest request = Request("/detectors/one.yaml");
  const Formats at_first = StreamFormats();
  GstElement* product = nullptr;
  int made = 0;
  const DetectorMaker compiles = [&](const DetectorRequest&) -> absl::StatusOr<GstElement*> {
    ++made;
    LeaveFixed();
    product = StandIn();
    return product;
  };
  const auto let_go = [](const absl::StatusOr<GstElement*>& detector) {
    if (detector.ok() && *detector)
      gst_object_unref(gst_object_ref_sink(*detector));
  };
  Expect(AHalf() == "0.5", "a half is written 0.5 at first: " + AHalf());
  // The stand-in alone does what the compile does: the streams stay fixed behind it.
  {
    const auto detector = compiles(request);
    Expect(
        detector.ok() && !(StreamFormats() == at_first) && AHalf() == "0.50",
        "a maker that is asked by itself leaves the streams fixed with two decimals: " + AHalf());
    let_go(detector);
    PutBack(at_first);
  }
  // Asked through the keeper: the detector is the maker's, and the three streams are as before.
  {
    const auto detector = MakeWithStreamFormatsKept(compiles, request);
    Expect(detector.ok() && *detector == product && made == 2, "the maker's detector is handed on");
    Expect(StreamFormats() == at_first, "behind it the three streams' flags and precision are as before");
    Expect(AHalf() == "0.5", "and a half is written as before: " + AHalf());
    let_go(detector);
  }
  // A state that is not a stream's first is kept as it is, and not set to another: the stitching library's
  // precision of 17 on std::cout, scientific notation on std::cerr, hexadecimal with its base on std::clog.
  std::cout << std::setprecision(17);
  std::cerr << std::scientific;
  std::clog << std::hex << std::showbase;
  const Formats set = StreamFormats();
  Expect(!(set == at_first), "the three streams are in a state of the test's");
  {
    const auto detector = MakeWithStreamFormatsKept(compiles, request);
    Expect(detector.ok() && StreamFormats() == set, "a state that was set before is the state behind it");
    Expect(AHalf() == "0.5" && std::cout.precision() == 17, "with the precision it had: " + AHalf());
    let_go(detector);
  }
  // A maker that fails, and one that throws: its status and its exception are the caller's, and the streams
  // are as before all the same.
  {
    const DetectorMaker fails = [](const DetectorRequest&) -> absl::StatusOr<GstElement*> {
      LeaveFixed();
      return absl::InvalidArgumentError("Program detector preparation: no such model");
    };
    const auto detector = MakeWithStreamFormatsKept(fails, request);
    Expect(
        detector.status().code() == absl::StatusCode::kInvalidArgument &&
            detector.status().message() == "Program detector preparation: no such model",
        "a maker's failure is handed on: " + detector.status().ToString());
    Expect(StreamFormats() == set, "behind a maker that failed the streams are as before");
    const DetectorMaker throws = [](const DetectorRequest&) -> absl::StatusOr<GstElement*> {
      LeaveFixed();
      throw std::runtime_error("the compile threw");
    };
    bool thrown = false;
    try {
      (void)MakeWithStreamFormatsKept(throws, request);
    } catch (const std::runtime_error& error) {
      thrown = std::string(error.what()) == "the compile threw";
    }
    Expect(thrown, "a maker's exception passes");
    Expect(StreamFormats() == set, "behind a maker that threw the streams are as before");
  }
  PutBack(at_first);
  // The launch's maker keeps the state over the launcher's own detector. No device is reached here: what
  // that detector calls back before one is the launch's question whether it was stopped, and a question
  // that leaves the streams fixed, as a compile inside that call does, leaves nothing behind the maker.
  {
    int asked = 0;
    const DetectorMaker stopped = PanoramaDetectorMaker(4096, std::nullopt, [&] {
      ++asked;
      LeaveFixed();
      return true;
    });
    DetectorRequest readable;
    readable.inference_file = directory / "detector.yaml";
    readable.interval = 3;
    const auto detector = stopped(readable);
    Expect(
        detector.status().code() == absl::StatusCode::kCancelled && asked > 0,
        "the launch's maker asked its question inside the launcher's detector: " + detector.status().ToString());
    Expect(
        StreamFormats() == at_first && AHalf() == "0.5",
        "behind the launch's maker the streams are as before: " + AHalf());
  }
  PutBack(at_first);
}

int main(int argc, char** argv) {
  // A registry of this program's own with nothing to scan.
  const char* const scratch = g_getenv("TEST_TMPDIR");
  const fs::path directory =
      fs::path(scratch && *scratch ? scratch : g_get_tmp_dir()) / ("prepared-detector-" + std::to_string(getpid()));
  fs::remove_all(directory);
  fs::create_directories(directory);
  const std::string registry = (directory / "registry.bin").string();
  for (const char* name : {"GST_REGISTRY_1_0", "GST_REGISTRY"})
    g_setenv(name, registry.c_str(), TRUE);
  for (const char* name :
       {"GST_PLUGIN_SYSTEM_PATH_1_0", "GST_PLUGIN_SYSTEM_PATH", "GST_PLUGIN_PATH_1_0", "GST_PLUGIN_PATH"})
    g_setenv(name, "", TRUE);
  gst_init(&argc, &argv);
  // A reference that is given back twice, or an element used after its end, is a complaint of GLib's.
  g_log_set_default_handler(
      [](const gchar* domain, GLogLevelFlags level, const gchar* message, gpointer) {
        if (level & (G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_ERROR)) {
          ++complaints;
          std::cout << "COMPLAINT: " << (domain ? domain : "") << ": " << message << std::endl;
        }
      },
      nullptr);
  TestTheSlot();
  TestTheBuildersPath();
  TestAGraphMadeAgain();
  TestTwoBuildersAtOnce();
  TestTwoThreads();
  TestTheLaunchsMaker(directory);
  TestTheVaPluginBeforeTheCache(directory);
  TestTheStreamFormats(directory);
  Expect(complaints == 0, "GLib and GStreamer complained of nothing: " + std::to_string(complaints));
  ReleaseDetector();
  fs::remove_all(directory);
  // A detector that is still kept when the process ends is left as it is: the slot lets go of nothing
  // then, and the process ends as it would with none kept. This one stands in a bin, which no release
  // would have let go of either.
  {
    GstElement* left = StandIn();
    KeepDetector(Request("/detectors/left.yaml"), left);
    GstElement* shared = ShareDetector(Request("/detectors/left.yaml"));
    Expect(shared == left, "a detector is kept and housed as the process ends");
    Housed(shared);
    ReleaseDetector();
    Expect(TakeDetector(Request("/detectors/left.yaml")) == left, "it is kept still");
    KeepDetector(Request("/detectors/left.yaml"), left);
    gst_object_unref(left);
  }
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
