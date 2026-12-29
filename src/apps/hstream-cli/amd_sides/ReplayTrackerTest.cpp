// A recording's replay in the graph the one application makes for AMD (ReplayTracker.h): the component a
// launch that replays a recording's detections tracks, the AMD launcher's bound on the recording's detector's
// interval in its words, the tracker's bin of such a launch in a graph, and the count of the tracks a
// recording's replay puts on a picture. The recordings are the replay reader's own fixture, a few rows each:
// no media is read and no GPU is asked.
// docs/gpu-backend-one-application-plan.md, unit 31a.
#include <gst/gst.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <new>
#include <set>
#include <string>
#include <vector>

#include "hstream/src/libs/detection/PanoramaDetectionMeta.h"
#include "hstream/src/libs/recording/TelemetryReplayFixture.h"
#include "src/apps/hstream-cli/ModelPreparation.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBins.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBinsTestGraph.h"
#include "src/apps/hstream-cli/amd_sides/ReplayTracker.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"
#include "src/apps/hstream-cli/deepstream_app.h"

namespace {
namespace fs = std::filesystem;
using bins_test::AddFrame;
using bins_test::BusError;
using bins_test::FrameOf;
using bins_test::Game;
using bins_test::Graph;
using hm::application::amd::BuildReplayTrackerBin;
using hm::application::amd::CountReplayedTracks;
using hm::application::amd::CountTracksAt;
using hm::application::amd::ReplayedDetectionsComponent;
using hm::application::amd::TrackObservations;
using hm::detection::Proposal;
using hm::recording::ReplayMode;
using hm::recording::TelemetryReplay;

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

// What `call` writes to a standard stream while it runs.
std::string Said(const std::function<void()>& call, FILE* stream) {
  std::fflush(stream);
  FILE* file = std::tmpfile();
  const int saved = dup(fileno(stream));
  dup2(fileno(file), fileno(stream));
  call();
  std::fflush(stream);
  dup2(saved, fileno(stream));
  close(saved);
  std::string text;
  std::rewind(file);
  char buffer[4096];
  for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, file)) > 0;)
    text.append(buffer, count);
  std::fclose(file);
  return text;
}

constexpr char kLaunchersWords[] = "Recorded detector interval exceeds this tracker's lost-frame budget";
constexpr char kTracksWords[] =
    "The AMD application does not yet support a tracker beside a recording's replayed tracks (create_tracking_bin)";

// The tracker's tuning with a lost-frame budget of `kept` frames.
hm::tracking::TrackerConfig Tuning(uint64_t kept) {
  return {.1f, .6f, .7f, .8f, .5f, .7f, true, kept, 2, 16, 4096};
}

// A recording of the reader's fixture in a directory of its own, whose detector passed `interval` frames by
// and whose objects carry `component`, opened for a replay of `mode`.
std::shared_ptr<TelemetryReplay> Recording(
    const fs::path& directory,
    ReplayMode mode,
    uint64_t interval,
    int component = 1) {
  fs::create_directories(directory);
  YAML::Node configuration = hm::recording::testing::Configuration();
  configuration["pipeline"]["primary-gie"]["interval"] = interval;
  const fs::path database = directory / "recording.db";
  hm::recording::testing::Fixture(database, configuration);
  if (component != 1) {
    // The fixture's detector says component 1 in its archived text: the recording is given another.
    hm::recording::Database db(database.string(), true);
    db.Exec(
        "UPDATE config_events SET artifact_contents = replace(artifact_contents, 'gie-unique-id: 1', "
        "'gie-unique-id: " +
        std::to_string(component) + "')");
  }
  auto opened =
      TelemetryReplay::Open({{mode, "recording.db", "run"}, directory, "game", configuration, 1000000000, {}});
  Expect(opened.ok(), "the fixture's recording opens: " + opened.status().ToString());
  return opened.ok() ? *opened : nullptr;
}

