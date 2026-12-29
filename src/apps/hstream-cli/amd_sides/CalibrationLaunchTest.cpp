// What the start-up reads of a launch that may calibrate before a game is claimed (CalibrationLaunch.h):
// the table of what such a line may name; the pipelines a launch can make, held to the configurator's own
// switch of a line's sources and sinks; the builders' rules, each asked of the application's parse of a
// document and of the start-up's reading of the same document; what the sides refuse of a resolved launch;
// and the AMD launcher's checks before its drop.
//
// The game is this test's own, of files that hold nothing: no media is read, no GPU is asked, no launch is
// made, and nothing asked here writes below the test's root.
// docs/gpu-backend-one-application-plan.md, unit 30a.
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <gst/gst.h>

#include "hstream/src/apps/apps-common/deepstream_config_yaml.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/libs/program/ProgramOutputRotation.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationLaunch.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/deepstream_app.h"

namespace {
namespace fs = std::filesystem;
namespace amd = hm::application::amd;

int failures = 0;
int checked = 0;

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

std::string Said(const std::optional<std::string>& refused) {
  return refused ? *refused : std::string("nothing");
}

std::string Said(const absl::Status& status) {
  return status.ok() ? std::string("nothing") : std::string(status.message());
}

// "The AMD application does not yet support WHAT (FUNCTION)".
std::string Sources(const std::string& what) {
  return amd::UnsupportedText("create_multi_source_bin", what.c_str());
}
std::string Tracker(const std::string& what) {
  return amd::UnsupportedText("create_tracking_bin", what.c_str());
}

// Every entry below a directory: its name, its kind, and for a file its size, its time and its bytes.
// Two listings are equal where nothing was made, removed or written.
std::string Listing(const fs::path& root) {
  std::map<std::string, std::string> entries;
  std::error_code error;
  for (fs::recursive_directory_iterator entry(root, fs::directory_options::skip_permission_denied, error), end;
       !error && entry != end;
       entry.increment(error)) {
    struct stat info{};
    if (lstat(entry->path().c_str(), &info) != 0)
      continue;
    std::string line = S_ISDIR(info.st_mode) ? "directory" : S_ISLNK(info.st_mode) ? "link" : "file";
    if (S_ISREG(info.st_mode)) {
      line += " " + std::to_string(info.st_size) + " " + std::to_string(info.st_mtim.tv_sec) + "." +
          std::to_string(info.st_mtim.tv_nsec);
      uint64_t hash = 1469598103934665603ull;
      std::ifstream input(entry->path(), std::ios::binary);
      char buffer[1 << 16];
      while (input.read(buffer, sizeof buffer) || input.gcount())
        for (std::streamsize index = 0; index < input.gcount(); ++index)
          hash = (hash ^ static_cast<unsigned char>(buffer[index])) * 1099511628211ull;
      line += " " + std::to_string(hash);
    }
    entries[entry->path().lexically_relative(root).string()] = line;
  }
  std::string listing;
  for (const auto& [name, line] : entries)
    listing += name + ": " + line + "\n";
  return listing;
}

hm::program::AmdPipelineOptions Launch(const std::string& game, const std::vector<std::string>& options = {}) {
  hm::program::AmdPipelineOptions launch{};
  launch.game = game;
  launch.options = options;
  return launch;
}

// The lines this test asks about.
amd::CalibratingLine Program(std::set<std::string> sinks = {"FAKE"}) {
  amd::CalibratingLine line;
  line.sinks = std::move(sinks);
  return line;
}
amd::CalibratingLine Panorama(bool with_mask = false) {
  amd::CalibratingLine line;
  line.calibration_only = true;
  line.with_mask = with_mask;
  line.sinks = {"FAKE"};
  return line;
}

// A section's switch as text, "none" where the section has none.
std::string Switch(const YAML::Node& pipeline, const std::string& section) {
  const YAML::Node value = pipeline[section]["enable"];
  return value.IsDefined() ? value.as<std::string>() : std::string("none");
}

// The table: what a line that may calibrate may name.
void TheTable() {
  std::set<std::string> keys;
  for (const amd::OpenSetting& open : amd::kOpenCalibrationSettings) {
    const std::string key = open.key;
    Expect(keys.insert(key).second, key + " is in the table once");
    Expect(std::string(open.why).size() > 10, key + " says why it is open");
    Expect(amd::CalibratingLineMayName(key), "a line that may calibrate may name " + key);
    Expect(amd::CalibratingLineMayName(key + ".below"), "and a key below " + key);
    Expect(!amd::PlaybackMayName(key), "a playback line may not name " + key + ": the table opens it");
  }
  Expect(keys.size() == 7, "the table has the seven of the AMD launcher's test line: " + std::to_string(keys.size()));
  for (const char* key :
       {"stitching.control_point_matcher",
        "stitching.control_point_filtering.epipolar_ransac",
        "stitching.control_point_filtering.homography_consistency",
        "pipeline.hmstitcher.calibration-frame-count",
        "stitching.max_output_width",
        "stitching.rink_mask_frame_time",
        "stitching.stitch_frame_time"})
    Expect(keys.count(key) == 1, std::string(key) + " is one of the seven");
  // What a playback line may name, such a line may name too.
  for (const amd::OpenSetting& open : amd::kOpenPlaybackSettings)
    Expect(amd::CalibratingLineMayName(open.key), std::string("what a playback line may name: ") + open.key);
  for (const char* key :
       {"telemetry.enabled",
        "pipeline.primary-gie.config-file",
        "pipeline.hmplaycropper.show-scoreboard",
        "playback.start_seconds",
        "video_out.output_width"})
    Expect(amd::CalibratingLineMayName(key), std::string("a setting outside the calibration's: ") + key);
  // Every other setting of the calibration stays closed: the desktop's four among them, a key that holds
  // open ones below it, and a key that holds the calibration's settings below it.
  for (const char* key :
       {"stitching.sync_method",
        "stitching.control_point_selection",
        "stitching.control_point_filtering",
        "stitching.control_point_resolution",
        "stitching.mapping_backend",
        "stitching.rink_mask_input.max_raw_bytes",
        "stitching.input_cameras",
        "pipeline.hmstitcher.show",
        "pipeline.hmstitcher.properties.high-bit-depth",
        "pipeline.hmstitcher.calibration-frame-counts",
        "pipeline.hmstitcher.private-properties.calibration-frame-count",
        "hstream_ui.stitching_calibration.status",
        "hstream_ui.stitching_calibration.control_points",
        "game.videos.left",
        "game.stitching.frame_offsets.left",
        "video_in.projection",
        "video_in.rotate_degrees",
        "stitching",
        "pipeline.hmstitcher",
        "pipeline",
        "game"})
    Expect(!amd::CalibratingLineMayName(key), std::string("a line that may calibrate may not name ") + key);
}

// The builders' rules for the application's parsed settings, by themselves.
void TheRules() {
  Expect(amd::SourceCountRefused(2).ok(), "two sources are the two cameras");
  for (const unsigned count : {0u, 1u, 3u, 4u})
    Expect(
        Said(amd::SourceCountRefused(count)) == Sources("a launch of " + std::to_string(count) + " sources"),
        "a launch of " + std::to_string(count) + " sources: " + Said(amd::SourceCountRefused(count)));
  NvDsSourceConfig source{};
  Expect(amd::SourceRefused(source).ok(), "a source that names nothing is played");
  source.live_source = TRUE;
  Expect(Said(amd::SourceRefused(source)) == Sources("a live source"), "a live source");
  source.loop = TRUE;
  Expect(Said(amd::SourceRefused(source)) == Sources("a recording that plays in a loop"), "a loop is said first");
  source = NvDsSourceConfig{};
  source.smart_record = 2;
  source.dewarper_config.enable = TRUE;
  source.camera_input_flip = 3;
  Expect(Said(amd::SourceRefused(source)) == Sources("smart recording"), "smart recording before a dewarper");
  source.smart_record = 0;
  Expect(Said(amd::SourceRefused(source)) == Sources("a dewarper"), "a dewarper before a correction");
  source.dewarper_config.enable = FALSE;
  for (const int flip : {0, 2, 4, 6}) {
    source.camera_input_flip = flip;
    Expect(amd::SourceRefused(source).ok(), "the correction " + std::to_string(flip) + " is a flip");
  }
  for (const int flip : {-1, 1, 3, 5, 7, 8}) {
    source.camera_input_flip = flip;
    Expect(
        Said(amd::SourceRefused(source)) == Sources("the camera correction " + std::to_string(flip) + " of a source"),
        "the correction " + std::to_string(flip) + " is none: " + Said(amd::SourceRefused(source)));
  }
  NvDsTrackerConfig tracker{};
  char batches[] = "0,1;2,3", none[] = "";
  Expect(amd::TrackerRefused(tracker).ok(), "a tracker that names nothing is built");
  tracker.sub_batches = none;
  Expect(amd::TrackerRefused(tracker).ok(), "and one whose sub-batches are empty");
  tracker.sub_batches = batches;
  Expect(Said(amd::TrackerRefused(tracker)) == Tracker("tracking in sub-batches (sub-batches)"), "sub-batches");
  tracker.input_tensor_meta = TRUE;
  Expect(
      Said(amd::TrackerRefused(tracker)) ==
          Tracker("a tracker that is handed its input as a tensor (input-tensor-meta)"),
      "a tensor before sub-batches");
  tracker.reid_enable = TRUE;
  Expect(
      Said(amd::TrackerRefused(tracker)) == Tracker("appearance reassociation (reid-enable)"),
      "appearance reassociation first");
}

// The two cameras of a small pipeline, with what `more` adds. Each camera has a recording, as the
// configurator gives it one, so that the application's parser takes the document.
YAML::Node Cameras(const std::string& more = "") {
  return YAML::Load(
      "application: {enable-perf-measurement: 0}\n"
      "source0: {enable: 1, type: 3, num-sources: 1, source-id: 0, uri: 'file:///tmp/left.mp4'}\n"
      "source1: {enable: 1, type: 3, num-sources: 1, source-id: 1, uri: 'file:///tmp/right.mp4'}\n" +
      more);
}

// What the sources' builder says of a document as the application hands it one: the application's own
// parse of the document, the loop its pipeline's maker tells every source of (create_pipeline: where the
// launch's `tests.file-loop` is on), then the builder's rules for the count and for the two cameras.
absl::Status ApplicationsSources(const YAML::Node& pipeline) {
  auto parsed = std::make_unique<NvDsConfig>();
  if (!parse_config_yaml(pipeline, parsed.get(), "/tmp"))
    return absl::InternalError("the application's parser did not take the document");
  if (parsed->file_loop)
    for (guint index = 0; index < parsed->num_source_sub_bins; ++index)
      parsed->multi_source_config[index].loop = TRUE;
  if (const absl::Status counted = amd::SourceCountRefused(parsed->num_source_sub_bins); !counted.ok())
    return counted;
  for (guint camera = 0; camera < 2; ++camera)
    if (const absl::Status refused = amd::SourceRefused(parsed->multi_source_config[camera]); !refused.ok())
      return refused;
  return absl::OkStatus();
}

// One document: the builder's answer for the application's parse of it and the start-up's reading of it
// are one answer, and it is `expected` (empty: the sources are played).
void SourcesOf(const std::string& what, const YAML::Node& pipeline, const std::string& expected) {
  const absl::Status applications = ApplicationsSources(pipeline);
  const absl::Status startups = amd::SourcesRefusedIn(pipeline);
  Expect(
      applications.code() == startups.code() && applications.message() == startups.message(),
      what + ": the start-up's reading says what the builder says of the application's parse: " + Said(startups) +
          " | " + Said(applications));
  Expect(
      expected.empty() ? startups.ok() : Said(startups) == Sources(expected),
      what + ": " + (expected.empty() ? std::string("played") : expected) + ", and it says " + Said(startups));
}

void TheSources() {
  SourcesOf("two cameras", Cameras(), "");
  SourcesOf("a launch that loops", Cameras("tests: {file-loop: 1}\n"), "a recording that plays in a loop");
  SourcesOf("a launch that does not", Cameras("tests: {file-loop: 0}\n"), "");
  for (const char* camera : {"source0", "source1"}) {
    const auto with = [&](const std::string& key, const std::string& value) {
      YAML::Node pipeline = Cameras();
      pipeline[camera][key] = value;
      return pipeline;
    };
    const std::string of = std::string(" of ") + camera;
    SourcesOf("a playlist that loops" + of, with("uri-list-loop", "1"), "a recording that plays in a loop");
    SourcesOf("the same key with underscores" + of, with("uri_list_loop", "1"), "a recording that plays in a loop");
    SourcesOf("a playlist that does not loop" + of, with("uri-list-loop", "0"), "");
    // The parser reads a number there and leaves a word unread.
    SourcesOf("a loop that is no number" + of, with("uri-list-loop", "true"), "");
    SourcesOf("smart recording" + of, with("smart-record", "1"), "smart recording");
    SourcesOf("smart recording of another kind" + of, with("smart-record", "2"), "smart recording");
    SourcesOf("no smart recording" + of, with("smart-record", "0"), "");
    for (const int flip : {0, 2, 4, 6})
      SourcesOf("the flip " + std::to_string(flip) + of, with("camera-input-flip", std::to_string(flip)), "");
    for (const int flip : {1, 3, 5, 7})
      SourcesOf(
          "the correction " + std::to_string(flip) + of,
          with("camera-input-flip", std::to_string(flip)),
          "the camera correction " + std::to_string(flip) + " of a source");
    SourcesOf(
        "the same key with underscores, a correction" + of,
        with("camera_input_flip", "5"),
        "the camera correction 5 of a source");
  }
  // A dewarper is a source's by the number in its section's name.
  SourcesOf("the first camera's dewarper", Cameras("dewarper0: {enable: 1}\n"), "a dewarper");
  SourcesOf("the second camera's dewarper", Cameras("dewarper1: {enable: 1}\n"), "a dewarper");
  SourcesOf("a dewarper that is off", Cameras("dewarper0: {enable: 0}\ndewarper1: {enable: 0}\n"), "");
  SourcesOf("a dewarper of no camera", Cameras("dewarper2: {enable: 1}\n"), "");
  // The first camera is asked first, and of a camera the loop first.
  SourcesOf(
      "the first camera's refusal is said", Cameras("dewarper0: {enable: 1}\ntests: {file-loop: 0}\n"), "a dewarper");
  {
    YAML::Node pipeline = Cameras();
    pipeline["source0"]["camera-input-flip"] = 1;
    pipeline["source1"]["smart-record"] = 1;
    SourcesOf(
        "a correction of the first camera before the second's recording",
        pipeline,
        "the camera correction 1 of a source");
    pipeline["source1"]["uri-list-loop"] = 1;
    SourcesOf("and still, where the second loops", pipeline, "the camera correction 1 of a source");
    pipeline["tests"]["file-loop"] = 1;
    SourcesOf("a launch that loops is said of the first camera", pipeline, "a recording that plays in a loop");
  }
  // How many sources: the sections that are on.
  SourcesOf(
      "a third source",
      Cameras("source2: {enable: 1, type: 3, num-sources: 1, source-id: 2, uri: 'file:///tmp/third.mp4'}\n"),
      "a launch of 3 sources");
  SourcesOf(
      "a third source that is off",
      Cameras("source2: {enable: 0, type: 3, num-sources: 1, source-id: 2, uri: 'file:///tmp/third.mp4'}\n"),
      "");
  {
    YAML::Node pipeline = Cameras();
    pipeline["source1"]["enable"] = 0;
    SourcesOf("one camera", pipeline, "a launch of 1 sources");
    pipeline["source0"]["enable"] = 0;
    SourcesOf("no camera", pipeline, "a launch of 0 sources");
  }
  // A section that is off leaves what it named in the place the next section is read into: the parser's
  // own way with a source that is off, which the start-up's reading follows.
  SourcesOf(
      "what a source that is off named is the next one's",
      YAML::Load(
          "application: {enable-perf-measurement: 0}\n"
          "source0: {enable: 0, type: 3, num-sources: 1, source-id: 0, smart-record: 1}\n"
          "source1: {enable: 1, type: 3, num-sources: 1, source-id: 1, uri: 'file:///tmp/left.mp4'}\n"
          "source2: {enable: 1, type: 3, num-sources: 1, source-id: 2, uri: 'file:///tmp/right.mp4'}\n"),
      "smart recording");
  SourcesOf(
      "and not where the next one names it again",
      YAML::Load(
          "application: {enable-perf-measurement: 0}\n"
          "source0: {enable: 0, type: 3, num-sources: 1, source-id: 0, smart-record: 1}\n"
          "source1: {enable: 1, type: 3, num-sources: 1, source-id: 1, smart-record: 0, uri: 'file:///tmp/left.mp4'}\n"
          "source2: {enable: 1, type: 3, num-sources: 1, source-id: 2, uri: 'file:///tmp/right.mp4'}\n"),
      "");
  Expect(amd::SourcesRefusedIn(YAML::Node()).ok(), "no pipeline: nothing to ask");
}

// One tracker's section: the builder's answer for the application's parse of it and the start-up's
// reading of it, with the detector on beside it, are one answer, and it is `expected`.
void TrackerOf(const std::string& what, const std::string& section, const std::string& expected) {
  const YAML::Node pipeline = YAML::Load("primary-gie: {enable: 1}\ntracker: " + section + "\n");
  NvDsTrackerConfig parsed{};
  absl::Status applications = absl::OkStatus();
  if (!parse_tracker_yaml(&parsed, pipeline["tracker"], "/tmp"))
    applications = absl::InternalError("the application's parser did not take the section");
  else if (parsed.enable)
    applications = amd::TrackerRefused(parsed);
  const absl::Status startups = amd::TrackerRefusedIn(pipeline);
  Expect(
      applications.code() == startups.code() && applications.message() == startups.message(),
      what + ": the start-up's reading says what the builder says of the application's parse: " + Said(startups) +
          " | " + Said(applications));
  Expect(
      expected.empty() ? startups.ok() : Said(startups) == Tracker(expected),
      what + ": " + (expected.empty() ? std::string("built") : expected) + ", and it says " + Said(startups));
}

void TheTracker() {
  const std::string appearance = "appearance reassociation (reid-enable)";
  TrackerOf("a tracker", "{enable: 1}", "");
  TrackerOf("appearance reassociation as 1", "{enable: 1, reid-enable: 1}", appearance);
  TrackerOf("as true", "{enable: 1, reid-enable: true}", appearance);
  TrackerOf("as 0", "{enable: 1, reid-enable: 0}", "");
  TrackerOf("as false", "{enable: 1, reid-enable: false}", "");
  TrackerOf(
      "an input handed over as a tensor",
      "{enable: 1, input-tensor-meta: 1}",
      "a tracker that is handed its input as a tensor (input-tensor-meta)");
  TrackerOf("no such input", "{enable: 1, input-tensor-meta: 0}", "");
  TrackerOf("sub-batches", "{enable: 1, sub-batches: '0,1;2,3'}", "tracking in sub-batches (sub-batches)");
  TrackerOf("no sub-batches", "{enable: 1, sub-batches: ''}", "");
  TrackerOf("the first of two is said", "{enable: 1, sub-batches: '0;1', reid-enable: 1}", appearance);
  // A tracker that is off is not built, whatever it names.
  TrackerOf("a tracker that is off", "{enable: 0, reid-enable: 1, input-tensor-meta: 1}", "");
  // Tracking without the detector is the builder's side's own line (Graph.cpp), said before the rules.
  const std::string without = Tracker("tracking without the detector");
  Expect(
      Said(amd::TrackerRefusedIn(YAML::Load("tracker: {enable: 1}\n"))) == without,
      "a tracker and no detector's section");
  Expect(
      Said(amd::TrackerRefusedIn(YAML::Load("primary-gie: {enable: 0}\ntracker: {enable: 1, reid-enable: 1}\n"))) ==
          without,
      "a tracker and a detector that is off, said before the tracker's own");
  Expect(
      amd::TrackerRefusedIn(YAML::Load("primary-gie: {enable: 0}\ntracker: {enable: 0}\n")).ok(),
      "neither: nothing to build");
  Expect(amd::TrackerRefusedIn(YAML::Load("primary-gie: {enable: 1}\n")).ok(), "no tracker's section");
}

// A context whose configurator has loaded the baseline and the game `name`, as the application loads one.
std::shared_ptr<HmApp> Context(const std::string& name) {
  auto context = std::make_shared<HmApp>(name, "", 0);
  if (const absl::Status loaded = context->load_config(); !loaded.ok()) {
    std::cout << "FAILED: the test's game does not load: " << loaded << std::endl;
    std::exit(2);
  }
  return context;
}

// The pipelines of a resolved launch, and their names.
std::vector<amd::LaunchPipeline> Pipelines(
    const amd::ProgramLaunch& launch,
    const amd::CalibratingLine& line,
    const std::string& what) {
  const std::string before = YAML::Dump(launch.configuration.values);
  auto made = amd::PipelinesOf(launch.configuration.values, line);
  Expect(made.ok(), what + ": the pipelines are made: " + made.status().ToString());
  Expect(YAML::Dump(launch.configuration.values) == before, what + ": the launch's document is not written");
  return made.ok() ? *made : std::vector<amd::LaunchPipeline>();
}

void TheShaping(const fs::path& configs) {
  const std::string own = "the launch's own graph", pass = "a pass of a mask of a selected time";
  const auto timed = amd::ResolveProgramLaunch(Launch("game"));
  const auto first = amd::ResolveProgramLaunch(Launch("game", {"stitching.rink_mask_frame_time=auto"}));
  Expect(
      timed.ok() && first.ok(), "the test's game resolves: " + timed.status().ToString() + first.status().ToString());
  if (!timed.ok() || !first.ok())
    return;

  // Program into the sink that discards, the baseline's mask of a selected time.
  {
    const auto made = Pipelines(*timed, Program(), "Program into the sink that discards");
    Expect(made.size() == 2 && made[0].what == own && made[1].what == pass, "its own graph and a pass");
    if (made.size() == 2) {
      const YAML::Node graph = made[0].pipeline, prepared = made[1].pipeline;
      Expect(Switch(graph, "source0") == "1" && Switch(graph, "source1") == "1", "the two cameras are on");
      for (const char* other : {"source2", "source7", "source8"})
        Expect(Switch(graph, other) == "0", std::string(other) + " is off");
      for (const auto& entry : graph) {
        const std::string name = entry.first.as<std::string>();
        if (name.rfind("sink", 0) == 0)
          Expect(
              Switch(graph, name) == (entry.second["type"].as<int>() == NV_DS_SINK_FAKE ? "1" : "0"),
              name + " is on where it discards: " + Switch(graph, name));
      }
      Expect(Switch(graph, "hmstitcher") == "1", "the stitcher is in the graph");
      for (const char* stage : {"primary-gie", "ds-fieldmask", "tracker", "ds-playtracker", "hmplaycropper"})
        Expect(Switch(graph, stage) == "1", std::string("Program's ") + stage + " is on: " + Switch(graph, stage));
      // The pass, as the application's own shaping leaves it: the cameras, the stitcher and one sink.
      Expect(Switch(prepared, "source0") == "1" && Switch(prepared, "source1") == "1", "the pass has the cameras");
      Expect(Switch(prepared, "hmstitcher") == "1", "and the stitcher");
      for (const char* stage : {"primary-gie", "ds-fieldmask", "tracker", "ds-playtracker", "hmplaycropper"})
        Expect(Switch(prepared, stage) == "0", std::string("the pass has no ") + stage);
      int sinks = 0;
      for (const auto& entry : prepared)
        if (entry.first.as<std::string>().rfind("sink", 0) == 0 &&
            Switch(prepared, entry.first.as<std::string>()) == "1")
          ++sinks;
      Expect(sinks == 1 && prepared["sink0"]["type"].as<int>() == NV_DS_SINK_FAKE, "and one sink, which discards");
      Expect(
          prepared["hmstitcher"]["private-properties"]["mask-preparation"].as<int>() == 1,
          "the pass is marked as the application marks it");
    }
  }
  // A first-frame mask: the launch's own graph calibrates, and no pass is made.
  Expect(Pipelines(*first, Program(), "a first-frame mask").size() == 1, "a first-frame mask makes no pass");
  // The panorama alone: Program's stages are off in its own graph; a pass only where it makes the mask.
  {
    const auto made = Pipelines(*timed, Panorama(), "the panorama alone");
    Expect(made.size() == 1, "the panorama alone makes no mask and no pass");
    if (!made.empty()) {
      for (const char* stage : {"primary-gie", "ds-fieldmask", "tracker", "ds-playtracker", "hmplaycropper"})
        Expect(Switch(made[0].pipeline, stage) == "0", std::string("the panorama alone has no ") + stage);
      Expect(
          Switch(made[0].pipeline, "source0") == "1" && Switch(made[0].pipeline, "hmstitcher") == "1",
          "it has the cameras and the stitcher");
      Expect(
          made[0].pipeline["hmstitcher"]["private-properties"]["calibrate-field-mask"].as<int>() == 0,
          "and makes no mask");
    }
    const auto masked = Pipelines(*timed, Panorama(true), "the panorama with its mask");
    Expect(masked.size() == 2, "the panorama with a mask of a selected time makes a pass");
    if (!masked.empty())
      Expect(
          masked[0].pipeline["hmstitcher"]["private-properties"]["calibrate-field-mask"].as<int>() == 1,
          "its own graph makes the mask");
    Expect(
        Pipelines(*first, Panorama(true), "the panorama with a first-frame mask").size() == 1,
        "and none where the mask is of the first frame");
  }
  // Into archives: the sinks of the line's types, and the pass still has its one sink that discards.
  {
    const std::set<std::string> archives{"ENCODE_FILE", "ENCODE_STITCHED_FILE"};
    const auto made = Pipelines(*timed, Program(archives), "Program into archives");
    Expect(made.size() == 2, "Program into archives with a mask of a selected time makes a pass");
    if (made.size() == 2) {
      int on = 0;
      for (const auto& entry : made[0].pipeline) {
        const std::string name = entry.first.as<std::string>();
        if (name.rfind("sink", 0) != 0)
          continue;
        const int type = entry.second["type"].as<int>();
        const bool archive = type == NV_DS_SINK_ENCODE_FILE || type == NV_DS_SINK_ENCODE_STITCHED_FILE;
        Expect(Switch(made[0].pipeline, name) == (archive ? "1" : "0"), name + " is on where it is one of the two");
        on += archive;
      }
      Expect(on >= 2, "both archives have a section: " + std::to_string(on));
      Expect(Switch(made[1].pipeline, "sink0") == "1", "the pass discards");
    }
  }
  // What is no line and no document.
  {
    const auto unknown = amd::PipelinesOf(timed->configuration.values, Program({"FAKE", "NO-SUCH-SINK"}));
    Expect(
        !unknown.ok() && unknown.status().message() == "The line's sink NO-SUCH-SINK is no sink type's name",
        "a sink that is no type's name: " + unknown.status().ToString());
    const auto none = amd::PipelinesOf(YAML::Load("stitching: {rink_mask_frame_time: auto}\n"), Program());
    Expect(
        !none.ok() && none.status().message() == "The launch's settings hold no pipeline",
        "a document without a pipeline: " + none.status().ToString());
  }
  // Held to the configurator: its own switch of a line's sources and sinks, on the same pipeline.
  for (const std::set<std::string>& sinks :
       {std::set<std::string>{"FAKE"}, std::set<std::string>{"ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE"}}) {
    std::string named;
    std::set<NvDsSinkType> types;
    for (const std::string& name : sinks) {
      named += (named.empty() ? "" : ",") + name;
      types.insert(*hm::sink_type_from_string(name));
    }
    const auto context = Context("game");
    YAML::Node theirs = context->configurator().config();
    theirs["pipeline"] = YAML::Clone(first->configuration.values["pipeline"]);
    context->configurator().enable_sections(
        "source", "type", std::set<NvDsSourceType>{NV_DS_SOURCE_URI_MULTIPLE}, /*disable_others=*/true, "source-id");
    context->configurator().enable_sections("sink", "type", types, /*disable_others=*/true, "sink-id");
    const auto made = Pipelines(*first, Program(sinks), "the configurator's switch (" + named + ")");
    if (made.empty())
      continue;
    int sections = 0;
    for (const auto& entry : theirs["pipeline"]) {
      const std::string name = entry.first.as<std::string>();
      if (name.rfind("source", 0) != 0 && name.rfind("sink", 0) != 0)
        continue;
      ++sections;
      Expect(
          Switch(theirs["pipeline"], name) == Switch(made[0].pipeline, name),
          named + ": " + name + " is switched as the configurator switches it: " + Switch(made[0].pipeline, name) +
              " | " + Switch(theirs["pipeline"], name));
    }
    Expect(sections >= 10, "the structural file's sources and sinks were compared: " + std::to_string(sections));
  }
  (void)configs;
}

// What the sides refuse of a resolved launch, each asked of the launch's own graph and of a pass.
void TheSides(const fs::path& configs, const fs::path& root) {
  const std::string own = "the launch's own graph", pass = "a pass of a mask of a selected time";
  const std::string claimed = "what an AMD side refuses once the game is claimed (";
  // What the whole question says of a launch with `options`, on `line`; nothing below the root is written.
  const auto asked = [&](const std::vector<std::string>& options, const amd::CalibratingLine& line) {
    const std::string before = Listing(root);
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    std::optional<std::string> said = launch.ok() ? amd::CalibratingLaunchNotOpened(*launch, line, configs)
                                                  : std::optional<std::string>(launch.status().ToString());
    Expect(Listing(root) == before, "the question writes nothing (" + (options.empty() ? "" : options.front()) + ")");
    return said;
  };
  const auto side = [&](const std::string& which, const std::string& words) { return claimed + which + "): " + words; };

  // The launcher's own test line, on a game that names none of it: opened on each line.
  const std::vector<std::string> test_line{
      "stitching.control_point_matcher=akaze-hamming",
      "stitching.control_point_filtering.epipolar_ransac=true",
      "stitching.control_point_filtering.homography_consistency=true",
      "pipeline.hmstitcher.calibration-frame-count=1",
      "stitching.max_output_width=2048",
      "stitching.rink_mask_frame_time=-00:00:01",
      "telemetry.enabled=0",
      "pipeline.hmplaycropper.show-scoreboard=0",
      "pipeline.primary-gie.config-file=config_infer_yolov8_hockey.yaml"};
  for (const auto& line : {Program(), Panorama(), Panorama(true), Program({"ENCODE_FILE"})})
    Expect(!asked(test_line, line), "the AMD launcher's test line is opened: " + Said(asked(test_line, line)));
  Expect(!asked({}, Program()), "and a line that names nothing: " + Said(asked({}, Program())));
  {
    auto with_reference = test_line;
    with_reference.push_back("stitching.stitch_frame_time=00:00:30");
    Expect(!asked(with_reference, Program()), "and with the reference: " + Said(asked(with_reference, Program())));
    // The playback's rule refuses that line, by its first such key; this one's table opens it.
    const auto launch = amd::ResolveProgramLaunch(Launch("game", test_line));
    Expect(
        launch.ok() && amd::LaunchNamesTheCalibration(*launch).has_value() && !amd::CalibratingLineNamesMore(*launch),
        "the playback's rule refuses the test line and the table opens it");
  }
  // A setting of the calibration that the table does not open.
  Expect(
      Said(asked({"stitching.sync_method=audio"}, Program())) ==
          "calibrating: the launch's options or overlay name stitching.sync_method, a setting the stitching's "
          "calibration of game is made from, and a line that may calibrate names only those its table opens",
      "a setting the table does not open: " + Said(asked({"stitching.sync_method=audio"}, Program())));

  // One device. A section the graph has names another: the mux in every graph; a sink where it is on.
  const std::string device =
      " and runtime.amd.gpu_id is 0: an AMD launch runs on one device (hm::application::PrepareModels)";
  Expect(
      Said(asked({"pipeline.streammux.gpu-id=1"}, Program())) == side(own, "pipeline.streammux.gpu-id is 1" + device),
      "the mux on another device: " + Said(asked({"pipeline.streammux.gpu-id=1"}, Program())));
  Expect(
      Said(asked({"pipeline.hmstitcher.gpu-id=1"}, Panorama())) ==
          side(own, "pipeline.hmstitcher.gpu-id is 1" + device),
      "the stitcher on another device: " + Said(asked({"pipeline.hmstitcher.gpu-id=1"}, Panorama())));
  Expect(
      Said(asked({"pipeline.sink0.gpu-id=1"}, Program())) == side(own, "pipeline.sink0.gpu-id is 1" + device),
      "the sink that discards on another device: " + Said(asked({"pipeline.sink0.gpu-id=1"}, Program())));
  // Into an archive the launch's own graph has no such sink, and the pass of its timed mask has: a launch
  // that calibrates would be refused there, behind the claim.
  Expect(
      Said(asked({"pipeline.sink0.gpu-id=1"}, Program({"ENCODE_FILE"}))) ==
          side(pass, "pipeline.sink0.gpu-id is 1" + device),
      "the pass's sink on another device: " + Said(asked({"pipeline.sink0.gpu-id=1"}, Program({"ENCODE_FILE"}))));
  Expect(
      !asked({"pipeline.sink0.gpu-id=1", "stitching.rink_mask_frame_time=auto"}, Program({"ENCODE_FILE"})),
      "and no pass is asked about where the mask is of the first frame");
  Expect(
      Said(asked({"pipeline.ds-playtracker.gpu-id=1"}, Program())) ==
          side(own, "pipeline.ds-playtracker.gpu-id is 1" + device),
      "a stage of Program on another device");
  Expect(!asked({"pipeline.ds-playtracker.gpu-id=1"}, Panorama()), "which the panorama alone does not have");

  // No other model.
  const std::string secondary =
      amd::UnsupportedText("hm::application::PrepareModels", "preparing the models of secondary-gie0");
  Expect(
      Said(asked({"pipeline.secondary-gie0.enable=1"}, Program())) == side(own, secondary),
      "a secondary model: " + Said(asked({"pipeline.secondary-gie0.enable=1"}, Program())));
  Expect(!asked({"pipeline.secondary-gie0.enable=1"}, Panorama()), "which the panorama alone switches off");

  // The detector: a request the AMD detector does not take, an interval, and MIOpen's kernels.
  Expect(
      Said(asked({"pipeline.primary-gie.input-tensor-meta=1"}, Program())) ==
          side(
              own,
              amd::UnsupportedText(
                  "hm::application::PrepareModels",
                  "a detector that is handed its input as a tensor (input-tensor-meta)")),
      "a detector's request that is refused: " + Said(asked({"pipeline.primary-gie.input-tensor-meta=1"}, Program())));
  Expect(
      Said(asked({"pipeline.primary-gie.interval=2"}, Program())) ==
          side(
              own,
              amd::UnsupportedText(
                  "hm::application::PrepareModels",
                  "a detector that passes frames by (pipeline.primary-gie.interval is 2)")),
      "a detector that passes frames by: " + Said(asked({"pipeline.primary-gie.interval=2"}, Program())));
  Expect(!asked({"pipeline.primary-gie.interval=2"}, Panorama()), "which the panorama alone has not");
  {
    const std::string kept = std::getenv("MIOPEN_CUSTOM_CACHE_DIR");
    setenv("MIOPEN_CUSTOM_CACHE_DIR", (root / "a~b").c_str(), 1);
    const auto said = asked({}, Program());
    Expect(
        said && said->rfind(side(own, ""), 0) == 0 && said->find("MIOPEN_CUSTOM_CACHE_DIR") != std::string::npos,
        "a kernel cache MIOpen does not take: " + Said(said));
    Expect(!asked({}, Panorama()), "which a launch without a detector does not need");
    setenv("MIOPEN_CUSTOM_CACHE_DIR", kept.c_str(), 1);
  }

  // The sources' and the tracker's builders.
  Expect(
      Said(asked({"pipeline.source1.smart-record=1"}, Program())) == side(own, Sources("smart recording")),
      "smart recording: " + Said(asked({"pipeline.source1.smart-record=1"}, Program())));
  Expect(
      Said(asked({"pipeline.source0.camera-input-flip=3"}, Panorama())) ==
          side(own, Sources("the camera correction 3 of a source")),
      "a correction that is no flip: " + Said(asked({"pipeline.source0.camera-input-flip=3"}, Panorama())));
  Expect(
      Said(asked({"pipeline.dewarper0.enable=1"}, Program())) == side(own, Sources("a dewarper")),
      "a dewarper: " + Said(asked({"pipeline.dewarper0.enable=1"}, Program())));
  Expect(
      Said(asked({"pipeline.tests.file-loop=1"}, Program())) == side(own, Sources("a recording that plays in a loop")),
      "a launch that loops: " + Said(asked({"pipeline.tests.file-loop=1"}, Program())));
  Expect(
      Said(asked({"pipeline.source2.type=3"}, Program())) == side(own, Sources("a launch of 3 sources")),
      "a third playlist: " + Said(asked({"pipeline.source2.type=3"}, Program())));
  Expect(
      Said(asked({"pipeline.tracker.input-tensor-meta=1"}, Program())) ==
          side(own, Tracker("a tracker that is handed its input as a tensor (input-tensor-meta)")),
      "a tracker's input as a tensor: " + Said(asked({"pipeline.tracker.input-tensor-meta=1"}, Program())));
  Expect(!asked({"pipeline.tracker.input-tensor-meta=1"}, Panorama()), "which the panorama alone does not build");
  Expect(
      Said(asked({"pipeline.primary-gie.enable=0"}, Program())) == side(own, Tracker("tracking without the detector")),
      "tracking without the detector: " + Said(asked({"pipeline.primary-gie.enable=0"}, Program())));
}

// The AMD launcher's checks before its drop.
void TheLaunchersChecks(const fs::path& settings, const YAML::Node& saved) {
  const std::string refuses = "a launch the AMD launcher refuses: ";
  const auto turned_down = [&](const std::vector<std::string>& options, const amd::CalibratingLine& line) {
    const auto launch = amd::ResolveProgramLaunch(Launch("game", options));
    return launch.ok() ? amd::LauncherTurnsDown(*launch, line) : std::optional<std::string>(launch.status().ToString());
  };
  Expect(!turned_down({}, Program()), "a launch that names nothing goes on: " + Said(turned_down({}, Program())));
  // A rotation named where the stitcher would not be given it: the resolver's refusal, for every line.
  const std::vector<std::string> dropped{"pipeline.hmstitcher.private-properties.post-stitch-rotate-degrees=17"};
  for (const auto& line : {Program(), Panorama(), Panorama(true)}) {
    const auto said = turned_down(dropped, line);
    Expect(
        said && said->rfind(refuses + "Set the stitched output's rotation with ", 0) == 0,
        "a rotation the stitcher would not be given: " + Said(said));
  }
  // The angle: one NVIDIA does not name, where a mask is made.
  const double angle = 17.123456789;
  const std::vector<std::string> unnamed{"stitching.post_stitch_rotate_degrees=17.123456789"};
  const std::string words = refuses + std::string(hm::program::ValidateMaskRotation(angle).message());
  Expect(!hm::program::ValidateMaskRotation(angle).ok(), "the launcher names no such angle");
  Expect(
      Said(turned_down(unnamed, Program())) == words,
      "an angle NVIDIA does not name: " + Said(turned_down(unnamed, Program())));
  Expect(Said(turned_down(unnamed, Panorama(true))) == words, "and for the panorama with its mask");
  Expect(!turned_down(unnamed, Panorama()), "and not where no mask is made");
  Expect(!turned_down({"stitching.post_stitch_rotate_degrees=17.5"}, Program()), "an angle of six digits goes on");
  {
    amd::CalibratingLine forced = Program();
    forced.forced = true;
    Expect(Said(turned_down(unnamed, forced)) == words, "a forced launch is asked whatever the game holds");
  }
  // The mask's limits, for a mask of a selected time: the game's own settings name one no pass takes.
  {
    YAML::Node limited = YAML::Clone(saved);
    limited["stitching"]["rink_mask_input"]["max_raw_bytes"] = 0;
    std::ofstream(settings) << limited << '\n';
    const std::string limits = refuses + "stitching.rink_mask_input requires positive byte limits";
    Expect(Said(turned_down({}, Program())) == limits, "limits no pass takes: " + Said(turned_down({}, Program())));
    Expect(Said(turned_down({}, Panorama(true))) == limits, "and for the panorama with its mask");
    Expect(!turned_down({}, Panorama()), "and not where no mask is made");
    Expect(
        !turned_down({"stitching.rink_mask_frame_time=auto"}, Program()),
        "and not for a mask of the first frame, which keeps no frame");
    std::ofstream(settings) << saved << '\n';
    Expect(!turned_down({}, Program()), "the game's own limits again");
  }
}

// The solve's first tool, found by the stitching library's rule.
void TheTools(const fs::path& root) {
  const char* const kept = std::getenv("HM_PTO_GEN");
  const std::string before = kept ? kept : "";
  const fs::path tool = root / "pto-gen";
  std::ofstream(tool) << "#!/bin/sh\nexit 0\n";
  chmod(tool.c_str(), 0755);
  setenv("HM_PTO_GEN", tool.c_str(), 1);
  Expect(!amd::SolveToolMissing(), "a tool the variable names is found: " + Said(amd::SolveToolMissing()));
  chmod(tool.c_str(), 0644);
  Expect(
      Said(amd::SolveToolMissing()) ==
          "calibrating without Hugin's tools: HM_PTO_GEN is not executable: " + tool.string(),
      "a tool that is no program: " + Said(amd::SolveToolMissing()));
  if (kept)
    setenv("HM_PTO_GEN", before.c_str(), 1);
  else
    unsetenv("HM_PTO_GEN");
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 6) {
    std::cout << "expected the baseline, the application's file, the camera's and two inference files" << std::endl;
    return 2;
  }
  const char* const scratch = std::getenv("TEST_TMPDIR");
  const fs::path root =
      fs::path(scratch && *scratch ? scratch : "/tmp") / ("amd-calibration-launch-" + std::to_string(getpid()));
  std::error_code ignored;
  fs::remove_all(root, ignored);
  const fs::path configs = root / "configs", games = root / "games", home = root / "home";
  const fs::path state = games / "game" / "_hockeymon", settings = state / "config.yaml";
  for (const fs::path& directory : {configs, state, home, root / "tmp", root / "miopen"})
    fs::create_directories(directory);
  for (int index = 1; index < argc; ++index)
    fs::copy_file(argv[index], configs / fs::path(argv[index]).filename());
  setenv("HOME", home.c_str(), 1);
  setenv("XDG_CONFIG_HOME", (home / "config").c_str(), 1);
  setenv("XDG_STATE_HOME", (home / "state").c_str(), 1);
  setenv("XDG_CACHE_HOME", (home / "cache").c_str(), 1);
  setenv("TMPDIR", (root / "tmp").c_str(), 1);
  setenv("HM_CONFIG_ROOT", configs.c_str(), 1);
  setenv("HM_GAME_DIR", games.c_str(), 1);
  setenv("MIOPEN_CUSTOM_CACHE_DIR", (root / "miopen").c_str(), 1);
  // A managed reader makes no first-run preferences in the home.
  setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", 1);
  gst_init(nullptr, nullptr);