void TestTheComponent(const fs::path& directory) {
  const auto detections = Recording(directory / "detections", ReplayMode::kDetections, 1);
  if (detections) {
    Expect(detections->component_id() == 1 && detections->detector_interval() == 1, "the fixture's recording");
    const auto component = ReplayedDetectionsComponent(*detections, Tuning(2));
    Expect(component.ok() && *component == 1, "a replay of detections tracks the recording's component");
    // The launcher's bound: the recording's interval is less than the frames a lost track is kept.
    const auto at = ReplayedDetectionsComponent(*detections, Tuning(1));
    Expect(
        absl::IsInvalidArgument(at.status()) && at.status().message() == kLaunchersWords,
        "an interval of the lost-frame budget is refused in the launcher's words: " + at.status().ToString());
    const auto past = ReplayedDetectionsComponent(*detections, Tuning(0));
    Expect(
        absl::IsInvalidArgument(past.status()) && past.status().message() == kLaunchersWords,
        "and so is one past it: " + past.status().ToString());
  }
  const auto another = Recording(directory / "another", ReplayMode::kDetections, 0, 7);
  if (another) {
    const auto component = ReplayedDetectionsComponent(*another, Tuning(1));
    Expect(component.ok() && *component == 7, "the component is the recording's own, whatever it is");
  }
  const auto every = Recording(directory / "every", ReplayMode::kDetections, 0);
  if (every) {
    Expect(
        absl::IsInvalidArgument(ReplayedDetectionsComponent(*every, Tuning(0)).status()),
        "a detector that read every frame is refused a budget of no frame, as by the launcher");
    Expect(ReplayedDetectionsComponent(*every, Tuning(1)).ok(), "and tracked under a budget of one");
  }
  const auto tracks = Recording(directory / "tracks", ReplayMode::kTracks, 1);
  if (tracks) {
    const auto component = ReplayedDetectionsComponent(*tracks, Tuning(30));
    Expect(
        absl::IsUnimplemented(component.status()) && component.status().message() == kTracksWords,
        "a tracker beside replayed tracks is refused by name: " + component.status().ToString());
  }
}

// One detection of the test's panorama, as component `component`, on the frame of `buffer`.
void Detect(GstBuffer* buffer, int component) {
  const Proposal box{28, 30, 36, 50, .9f, 0, 0};
  const absl::Status added =
      hm::detection::AddPanoramaDetections(gst_buffer_get_nvds_batch_meta(buffer), component, {}, {box}, true);
  Expect(added.ok(), "a detection is put on the frame: " + added.ToString());
}

void TestTheBin(const fs::path& directory, const Game& game) {
  NvDsTrackerConfig config{};
  config.enable = TRUE;
  // A recording the tracker cannot follow makes no bin, and leaves the struct as it was.
  if (const auto slow = Recording(directory / "slow", ReplayMode::kDetections, 3)) {
    NvDsTrackerBin bin{};
    const absl::Status status = BuildReplayTrackerBin(&config, Tuning(3), *slow, &bin);
    Expect(
        absl::IsInvalidArgument(status) && status.message() == kLaunchersWords,
        "the bin of a recording whose interval is the budget is refused: " + status.ToString());
    Expect(!bin.bin && !bin.tracker, "and nothing is made for it");
  }
  if (const auto tracks = Recording(directory / "bin-tracks", ReplayMode::kTracks, 0)) {
    NvDsTrackerBin bin{};
    const absl::Status status = BuildReplayTrackerBin(&config, Tuning(3), *tracks, &bin);
    Expect(absl::IsUnimplemented(status) && status.message() == kTracksWords, "nor one beside replayed tracks");
    Expect(!bin.bin && !bin.tracker, "and nothing is made for that either");
  }
  // What the builder refuses of a tracker's configuration, it refuses under a replay too.
  if (const auto plain = Recording(directory / "refused", ReplayMode::kDetections, 0)) {
    NvDsTrackerConfig appearance = config;
    appearance.reid_enable = TRUE;
    NvDsTrackerBin bin{};
    const absl::Status status = BuildReplayTrackerBin(&appearance, Tuning(3), *plain, &bin);
    Expect(
        absl::IsUnimplemented(status) && status.message().find("appearance reassociation") != std::string::npos,
        "the tracker's own refusals stand under a replay: " + status.ToString());
    Expect(!bin.bin && !bin.tracker, "with nothing made");
  }
  // The bin of a recording whose objects carry component 7: it tracks those, and passes another's by.
  for (const int detected : {7, 1}) {
    const auto recording = Recording(directory / ("played-" + std::to_string(detected)), ReplayMode::kDetections, 1, 7);
    if (!recording)
      continue;
    NvDsTrackerBin bin{};
    const absl::Status status = BuildReplayTrackerBin(&config, Tuning(2), *recording, &bin);
    Expect(status.ok() && bin.bin && bin.tracker, "the tracker's bin of a replay of detections: " + status.ToString());
    if (!status.ok() || !bin.bin)
      continue;
    gchar* name = gst_object_get_name(GST_OBJECT(bin.bin));
    gchar* element = gst_object_get_name(GST_OBJECT(bin.tracker));
    Expect(
        std::string(name) == "tracking_bin" && std::string(element) == "tracking_tracker",
        "it has the names the application's bin has");
    g_free(name);
    g_free(element);
    hm::application::amd::run::Begin({});
    Graph graph({bin.bin});
    Expect(graph.open, "the bin plays: " + BusError(graph.pipeline));
    bool any_tracked = false;
    guint leaving = 0;
    for (unsigned number = 0; number < 4; ++number) {
      GstBuffer* buffer = gst_buffer_new();
      AddFrame(game, number, buffer);
      Detect(buffer, detected);
      graph.ends.Forget();
      Expect(graph.ends.Push(buffer) == GST_FLOW_OK, "a frame passes the bin: " + BusError(graph.pipeline));
      if (graph.ends.received.size() != 1)
        break;
      NvDsFrameMeta* frame = FrameOf(graph.ends.received.front());
      leaving += frame->num_obj_meta;
      for (GList* node = frame->obj_meta_list; node; node = node->next)
        any_tracked = any_tracked || static_cast<NvDsObjectMeta*>(node->data)->object_id != UNTRACKED_OBJECT_ID;
    }
    if (detected == 7)
      Expect(any_tracked, "the recording's component is tracked: what leaves has an identity");
    else
      Expect(!any_tracked, "a detection of another component is passed by");
    Expect(TrackObservations(bin) == leaving && leaving > 0, "the bin counts what leaves its tracker");
    const std::string last = Said(
        [] {
          hm::application::amd::run::EndOut();
          hm::application::amd::run::SayComplete(true);
        },
        stdout);
    Expect(
        last == "HSTREAM_AMD_COMPLETE frames=0 track-observations=" + std::to_string(leaving) + "\n",
        "and the run's last record says them: " + last);
    Expect(BusError(graph.pipeline).empty(), "no element posted an error");
  }
}

// Pushes `frames` buffers through `feeder`, each a frame with `objects` detections on it.
void Feed(const Game& game, GstPad* feeder, unsigned frames, unsigned objects) {
  for (unsigned number = 0; number < frames; ++number) {
    GstBuffer* buffer = gst_buffer_new();
    AddFrame(game, number, buffer);
    std::vector<Proposal> boxes;
    for (unsigned index = 0; index < objects; ++index)
      boxes.push_back({float(4 + 8 * index), 30, float(8 + 8 * index), 50, .9f, 0, index});
    const absl::Status added =
        hm::detection::AddPanoramaDetections(gst_buffer_get_nvds_batch_meta(buffer), 1, {}, boxes, true);
    Expect(added.ok(), "objects are put on a frame: " + added.ToString());
    Expect(gst_pad_push(feeder, buffer) == GST_FLOW_OK, "the frame passes");
  }
}

// What the run's last record says its tracks were, after `play` has run in a new run.
std::string LastRecord(const std::function<void()>& play) {
  hm::application::amd::run::Begin({});
  play();
  return Said(
      [] {
        hm::application::amd::run::EndOut();
        hm::application::amd::run::SayComplete(true);
      },
      stdout);
}

void TestTheCount(const fs::path& directory, const Game& game) {
  Expect(CountTracksAt(nullptr) == 0, "no pad, no count");
  // A stand-in for the play tracker's bin: a bin whose pad `sink` is a ghost of its one element's, which
  // passes every buffer on as it came.
  const auto stand_in = [] {
    GstElement* bin = gst_bin_new("dsplaytracker_bin");
    GstElement* inside = bins_test::NewStandInDetector();
    gst_bin_add(GST_BIN(bin), inside);
    for (const char* name : {"sink", "src"}) {
      GstPad* pad = gst_element_get_static_pad(inside, name);
      gst_element_add_pad(bin, gst_ghost_pad_new(name, pad));
      gst_object_unref(pad);
    }
    return bin;
  };
  const auto tracks = Recording(directory / "count-tracks", ReplayMode::kTracks, 0);
  const auto detections = Recording(directory / "count-detections", ReplayMode::kDetections, 0);
  if (!tracks || !detections)
    return;
  {
    GstElement* bin = stand_in();
    Expect(!CountReplayedTracks(nullptr, bin), "a context that replays nothing counts at its tracker's bin");
    Expect(!CountReplayedTracks(detections.get(), bin), "and so does one that replays detections");
    Expect(!CountReplayedTracks(tracks.get(), nullptr), "a context without a play tracker's bin has nowhere to count");
    Graph graph({bin});
    Expect(graph.open, "the stand-in plays: " + BusError(graph.pipeline));
    const std::string none = LastRecord([&] { Feed(game, graph.ends.feeder, 3, 2); });
    Expect(
        none == "HSTREAM_AMD_COMPLETE frames=0 track-observations=0\n",
        "what nobody counts is not in the run's record: " + none);
  }
  {
    GstElement* bin = stand_in();
    GstPad* in = gst_element_get_static_pad(bin, "sink");
    const gint held = GST_OBJECT_REFCOUNT_VALUE(in);
    Expect(CountReplayedTracks(tracks.get(), bin), "a context that replays tracks counts where they reach its bin");
    Expect(GST_OBJECT_REFCOUNT_VALUE(in) == held, "and keeps no reference of the pad it counts at");
    // Asked again of the same bin, as of a stage whose bins are kept: the count stands, and is not begun twice.
    Expect(CountReplayedTracks(tracks.get(), bin), "asked again, the bin's tracks are counted still");
    Expect(GST_OBJECT_REFCOUNT_VALUE(in) == held, "and still no reference is kept");
    gst_object_unref(in);
    Graph graph({bin});
    Expect(graph.open, "the stand-in plays again: " + BusError(graph.pipeline));
    const std::string counted = LastRecord([&] {
      Feed(game, graph.ends.feeder, 3, 2);
      Feed(game, graph.ends.feeder, 1, 0);
      // A buffer that carries no batch counts nothing, and passes.
      Expect(gst_pad_push(graph.ends.feeder, gst_buffer_new()) == GST_FLOW_OK, "a buffer without a batch passes");
      Feed(game, graph.ends.feeder, 2, 5);
    });
    Expect(
        counted == "HSTREAM_AMD_COMPLETE frames=0 track-observations=16\n",
        "the replayed tracks are in the run's last record, frame by frame: " + counted);
    Expect(BusError(graph.pipeline).empty(), "no element posted an error");
  }
  // The application begins the count where it asks the AMD side of CheckDetectorDevice of a stage's context,
  // once the stage's bins stand (Models.cpp): of a context that replays tracks, at its play tracker's bin.
  // The side reads the context's replay and two of its bins: room for a context is enough.
  {
    GstElement* bin = stand_in();
    AppCtx* const app = static_cast<AppCtx*>(std::calloc(1, sizeof(AppCtx)));
    new (&app->telemetry_replay) std::shared_ptr<TelemetryReplay>(tracks);
    app->pipeline.dsplaytracker_bin.bin = bin;
    std::set<unsigned> seen;
    Expect(
        hm::application::CheckDetectorDevice(*app, seen).ok() && seen.empty(),
        "the check of a stage that replays tracks passes, and marks no device");
    Expect(
        hm::application::CheckDetectorDevice(*app, seen).ok() && seen.empty(),
        "and passes again for a stage whose bins are kept");
    Graph graph({bin});
    Expect(graph.open, "the stage's stand-in plays: " + BusError(graph.pipeline));
    const std::string counted = LastRecord([&] { Feed(game, graph.ends.feeder, 2, 3); });
    Expect(
        counted == "HSTREAM_AMD_COMPLETE frames=0 track-observations=6\n",
        "the stage's check begins the count of its replayed tracks: " + counted);
    app->telemetry_replay.~shared_ptr();
    std::free(app);
  }
  // A bin without the pad has nothing to count at.
  GstElement* bare = GST_ELEMENT(gst_object_ref_sink(gst_bin_new("bare")));
  Expect(!CountReplayedTracks(tracks.get(), bare), "a bin that has no pad `sink` is left alone");
  gst_object_unref(bare);
}
} // namespace