  // A calibrated game as the loader's own test makes one: saved cameras, the alignment's files, the maps'
  // record and a rink mask of the baseline's time.
  const YAML::Node saved = YAML::Load(
      "game: {videos: {left: [left.mp4], right: [right.mp4]}, stitching: {frame_offsets: {left: 1.25, right: 0}}}\n"
      "rink: {mask_frame: {selection: '-00:00:01'},"
      " scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}}\n"
      "hstream_ui: {stitching_calibration: {status: complete, rink_mask_status: complete, invalidation_id: solve}}\n");
  for (const auto& name : hm::stitching::required_stitch_artifact_names())
    std::ofstream(state / name) << "metadata-only fixture";
  std::ofstream(state / "seam_file.png") << "seam";
  std::ofstream(state / hm::stitching::kStitchCanvasProvenanceArtifact)
      << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\n"
         "source-canvas-height=1024\ncanvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\n"
         "max-canvas-dimension-applied=0\n";
  std::ofstream(state / "rink_mask_0.png") << "a mask";
  std::ofstream(settings) << saved << '\n';

  TheTable();
  TheRules();
  TheSources();
  TheTracker();
  TheLaunchersChecks(settings, saved);
  TheTools(root);
  TheSides(configs, root);
  // Last: a context's configurator is loaded here, which the readings above do without.
  TheShaping(configs);

  fs::remove_all(root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