int main(int argc, char** argv) {
  // A registry of this program's own with nothing to scan.
  const char* const scratch = g_getenv("TEST_TMPDIR");
  const fs::path directory =
      fs::path(scratch && *scratch ? scratch : g_get_tmp_dir()) / ("replay-tracker-" + std::to_string(getpid()));
  fs::remove_all(directory);
  fs::create_directories(directory);
  const std::string registry = (directory / "registry.bin").string();
  for (const char* name : {"GST_REGISTRY_1_0", "GST_REGISTRY"})
    g_setenv(name, registry.c_str(), TRUE);
  for (const char* name :
       {"GST_PLUGIN_SYSTEM_PATH_1_0", "GST_PLUGIN_SYSTEM_PATH", "GST_PLUGIN_PATH_1_0", "GST_PLUGIN_PATH"})
    g_setenv(name, "", TRUE);
  gst_init(&argc, &argv);
  g_log_set_default_handler(
      [](const gchar* domain, GLogLevelFlags level, const gchar* message, gpointer) {
        if (level & (G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_ERROR)) {
          ++complaints;
          std::cout << "COMPLAINT: " << (domain ? domain : "") << ": " << message << std::endl;
        }
      },
      nullptr);
  // A frame names its game's stitched output and its calibration; the tracker reads neither.
  const Game game{directory, "calibration", "output", directory / "rink_mask_0.png"};
  try {
    TestTheComponent(directory);
    TestTheBin(directory, game);
    TestTheCount(directory, game);
  } catch (const std::exception& error) {
    Expect(false, std::string("the fixture failed: ") + error.what());
  }
  Expect(complaints == 0, "GLib and GStreamer complained of nothing: " + std::to_string(complaints));
  fs::remove_all(directory);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
