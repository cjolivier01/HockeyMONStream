// What the AMD start-up reads of a player scan's line and of a materialization's (ScanLaunch.h), on a game
// of the test's own (LaunchTestGame.h): which lines the AMD launcher's parser reads as one scan and which it
// turns down; the mark of a scan's pipeline on the bundled structural file as the application's own
// functions shape it, the scan's and every other; the words of a scan's line; what a scan's line may name,
// the control points' selection against the saved calibration's, the settings the two programs read in two
// places, a stitched output that is turned, a recording that is read and not replayed, the model cache; a
// game that would be calibrated first; and the stitcher's preconditions for a materialization, with the
// frame plan's clock, count and reference, against saved settings the test writes. Every reading is of a
// launch as the start-up resolves it, and none writes.
// No media is read and no GPU is asked.
// docs/gpu-backend-one-application-plan.md, unit 31f.
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/program/AmdProgramAdmission.h"
#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/recording/TelemetryReplay.h"
#include "hstream/src/libs/stitching/ControlPointMatcher.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/StitchFrameTimeOverride.h"
#include "hstream/src/libs/tracking/LookAheadCamera.h"
#include "src/apps/hstream-cli/AmdPipelineOptions.h"
#include "src/apps/hstream-cli/DetectionBenchmark.h"
#include "src/apps/hstream-cli/StitchingCalibrationMode.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationLaunch.h"
#include "src/apps/hstream-cli/amd_sides/LaunchTestGame.h"
#include "src/apps/hstream-cli/amd_sides/ScanGraph.h"
#include "src/apps/hstream-cli/amd_sides/ScanLaunch.h"

namespace {
using namespace launch_test;
namespace scan = hm::application::amd::scan;
namespace st = hm::stitching;
using hm::program::AmdPipelineOptions;
using Words = std::vector<std::string>;

// The launcher's reading of a line for the test's game with these words behind its game and its sources.
absl::StatusOr<AmdPipelineOptions> Parsed(const Words& words) {
  Words arguments{"hstream-cli-one", "-g", "game", "--enable-sources=URI-MULTIPLE"};
  arguments.insert(arguments.end(), words.begin(), words.end());
  return hm::program::ParseAmdPipelineOptions(arguments, /*help=*/false, /*shared_application=*/true);
}

Words With(Words words, const Words& more) {
  words.insert(words.end(), more.begin(), more.end());
  return words;
}

const Words kDiscards{"--enable-sinks=FAKE"};
const Words kNumbers{"--stitching-player-scan-interval-ms=500", "--stitching-player-scan-frame-count=4"};
const Words kReport{"--stitching-player-scan-output=/reports/scan.yaml", "-t=60"};

void TestTheScansLine() {
  struct Row {
    const char* what;
    Words words;
    bool one_scan;
  };
  // Lines the launcher's parser reads.
  const std::vector<Row> read = {
      {"the desktop's scan, which names a reference and Playback start",
       With(
           With(With(kDiscards, kReport), kNumbers),
           {"--stitching-player-scan-reference=-00:00:02", "--stitching-player-scan-playback-start=00:00:00"}),
       true},
      {"a scan from where the line starts", With(With(With(kDiscards, kReport), kNumbers), {"--start-time=60"}), true},
      {"a scan of one second, the shortest", With(With(kDiscards, kNumbers), {kReport[0], "-t=1"}), true},
      // The AMD launcher takes a number the line leaves out from the launch's settings, and the application
      // has one of its own: two scans.
      {"a scan that names no interval", With(With(kDiscards, kReport), {kNumbers[1]}), false},
      {"a scan that names no count", With(With(kDiscards, kReport), {kNumbers[0]}), false},
      {"a scan that names neither number", With(kDiscards, kReport), false},
      // The launcher's scan uses none of the sinks its line names; the start-up opens the one that discards.
      {"a scan into an archive", With(With(Words{"--enable-sinks=ENCODE_FILE"}, kReport), kNumbers), false},
      {"a scan into two sinks", With(With(Words{"--enable-sinks=FAKE,ENCODE_FILE"}, kReport), kNumbers), false},
      {"Program's line", With(kDiscards, {"-t=60"}), false},
      {"the panorama's line", With(kDiscards, {"--stitching-calibration-only"}), false},
  };
  for (const Row& row : read) {
    const auto line = Parsed(row.words);
    Expect(line.ok(), std::string(row.what) + " is a line of the launcher's: " + line.status().ToString());
    if (line.ok())
      Expect(
          scan::IsOneScan(*line) == row.one_scan,
          std::string(row.what) + (row.one_scan ? " is one scan" : " is no scan both programs read as one"));
  }
  // Lines the launcher's parser turns down: none reaches the reading of a scan's line.
  const Words scans = With(With(kDiscards, kReport), kNumbers);
  const std::vector<Row> refused = {
      {"a scan with the stage's flag", With(scans, {"--stitching-calibration-only"}), false},
      {"a scan that forces a calibration", With(scans, {"--force-reconfigure"}), false},
      {"a scan with a calibration's owner", With(scans, {"--clean-expected-invalidation-id=solve"}), false},
      {"a scan with a calibration's reference", With(scans, {"--stitch-frame-time=00:00:05"}), false},
      {"a scan of a second and a half", With(With(kDiscards, kNumbers), {kReport[0], "-t=1.5"}), false},
      {"a scan of 301 seconds", With(With(kDiscards, kNumbers), {kReport[0], "-t=301"}), false},
      {"a scan without a duration", With(With(kDiscards, kNumbers), {kReport[0]}), false},
      {"a scan that selects one pair",
       With(With(kDiscards, kReport), {kNumbers[0], "--stitching-player-scan-frame-count=1"}),
       false},
      {"a scan that selects seventeen pairs",
       With(With(kDiscards, kReport), {kNumbers[0], "--stitching-player-scan-frame-count=17"}),
       false},
      {"a scan every 99 milliseconds",
       With(With(kDiscards, kReport), {"--stitching-player-scan-interval-ms=99", kNumbers[1]}),
       false},
      {"a scan with a clip's end", With(scans, {"--clip-end-time=70"}), false},
      {"a scan that requires a replay", With(scans, {"--require-telemetry-replay"}), false},
      {"a scan with a reference and no Playback start", With(scans, {"--stitching-player-scan-reference=5"}), false},
      {"a scan's numbers without its report", With(With(kDiscards, {"-t=60"}), kNumbers), false},
      {"a scan with a benchmark", With(scans, {"--benchmark-detection"}), false},
      {"a scan with the materialization's flag", With(scans, {"--stitching-materialize-selected-frames"}), false},
  };
  for (const Row& row : refused) {
    const auto line = Parsed(row.words);
    Expect(!line.ok(), std::string(row.what) + " is turned down by the launcher's parser");
  }
}

// Whether the start-up takes the words for a scan's line: by the launcher's reading of them and by the
// words themselves.
bool AScansLine(const Words& words) {
  Words arguments{"hstream-cli-one", "-g", "game", "--enable-sources=URI-MULTIPLE"};
  arguments.insert(arguments.end(), words.begin(), words.end());
  const auto line = hm::program::ParseAmdPipelineOptions(arguments, /*help=*/false, /*shared_application=*/true);
  if (!line.ok())
    return false;
  std::vector<char*> pointers;
  for (std::string& argument : arguments)
    pointers.push_back(argument.data());
  return scan::IsAScansLine(static_cast<int>(pointers.size()), pointers.data(), *line);
}

void TestTheWordsOfAScansLine() {
  const Words scans = With(With(kDiscards, kReport), kNumbers);
  const Words starts{"--start-time=60"};
  const Words wraps{"--stitching-player-scan-reference=-00:00:02", "--stitching-player-scan-playback-start=00:01:00"};
  struct Row {
    const char* what;
    Words words;
    bool a_scans;
  };
  for (const Row& row : {
           Row{"a scan from where the line starts", With(scans, starts), true},
           Row{"the desktop's scan, which wraps from a reference to Playback start", With(scans, wraps), true},
           Row{"a scan with the launch's options and the structural file",
               With(
                   With(scans, starts),
                   {"--options=pipeline.hmstitcher.show=0",
                    "--options",
                    "stitching.blend_mode=alpha",
                    "-c",
                    "file.yaml"}),
               true},
           Row{"a scan with an overlay", With(With(scans, wraps), {"--settings-overlay=overlay.yaml"}), true},
           Row{"a scan whose start is written by its letter", With(scans, {"-s", "60"}), true},
           // Where a scan starts is said once.
           Row{"a scan that says neither where it starts nor how it wraps", scans, false},
           Row{"a scan that says both", With(With(scans, starts), wraps), false},
           // What no scan's line holds.
           Row{"a scan with a label", With(With(scans, starts), {"--label=x"}), false},
           Row{"a scan with an output's label", With(With(scans, starts), {"--output-label=x"}), false},
           Row{"a scan with the progress screen", With(With(scans, starts), {"--progress-ui"}), false},
           Row{"a scan with a number of the progress screen's",
               With(With(scans, starts), {"--progress-ui-lines=4"}),
               false},
           // And what is no scan to both programs.
           Row{"a scan that names no interval", With(With(With(kDiscards, kReport), {kNumbers[1]}), starts), false},
           Row{"a scan that names no count", With(With(With(kDiscards, kReport), {kNumbers[0]}), starts), false},
           Row{"Program's line", With(With(kDiscards, {"-t=60"}), starts), false},
       })
    Expect(
        AScansLine(row.words) == row.a_scans,
        std::string(row.what) + (row.a_scans ? " is a scan's line" : " is no scan's line"));
}

void TestTheMaterializationsLine() {
  const Words materializes{
      "--enable-sinks=FAKE",
      "--stitching-materialize-selected-frames",
      "--clean-expected-invalidation-id=capture",
      "--options=pipeline.hmstitcher.calibration-frame-count=4",
      "--stitch-frame-time=00:00:05",
      "-t=1"};
  const auto line = Parsed(materializes);
  Expect(line.ok(), "the materialization's line is a line of the launcher's: " + line.status().ToString());
  if (line.ok()) {
    Expect(
        line->materialize_selected_frames && line->calibration_only && line->sinks == std::set<std::string>{"FAKE"},
        "it is the panorama's stage into the sink that discards");
    Expect(
        line->expected_invalidation == std::string("capture") && line->saved_stitch_time == std::string("00:00:05"),
        "with its owner and its reference");
    Expect(!scan::IsOneScan(*line), "and no scan");
  }
  // The words of a materialization's line: the panorama's line's own, the flag, the owner and the
  // reference; nothing else.
  const auto a_materializations = [](const Words& words) {
    Words arguments{"hstream-cli-one", "-g", "game", "--enable-sources=URI-MULTIPLE"};
    arguments.insert(arguments.end(), words.begin(), words.end());
    const auto read = hm::program::ParseAmdPipelineOptions(arguments, /*help=*/false, /*shared_application=*/true);
    if (!read.ok())
      return false;
    std::vector<char*> pointers;
    for (std::string& argument : arguments)
      pointers.push_back(argument.data());
    return scan::IsAMaterializationsLine(static_cast<int>(pointers.size()), pointers.data(), *read);
  };
  Expect(a_materializations(materializes), "the workflow task's line is a materialization's line");
  Expect(
      a_materializations(With(materializes, {"--start-time=60", "-c", "file.yaml", "--settings-overlay=o.yaml"})),
      "and with where the launch starts, the structural file and an overlay");
  Expect(
      a_materializations(
          {"--enable-sinks=FAKE",
           "--stitching-materialize-selected-frames",
           "--clean-expected-invalidation-id=capture"}),
      "and without a reference, a count and a limit: the line's words are a materialization's");
  for (const char* more : {"--label=x", "--progress-ui", "--clip-end-time=70"})
    Expect(
        !a_materializations(With(materializes, {more})),
        std::string("a materialization's line with ") + more + " is none");
  Expect(
      !a_materializations(With(With(kDiscards, kReport), With(kNumbers, {"--start-time=60"}))),
      "a scan's line is no materialization's");
  Expect(!a_materializations({"--enable-sinks=FAKE", "--stitching-calibration-only"}), "nor is the panorama's line");
  struct Row {
    const char* what;
    Words words;
  };
  const Words bare{"--enable-sinks=FAKE", "--stitching-materialize-selected-frames"};
  for (const Row& row : {
           Row{"a materialization without its owner", bare},
           Row{"a materialization with an owner of no text", With(bare, {"--clean-expected-invalidation-id="})},
           Row{"a materialization into a preview",
               {"--enable-sinks=RENDER",
                "--stitching-materialize-selected-frames",
                "--clean-expected-invalidation-id=capture"}},
           Row{"a materialization that forces a calibration",
               With(bare, {"--clean-expected-invalidation-id=capture", "--force-reconfigure"})},
           Row{"a materialization with its mask",
               With(bare, {"--clean-expected-invalidation-id=capture", "--stitching-calibration-with-ice-mask"})},
       }) {
    const auto refused = Parsed(row.words);
    Expect(!refused.ok(), std::string(row.what) + " is turned down by the launcher's parser");
  }
}

// The mark of a scan's pipeline, on the pipeline of the test's launch as its layers resolve it (the bundled
// structural file's sections under the baseline's) and as the application's own functions shape it.
void TestTheMark() {
  namespace shaping = hm::pipeline_internal;
  const amd::ProgramLaunch launch = Resolved();
  const YAML::Node pipeline = launch.configuration.values["pipeline"];
  Expect(
      pipeline.IsMap() && pipeline["primary-gie"].IsMap() && pipeline["ds-fieldmask"].IsMap() &&
          pipeline["sink0"].IsMap(),
      "the launch's settings have their pipeline");
  const std::string before = YAML::Dump(pipeline);
  Expect(!scan::IsAScansPipeline(pipeline), "Program's own pipeline is no scan's");
  const YAML::Node shaped = scan::ShapedForAScan(pipeline);
  Expect(scan::IsAScansPipeline(shaped), "the pipeline the application shapes for a scan is a scan's");
  Expect(YAML::Dump(pipeline) == before, "and the pipeline it was shaped from is as it was");
  {
    YAML::Node again = YAML::Clone(pipeline);
    shaping::configure_stitching_player_scan_pipeline(again);
    Expect(YAML::Dump(again) == YAML::Dump(shaped), "the shaping is the application's own function's");
  }

  // Every other shaping the application has, each on a copy.
  struct Shaping {
    const char* what;
    std::function<void(YAML::Node)> shape;
  };
  for (const Shaping& other : {
           Shaping{"the panorama's stage", [](YAML::Node p) { shaping::configure_stitching_calibration_pipeline(p); }},
           Shaping{
               "the panorama's stage with its mask",
               [](YAML::Node p) { shaping::configure_stitching_calibration_pipeline(p, true); }},
           Shaping{"the stitching benchmark", [](YAML::Node p) { shaping::configure_stitching_benchmark_pipeline(p); }},
           Shaping{"the detection benchmark", [](YAML::Node p) { shaping::configure_detection_benchmark_pipeline(p); }},
           Shaping{"the INT8 sampler", [](YAML::Node p) { shaping::configure_int8_sampling_pipeline(p); }},
           Shaping{
               "the materialization",
               [](YAML::Node p) { shaping::configure_selected_frame_materialization_pipeline(p); }},
           Shaping{
               "a rink mask's preparation",
               [](YAML::Node p) { shaping::configure_rink_mask_preparation_pipeline(p, true); }},
       }) {
    YAML::Node copy = YAML::Clone(pipeline);
    other.shape(copy);
    Expect(!scan::IsAScansPipeline(copy), std::string(other.what) + " is no scan's pipeline");
  }

  // A scan's pipeline with one thing of the mark otherwise.
  struct Change {
    const char* what;
    std::function<void(YAML::Node)> change;
    bool still_a_scans;
  };
  for (const Change& row : {
           Change{"the detector off", [](YAML::Node p) { p["primary-gie"]["enable"] = 0; }, false},
           Change{"no detector's section", [](YAML::Node p) { p.remove("primary-gie"); }, false},
           Change{"the mask off", [](YAML::Node p) { p["ds-fieldmask"]["enable"] = 0; }, false},
           Change{"no mask's section", [](YAML::Node p) { p.remove("ds-fieldmask"); }, false},
           Change{
               "a mask that is not said to require the saved one",
               [](YAML::Node p) { p["ds-fieldmask"].remove("require-existing-mask"); },
               false},
           Change{
               "a mask that is said not to require it",
               [](YAML::Node p) { p["ds-fieldmask"]["require-existing-mask"] = 0; },
               false},
           Change{
               "a mask that says so with a word",
               [](YAML::Node p) { p["ds-fieldmask"]["require-existing-mask"] = false; },
               false},
           Change{
               "a mask whose requirement is a map",
               [](YAML::Node p) {
                 p["ds-fieldmask"].remove("require-existing-mask");
                 p["ds-fieldmask"]["require-existing-mask"] = YAML::Load("{on: 1}");
               },
               false},
           // The mark is the section's own key: the property of the same name is the element's, and is
           // written by the same shaping.
           Change{
               "a mask without the element's property",
               [](YAML::Node p) { p["ds-fieldmask"]["properties"].remove("require-existing-mask"); },
               true},
           Change{
               "a mask that requires it with a word",
               [](YAML::Node p) { p["ds-fieldmask"]["require-existing-mask"] = true; },
               true},
           Change{"the tracker on", [](YAML::Node p) { p["tracker"]["enable"] = 1; }, false},
           Change{"the play tracker on", [](YAML::Node p) { p["ds-playtracker"]["enable"] = 1; }, false},
           Change{"the cropper on", [](YAML::Node p) { p["hmplaycropper"]["enable"] = 1; }, false},
           Change{
               "a second sink on",
               [](YAML::Node p) {
                 p["sink1"]["enable"] = 1;
                 p["sink1"]["type"] = 1;
               },
               false},
           Change{
               "a second sink on that renders",
               [](YAML::Node p) {
                 p["sink1"]["enable"] = 1;
                 p["sink1"]["type"] = 2;
               },
               false},
           Change{"its one sink a renderer", [](YAML::Node p) { p["sink0"]["type"] = 2; }, false},
           Change{"its one sink of no type", [](YAML::Node p) { p["sink0"].remove("type"); }, false},
           Change{"its one sink off", [](YAML::Node p) { p["sink0"]["enable"] = 0; }, false},
           // What the mark does not read: a section that is off, and a stage that takes no detection.
           Change{
               "a sink that is off and renders",
               [](YAML::Node p) {
                 p["sink7"]["enable"] = 0;
                 p["sink7"]["type"] = 2;
               },
               true},
           Change{
               "the stitcher's own settings",
               [](YAML::Node p) { p["hmstitcher"]["private-properties"].remove("emit-frame-pair-meta"); },
               true},
       }) {
    YAML::Node copy = YAML::Clone(shaped);
    row.change(copy);
    Expect(
        scan::IsAScansPipeline(copy) == row.still_a_scans,
        std::string("a scan's pipeline with ") + row.what + (row.still_a_scans ? " is a scan's" : " is none"));
  }
  Expect(
      !scan::IsAScansPipeline(YAML::Node()) && !scan::IsAScansPipeline(YAML::Load("[1, 2]")) &&
          !scan::IsAScansPipeline(YAML::Load("a scan")) && !scan::IsAScansPipeline(YAML::Load("{}")),
      "no pipeline, a list, a word and an empty map are no scan's");
  // The mask's key alone does not make Program's pipeline a scan's: its stages behind the mask are on.
  {
    YAML::Node programs = YAML::Clone(pipeline);
    programs["ds-fieldmask"]["require-existing-mask"] = 1;
    Expect(!scan::IsAScansPipeline(programs), "Program's pipeline with the mask's key is no scan's");
  }
}

void TestWhatAScansLineMayName() {
  struct Row {
    const char* path;
    bool open;
  };
  for (const Row& row : {
           Row{"pipeline.hmstitcher.show", true},
           Row{"pipeline.hmstitcher.show.scale", true},
           Row{"pipeline.hmstitcher.shown", false},
           Row{"pipeline.hmstitcher", false},
           Row{"stitching.control_point_selection", true},
           Row{"stitching.control_point_selection.mode", false},
           Row{"stitching.control_point_selections", false},
           Row{"stitching", false},
           Row{"stitching.projection", false},
           Row{"hstream_ui.stitching_calibration.frame_count", false},
           Row{"pipeline.hmstitcher.private-properties.high-bit-depth", false},
           Row{"game.stitching.frame_offsets.left", false},
           // What a line that plays may name, a scan's may: a playback's settings, and the table of a line
           // that may calibrate.
           Row{"stitching.blend_mode", true},
           Row{"pipeline.streammux.batch-size", true},
           Row{"pipeline.streammux.batched-push-timeout", true},
           Row{"runtime.amd.model_cache.enable", true},
           Row{"stitching.control_point_matcher", true},
           Row{"stitching.max_output_width", true},
           Row{"stitching.calibration_frame_count", true},
           Row{"pipeline.hmstitcher.calibration-frame-count", true},
       }) {
    Expect(
        scan::ScanLineMayName(row.path) == row.open,
        std::string("a scan's line ") + (row.open ? "may name " : "may not name ") + row.path);
    if (std::string(row.path).rfind("pipeline.hmstitcher.show", 0) != 0 &&
        std::string(row.path).rfind("stitching.control_point_selection", 0) != 0)
      Expect(
          amd::CalibratingLineMayName(row.path) == row.open,
          std::string("as a line that plays ") + (row.open ? "may: " : "may not: ") + row.path);
  }
  // The two keys are of the table a line that plays names (unit 30e), which takes a key below a key of its
  // table too: a scan's line does not take one below the selection.
  Expect(
      amd::CalibratingLineMayName("pipeline.hmstitcher.show") &&
          amd::CalibratingLineMayName("stitching.control_point_selection") &&
          amd::CalibratingLineMayName("stitching.control_point_selection.mode"),
      "the two keys are a line that plays' too, and so is a key below the selection");
}

// The test's tree, for the readings below.
const Tree* the_tree = nullptr;

// What a reading answers, held to leaving the test's tree as it was: nothing made, removed or written.
template <class Read>
auto Unchanged(const Read& read) {
  const std::string before = Listing(the_tree->root);
  auto answer = read();
  Expect(Listing(the_tree->root) == before, "a reading left the test's tree as it was");
  return answer;
}

void Opened(const Words& options, const std::string& what, const fs::path& overlay = {}) {
  const auto refused = Unchanged([&] { return scan::ScanNotRun(Resolved(options, overlay)); });
  Expect(!refused, what + " is run: " + Text(refused));
}
void Refused(const Words& options, const std::string& words, const std::string& what, const fs::path& overlay = {}) {
  const auto refused = Unchanged([&] { return scan::ScanNotRun(Resolved(options, overlay)); });
  Expect(refused && *refused == words, what + " is refused: " + Text(refused));
}

void TestTheScansLaunch(const Tree& tree) {
  // What the desktop puts on its scan's line.
  const Words desktops{
      "pipeline.streammux.batch-size=2",
      "pipeline.streammux.sync-inputs=0",
      "pipeline.streammux.batched-push-timeout=40000",
      "pipeline.streammux.frame-num-reset-on-stream-reset=0",
      "pipeline.streammux.frame-num-reset-on-eos=0",
      "pipeline.hmstitcher.show=0"};
  const std::string named = "calibrating: the launch's options or overlay name ";
  const std::string none =
      ", a setting the stitching's calibration of game is made from, and a scan's line names only those a line "
      "that plays may, the stitcher's show and the control points' selection";
  Opened({}, "a scan whose line names no setting");
  Opened(desktops, "a scan with the desktop's settings of the mux and the stitcher's show");
  Opened(With(desktops, {"stitching.blend_mode=alpha"}), "a scan with the desktop's blend");

  // The control points' selection: the saved calibration of the test's game names none, and no claim: it
  // is a calibration from before the setting, whose selection the library reads as the legacy one.
  const std::string selection = "stitching.control_point_selection";
  Opened(With(desktops, {selection + "=legacy"}), "a scan that names the saved calibration's own selection");
  Refused(
      With(desktops, {selection + "=quality-coverage"}),
      named + selection + " as quality-coverage, and the saved calibration of game was made with legacy",
      "a scan that names another selection than the saved calibration's");
  {
    // A calibration whose claim records its selection.
    YAML::Node claimed = YAML::Clone(tree.saved);
    claimed["hstream_ui"]["stitching_calibration"]["backend_generation"]["invalidation_id"] = "solve";
    claimed["hstream_ui"]["stitching_calibration"]["backend_generation"]["control_point_selection"] =
        "quality-coverage";
    Write(tree.settings, claimed);
    Opened({selection + "=quality-coverage"}, "a scan that names the selection the calibration's claim records");
    Refused(
        {selection + "=legacy"},
        named + selection + " as legacy, and the saved calibration of game was made with quality-coverage",
        "a scan that names another selection than the claim's");
    // A selection the saved calibration's own reader refuses.
    claimed["hstream_ui"]["stitching_calibration"]["backend_generation"]["control_point_selection"] = "best";
    Write(tree.settings, claimed);
    Refused(
        {selection + "=legacy"},
        "a player scan whose control points' selection does not read: " +
            std::string(st::ParseControlPointSelection("best").status().message()),
        "a scan of a calibration whose selection does not read");
    // Where the line names none, the saved one is not asked.
    Opened({}, "a scan that names no selection, of that calibration");
    Write(tree.settings, tree.saved);
  }
  Refused(
      {selection + "=best"},
      "a player scan whose control points' selection does not read: " +
          std::string(st::ParseControlPointSelection("best").status().message()),
      "a scan that names a selection that is none");
  Expect(!st::ParseControlPointSelection("best").ok(), "the library reads no such selection");

  // Any other setting of the calibration's: what a line that plays may name is passed here, and is asked
  // of the saved game where every line is (CalibrationLaunch.h); what no line that plays may name is refused
  // by its name.
  struct Setting {
    const char* key;
    const char* value;
    bool open;
  };
  for (const Setting& setting : {
           Setting{"stitching.control_point_matcher", "akaze-hamming", true},
           Setting{"stitching.max_output_width", "1536", true},
           Setting{"stitching.calibration_frame_count", "4", true},
           Setting{"pipeline.hmstitcher.calibration-frame-count", "4", true},
           Setting{"pipeline.hmstitcher.private-properties.high-bit-depth", "1", false},
           Setting{"hstream_ui.stitching_calibration.frame_count", "4", false},
           Setting{"game.stitching.frame_offsets.left", "2.5", false},
           Setting{"stitching.projection", "cylindrical", false},
       }) {
    const Words line = With(desktops, {std::string(setting.key) + "=" + setting.value});
    if (setting.open)
      Opened(line, std::string("a scan's line that names ") + setting.key);
    else
      Refused(line, named + setting.key + none, std::string("a scan's line that names ") + setting.key);
  }

  // A recording is read and not replayed.
  {
    const std::string claimed = "a player scan the application refuses once the game is claimed: ";
    Opened({"telemetry.reuse.mode=off"}, "a scan whose settings replay nothing");
    const auto unread =
        hm::recording::ReadReplaySelection(Resolved({"telemetry.reuse.mode=sometimes"}).configuration.values);
    Expect(!unread.ok(), "a replay's mode that is none does not read");
    Refused(
        {"telemetry.reuse.mode=sometimes"},
        claimed + std::string(unread.status().message()),
        "a scan whose replay's selection does not read");
    // A selection that reads is passed over: a scan runs the detector itself.
    const Words replays{"telemetry.reuse.mode=detections"};
    const auto selected = hm::recording::ReadReplaySelection(Resolved(replays).configuration.values);
    if (selected.ok()) {
      Expect(selected->mode != hm::recording::ReplayMode::kOff, "the settings select a replay of detections");
      Opened(replays, "a scan whose settings select a replay");
    } else {
      Refused(replays, claimed + std::string(selected.status().message()), "a scan whose replay names no recording");
    }
    // The planned camera's switch, read as of a graph that is not Program's.
    Opened({"rink.camera.look_ahead.enabled=true"}, "a scan whose settings plan a camera");
    // A switch that is no switch, and the play tracker's typed string with the planned camera's own switch,
    // which an overlay can give it and an option cannot spell: each in the reader's words.
    const Words unswitched{"rink.camera.look_ahead.enabled=perhaps"};
    const auto unread_switch =
        hm::tracking::ResolveLookAheadLaunch(Resolved(unswitched).configuration.values, false, false);
    Expect(!unread_switch.ok(), "a planned camera's switch that is no switch does not read");
    Refused(
        unswitched,
        claimed + std::string(unread_switch.status().message()),
        "a scan whose planned camera's switch does not read");
    const fs::path typed = tree.root / "typed.yaml";
    Write(typed, YAML::Load("pipeline: {ds-playtracker: {properties: {plugin-private-config: look-ahead-camera=1}}}"));
    const auto plans = hm::tracking::ResolveLookAheadLaunch(Resolved({}, typed).configuration.values, false, false);
    Expect(!plans.ok(), "the play tracker's typed string with the planned camera's switch does not read");
    Refused(
        {},
        claimed + std::string(plans.status().message()),
        "a scan whose play tracker's typed string names the planned camera's switch",
        typed);
    fs::remove(typed);
  }

  // The model cache.
  const std::string refuses = "a player scan the AMD launcher refuses: ";
  Refused(
      {"runtime.amd.model_cache.enable=false"},
      refuses + scan::kScanNeedsTheModelCache,
      "a scan whose settings turn the model cache off");
  Opened({"runtime.amd.model_cache.enable=true"}, "a scan whose settings turn the model cache on");
  {
    const Words unresolved{"runtime.amd.operation_timeout_ms=0"};
    const auto amd_settings = hm::program::ResolveAmdProgramSettings(Resolved(unresolved).configuration.values);
    Expect(!amd_settings.ok(), "an operation's time of nought does not resolve");
    Refused(
        unresolved,
        refuses + std::string(amd_settings.status().message()),
        "a scan whose runtime.amd does not resolve");
  }
  // The first thing that is refused is what the line names.
  Refused(
      {"runtime.amd.model_cache.enable=false", "stitching.projection=cylindrical"},
      named + "stitching.projection" + none,
      "a scan that names a setting and turns the cache off");

  // THE STITCHED OUTPUT IS NOT TURNED: a launch whose rotation resolves to anything but nought is refused in
  // the sentence the launcher's admission has for a turned output on Program's line, whichever layer names
  // the rotation.
  {
    const std::string turned =
        std::string("a player scan of a turned stitched output, which the one application does not scan yet: ") +
        scan::kProgramNeedsAnUnturnedOutput;
    const std::string rotation = "stitching.post_stitch_rotate_degrees";
    Refused({rotation + "=17.3"}, turned, "a scan whose options turn the stitched output");
    Refused({rotation + "=-5"}, turned, "a scan whose options turn it the other way");
    Refused(With(desktops, {rotation + "=1.5"}), turned, "the desktop's scan with a rotation beside its settings");
    {
      // By the game's own settings, as a game whose saved output is turned has them, and by an overlay.
      YAML::Node turns = YAML::Clone(tree.saved);
      turns["stitching"]["post_stitch_rotate_degrees"] = 17.3;
      Write(tree.settings, turns);
      Refused({}, turned, "a scan of a game whose own settings turn the stitched output");
      // An option that takes the rotation back is passed by this reading: a launch of another rotation than
      // the saved output's is one the start-up sees calibrate (unit 30c), and a scan of a game that would be
      // calibrated first is refused where the start-up asks that (ScanNeedsACalibration).
      Opened({rotation + "=0"}, "a scan of that game whose options name nought, as far as this reading goes");
      Write(tree.settings, tree.saved);
      const fs::path overlay = tree.root / "turned.yaml";
      Write(overlay, YAML::Load("stitching: {post_stitch_rotate_degrees: 2}"));
      Refused({}, turned, "a scan whose overlay turns the stitched output", overlay);
      fs::remove(overlay);
    }
    // A nought is no rotation, however it is written: the launcher's resolver reads each as nought.
    for (const char* nought : {"0", "0.0", "-0.0", "-0"})
      Opened({rotation + "=" + nought}, std::string("a scan whose options name the rotation ") + nought);
    // A rotation that does not resolve, in the resolver's words.
    const Words unread{rotation + "=sideways"};
    const auto angle = hm::program::ResolveCalibrationRotation(Resolved(unread).configuration);
    Expect(!angle.ok(), "a rotation that is a word does not resolve");
    Refused(unread, refuses + std::string(angle.status().message()), "a scan whose rotation does not resolve");
    // The sentence is the one the launcher's admission says of the same launch, asked as the start-up asks
    // it of Program's line for what the one application does not play yet.
    const absl::Status admission = hm::program::ValidateAmdProgramAdmission(
        Resolved({rotation + "=17.3"}).configuration, true, true, true, true, /*rotates_output=*/false);
    Expect(
        !admission.ok() && admission.message() == scan::kProgramNeedsAnUnturnedOutput,
        "the sentence is the launcher's admission's of the same launch: " + admission.ToString());
    // What the line names comes first, and a setting read in two places before the rotation.
    Refused(
        {rotation + "=17.3", "stitching.projection=cylindrical"},
        named + "stitching.projection" + none,
        "a scan that names a setting and turns the output");
    // The rotation's question by itself, as the start-up asks it ahead of what it sees of the calibration
    // (unit 30c, a launch that turns the saved output calibrates): nothing for a nought, the same two
    // sentences for anything else, and nothing of what else the line names.
    Expect(!scan::ScanOfATurnedOutput(Resolved({})), "asked by itself, the rotation passes a launch that names none");
    Expect(!scan::ScanOfATurnedOutput(Resolved({rotation + "=-0.0"})), "and a nought written -0.0");
    Expect(
        scan::ScanOfATurnedOutput(Resolved({rotation + "=17.3"})) == turned,
        "asked by itself, a rotation is refused in the admission's sentence");
    Expect(
        scan::ScanOfATurnedOutput(Resolved(unread)) == refuses + std::string(angle.status().message()),
        "and one that does not resolve in the resolver's words");
    Expect(
        scan::ScanOfATurnedOutput(Resolved({rotation + "=17.3", "stitching.projection=cylindrical"})) == turned,
        "and it asks nothing of what else the line names");
  }

  // WHAT THE TWO PROGRAMS READ IN TWO PLACES is not named, by any layer: the field mask's two ratios by the
  // mask's own section, and the detector's component by its section.
  {
    Expect(std::size(scan::kReadInTwoPlaces) == 3, "three settings are read in two places");
    for (const scan::ReadInTwoPlaces& setting : scan::kReadInTwoPlaces) {
      const std::string key = setting.key;
      const std::string words = "a player scan whose settings name " + key +
          ", which the two AMD programs read in two places: " + setting.why;
      const std::string value = key.find("gie-unique-id") != key.npos ? "7" : "-0.2";
      Refused({key + "=" + value}, words, "a scan whose options name " + key);
      Refused(With(desktops, {key + "=" + value}), words, "the desktop's scan with " + key + " beside its settings");
      // By the game's own settings, and by an overlay.
      Write(tree.settings, hm::set_node_value(YAML::Clone(tree.saved), key, value));
      Refused({}, words, "a scan of a game whose own settings name " + key);
      Write(tree.settings, tree.saved);
      const fs::path overlay = tree.root / "two-places.yaml";
      Write(overlay, hm::set_node_value(YAML::Node(YAML::NodeType::Map), key, value));
      Refused({}, words, "a scan whose overlay names " + key, overlay);
      // And a key below it, which an overlay can write.
      Write(overlay, hm::set_node_value(YAML::Node(YAML::NodeType::Map), key + ".more", value));
      Refused({}, words, "a scan whose overlay names a key below " + key, overlay);
      fs::remove(overlay);
      // Before the rotation, and behind what the line may not name.
      Refused(
          {key + "=" + value, "stitching.post_stitch_rotate_degrees=17.3"},
          words,
          "a scan that names " + key + " and turns the output");
      Refused(
          {key + "=" + value, "stitching.projection=cylindrical"},
          named + "stitching.projection" + none,
          "a scan that names " + key + " and the projection");
    }
    // The canonical keys of the two ratios are one place to both programs, and so is every other key of the
    // two sections.
    Opened({"ice_boundaries.raise_bbox_center_by_height_ratio=-0.2"}, "a scan that names a ratio by ice_boundaries");
    Opened({"ice_boundaries.lower_bbox_bottom_by_height_ratio=0.1"}, "a scan that names the other ratio there");
    Opened({"pipeline.primary-gie.interval=3"}, "a scan that names the detector's interval, which its shaping writes");
    Opened({"pipeline.ds-fieldmask.properties.require-existing-mask=1"}, "a scan that names the mask's requirement");
    Opened({"pipeline.primary-gie.gie-unique-identity=7"}, "a scan that names a key that only begins as one of them");
  }
}

// A game the application would have to calibrate first is not scanned: in the application's own sentence,
// by the game's name, for what the start-up saw of Program's line of the same launch, and for saved maps of
// another canvas.
void TestAGameToCalibrate() {
  const std::string first = "a player scan of a game that would be calibrated first: game (";
  const std::string sentence = std::string("): ") + scan::kScanNeedsACalibration;
  const auto asked = [](const Words& options, bool calibrates, const std::string& why) {
    return Unchanged([&] { return scan::ScanNeedsACalibration(Resolved(options), calibrates, why); });
  };
  Expect(!asked({}, false, ""), "a game that is complete, of the launch's canvas, is scanned");
  Expect(!asked({"stitching.max_output_width=2048"}, false, ""), "and with the canvas its maps are of named");
  auto refused = asked({}, true, "no saved rink mask");
  Expect(
      refused && *refused == first + "no saved rink mask" + sentence,
      "a launch the start-up sees calibrate is refused with why: " + Text(refused));
  refused = asked({}, true, "");
  Expect(
      refused && *refused == first + "its stitching calibration is not complete" + sentence,
      "and without a reason, as a calibration that is not complete: " + Text(refused));
  refused = asked({"stitching.max_output_width=1536"}, false, "");
  Expect(
      refused && *refused == first + "the saved maps are of another canvas width than the launch asks for" + sentence,
      "saved maps of another canvas than the launch asks for: " + Text(refused));
  // What the start-up saw is said first.
  refused = asked({"stitching.max_output_width=1536"}, true, "a file of the alignment is missing");
  Expect(
      refused && *refused == first + "a file of the alignment is missing" + sentence,
      "what the start-up saw of the calibration comes before the canvas: " + Text(refused));
  Expect(
      std::string(scan::kScanNeedsACalibration) == "Player frame scanning requires a completed baseline calibration",
      "the sentence is the application's");
}

// A frame plan of one pair for the test's game, whose reference is five seconds into the recording, as a
// promoted selection saves one (the cleanups' cases make theirs the same way). `clock` is the scan clock
// the plan names: the wrapped scan's, as every scan of the present desktop leaves, another, or with null
// none, as a scan from a start time leaves. `anchor` is where the plan says its scan began, in nanoseconds
// as a scan writes it; with null the plan says none.
YAML::Node Plan(const fs::path& game, const char* clock = scan::kWrappedScanClock, const char* anchor = "5000000000") {
  st::PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = 1;
  for (const char* key :
       {"source_context",
        "baseline_generation",
        "output_generation",
        "detector_identity",
        "rink_mask_sha256",
        "rink_mask_revision",
        "fieldmask_settings",
        "output_rotation_degrees"})
    plan.context[key] = "fixture";
  if (anchor)
    plan.context["decode_anchor_ns"] = anchor;
  if (clock) {
    plan.context["scan_clock"] = clock;
    plan.context["scan_reference_ns"] = "5000000000";
    plan.context["scan_recording_duration_ns"] = "600000000000";
    plan.context["scan_playback_start_ns"] = "0";
  }
  st::PlayerFrameObservation pair;
  for (size_t camera = 0; camera < 2; ++camera) {
    const fs::path chapter = game / (camera ? "right.mp4" : "left.mp4");
    plan.sources.push_back(st::BindPlayerFrameSource(chapter).value());
    pair.pair.cameras[camera] = {chapter.string(), 0};
  }
  plan.selected.push_back(pair);
  plan.fingerprint = st::PlayerFrameSelectionFingerprint(plan).value();
  return st::PlayerFrameSelectionPlanYaml(plan);
}

void TestTheMaterialization(const Tree& tree) {
  // The game as a promoted selection leaves it: pending under its owner, with the plan.
  YAML::Node pending = YAML::Clone(tree.saved);
  pending["hstream_ui"]["stitching_calibration"]["status"] = "pending";
  pending["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "capture";
  pending["stitching"]["calibration_frame_selection"] = Plan(tree.game);
  // `start` is where the line says the launch plays from (`--start-time`), in nanoseconds.
  const auto line_of = [](const Words& options, const char* reference = nullptr, std::optional<uint64_t> start = {}) {
    AmdPipelineOptions line = Launch(options);
    line.sinks = {"FAKE"};
    line.materialize_selected_frames = line.calibration_only = true;
    line.expected_invalidation = "capture";
    if (reference)
      line.saved_stitch_time = reference;
    line.start = line.start_nearest = start;
    return line;
  };
  const Words counted{"pipeline.hmstitcher.calibration-frame-count=1"};
  const auto asked = [&](const YAML::Node& saved,
                         const Words& options,
                         const char* owner = "capture",
                         const char* reference = nullptr,
                         std::optional<uint64_t> start = {}) {
    Write(tree.settings, saved);
    const auto refused = Unchanged(
        [&] { return scan::MaterializationNotRun(Resolved(options), line_of(options, reference, start), owner); });
    Write(tree.settings, tree.saved);
    return refused;
  };
  const auto opened = [&](const std::optional<std::string>& refused, const std::string& what) {
    Expect(!refused, what + " is run: " + Text(refused));
  };
  const auto refused_with =
      [&](const std::optional<std::string>& refused, const std::string& words, const std::string& what) {
        Expect(refused && *refused == words, what + " is refused: " + Text(refused));
      };

  opened(asked(pending, counted), "the materialization of a game that is pending under the line's owner");

  // The owner: the stitcher's is the environment's.
  const std::string owners =
      "a materialization whose owner the stitcher and the application read differently: the "
      "stitcher takes HSTREAM_CALIBRATION_INVALIDATION_ID of the environment, which ";
  const std::string lines = ", and the application the line's --clean-expected-invalidation-id, which is capture";
  refused_with(asked(pending, counted, nullptr), owners + "is not set" + lines, "no owner in the environment");
  refused_with(asked(pending, counted, "solve"), owners + "is solve" + lines, "another owner in the environment");
  refused_with(asked(pending, counted, ""), owners + "is " + lines, "an owner of no text in the environment");

  // The stitcher's preconditions, in its order.
  const std::string stitcher = "a materialization the stitcher refuses: ";
  {
    YAML::Node edited = YAML::Clone(pending);
    edited["hstream_ui"]["stitching_calibration"]["reframe"]["status"] = "pending";
    refused_with(
        asked(edited, counted), stitcher + scan::kMaterializationNeedsASelection, "a game whose view edit is pending");
    // And first of them: such a game is refused for it also where it is not pending.
    edited["hstream_ui"]["stitching_calibration"]["status"] = "complete";
    refused_with(
        asked(edited, counted),
        stitcher + scan::kMaterializationNeedsASelection,
        "a complete game whose view edit is pending");
  }
  {
    YAML::Node complete = YAML::Clone(pending);
    complete["hstream_ui"]["stitching_calibration"]["status"] = "complete";
    refused_with(
        asked(complete, counted),
        stitcher + "Stitching invalidation was superseded",
        "a game whose calibration is complete");
    YAML::Node anothers = YAML::Clone(pending);
    anothers["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "solve";
    refused_with(
        asked(anothers, counted),
        stitcher + "Stitching invalidation was superseded",
        "a game that is pending under another owner");
  }
  {
    YAML::Node planless = YAML::Clone(pending);
    planless["stitching"].remove("calibration_frame_selection");
    refused_with(
        asked(planless, counted), stitcher + scan::kMaterializationNeedsAPlan, "a game that saves no frame plan");
    YAML::Node unread = YAML::Clone(pending);
    unread["stitching"]["calibration_frame_selection"] = "a plan";
    const auto fingerprint = st::player_frame_selection_fingerprint(unread);
    Expect(!fingerprint.ok(), "a frame plan that is a word does not read");
    refused_with(
        asked(unread, counted),
        stitcher + std::string(fingerprint.status().message()),
        "a game whose frame plan does not read");
  }

  // The plan's clock. For the wrapped scan's the stitcher captures one pair and reads the plan's stills from
  // the recordings. For a plan that names none, of a scan from a start time, it takes the plan's pairs from
  // the stream as they pass (unit 31h): the stream has to begin at the plan's first pair, where its scan
  // began. A clock the stitcher does not know is refused in its sentence.
  {
    const auto clock_of = [](const YAML::Node& game) {
      return hm::get_node(game, "stitching.calibration_frame_selection.context.scan_clock");
    };
    Expect(
        clock_of(pending) && clock_of(pending)->as<std::string>() == scan::kWrappedScanClock,
        "the plan of the rows above is a wrapped scan's");
    YAML::Node forward = YAML::Clone(pending);
    forward["stitching"]["calibration_frame_selection"] = Plan(tree.game, nullptr);
    Expect(
        !clock_of(forward) && st::player_frame_selection_fingerprint(forward).ok() &&
            !st::player_frame_selection_fingerprint(forward)->empty(),
        "a plan of a scan from a start time reads, and names no clock");
    const std::string plan =
        "the frame plan game saves names no scan clock, so the stitcher takes its pairs from the stream as they "
        "pass, from the pair its scan began at (stitching.calibration_frame_selection.context.decode_anchor_ns";
    // The reference is the plan's anchor, by the line or by the game's own setting: the graph begins there.
    opened(
        asked(forward, counted, "capture", "00:00:05"), "the plan of a scan from a start time, its anchor on the line");
    // A spelling the library reads and the application's parser does not is the start-up's own to refuse
    // before this is asked: nothing is said of it here.
    opened(asked(forward, counted, "capture", "5"), "the same anchor in a spelling the library alone reads");
    {
      YAML::Node saves = YAML::Clone(forward);
      saves["stitching"]["stitch_frame_time"] = "00:00:05";
      opened(asked(saves, counted), "that plan with its anchor as the game's own reference");
      // Where the launch plays from does not move a graph whose reference is not the recording's beginning.
      opened(asked(saves, counted, "capture", nullptr, 2'000'000'000), "and with a start of its own on the line");
      opened(asked(saves, {counted[0], "playback.start_seconds=7"}), "and with another start in the settings");
    }
    // A reference that is not the anchor: the settings', where the line names none.
    const std::string not_there = "a materialization whose reference is not where its frame plan's scan began: ";
    refused_with(
        asked(forward, counted),
        not_there + plan + ", at 5.000 s), and the launch's reference is at 0.000 s (stitching.stitch_frame_time)",
        "that plan on a line and a game that name no reference");
    {
      YAML::Node later = YAML::Clone(forward);
      later["stitching"]["stitch_frame_time"] = "00:00:06";
      // The library holds the game's own reference to the plan where the line names one too.
      refused_with(
          asked(later, counted),
          not_there + plan + ", at 5.000 s), and the launch's reference is at 6.000 s (stitching.stitch_frame_time)",
          "that plan in a game whose own reference is another time");
      YAML::Node from_the_end = YAML::Clone(forward);
      from_the_end["stitching"]["stitch_frame_time"] = "-00:00:05";
      refused_with(
          asked(from_the_end, counted),
          not_there + plan +
              ", at 5.000 s), and the launch's reference is counted from the recording's end "
              "(stitching.stitch_frame_time)",
          "that plan in a game whose own reference is counted from the end");
    }
    // Another reference on the line is the library's to refuse, as for a wrapped scan's plan.
    refused_with(
        asked(forward, counted, "capture", "00:00:06"),
        "a materialization whose reference is not the one its game holds it to: The saved player-rich frames fix "
        "the reference time. Restore that time or explicitly change the frame count to replace the selection; the "
        "saved frames have been preserved.",
        "that plan with another reference on the line");
    // The count is asked before the stream's beginning.
    refused_with(
        asked(forward, {}, "capture", "00:00:05"),
        "a materialization whose frame count the line does not name: it names the number of pairs of the frame plan "
        "game saves (pipeline.hmstitcher.calibration-frame-count)",
        "that plan on a line that names no count");
    // A scan that began at the recording's beginning: the application begins the graph of a reference of
    // nought where the launch plays from.
    {
      YAML::Node first = YAML::Clone(pending);
      first["stitching"]["calibration_frame_selection"] = Plan(tree.game, nullptr, "0");
      opened(asked(first, counted), "a plan whose scan began at the recording's beginning");
      opened(asked(first, counted, "capture", "00:00:00"), "with that reference on the line");
      opened(asked(first, counted, "capture", nullptr, 0), "with a start of nought on the line");
      const std::string elsewhere = "a materialization whose stream does not begin where its frame plan's scan began: ";
      const std::string nought =
          ", at 0.000 s), and the application begins the graph of a reference of nought where the launch plays "
          "from, at ";
      refused_with(
          asked(first, counted, "capture", nullptr, 2'000'000'000),
          elsewhere + plan + nought + "2.000 s (--start-time)",
          "that plan on a line that plays from another place");
      refused_with(
          asked(first, {counted[0], "playback.start_seconds=7.5"}),
          elsewhere + plan + nought + "7.500 s (playback.start_seconds)",
          "that plan where the settings play from another place");
      // The line's start is the launch's, whatever the settings say.
      opened(
          asked(first, {counted[0], "playback.start_seconds=7.5"}, "capture", nullptr, 0),
          "that plan with the settings' start and a start of nought on the line");
    }
    // A plan that does not say where its scan began.
    const std::string unsaid = "a materialization whose frame plan does not say where its scan began: ";
    // Nineteen digits and more are no place in a recording.
    for (const char* anchor : {"soon", "-5", "5.5", "1000000000000000000"}) {
      YAML::Node unanchored = YAML::Clone(pending);
      unanchored["stitching"]["calibration_frame_selection"] = Plan(tree.game, nullptr, anchor);
      refused_with(
          asked(unanchored, counted),
          unsaid + plan + ", which is no number of nanoseconds)",
          std::string("an anchor that is no number of nanoseconds (") + anchor + ")");
    }
    {
      YAML::Node unanchored = YAML::Clone(pending);
      unanchored["stitching"]["calibration_frame_selection"] = Plan(tree.game, nullptr, nullptr);
      refused_with(
          asked(unanchored, counted),
          unsaid + plan + ", which is no number of nanoseconds)",
          "a plan that names no anchor");
      // With a reference on the line the library reads the anchor first, and refuses the line in its words.
      const auto by_the_library = asked(unanchored, counted, "capture", "00:00:05");
      Expect(
          by_the_library &&
              by_the_library->rfind("a materialization whose reference is not the one its game holds", 0) == 0,
          "a plan that names no anchor, with a reference on the line: " + Text(by_the_library));
    }
    // The wrapped scan's plan is asked none of this: its stills are read from the recordings.
    {
      YAML::Node wrapped = YAML::Clone(pending);
      wrapped["stitching"]["calibration_frame_selection"] = Plan(tree.game, scan::kWrappedScanClock, "soon");
      opened(asked(wrapped, counted), "a wrapped scan's plan whose anchor is no number");
      opened(
          asked(pending, {counted[0], "playback.start_seconds=7.5"}, "capture", nullptr, 2'000'000'000),
          "a wrapped scan's plan on a line that plays from anywhere");
    }
    YAML::Node unknown = YAML::Clone(pending);
    unknown["stitching"]["calibration_frame_selection"] = Plan(tree.game, "another-clock");
    refused_with(
        asked(unknown, counted),
        stitcher + scan::kMaterializationNeedsAKnownClock,
        "a plan whose clock the stitcher does not know");
    Expect(
        std::string(scan::kMaterializationNeedsAKnownClock) == "Unsupported selected-frame scan clock" &&
            std::string(scan::kWrappedScanClock) == "wrapped-elapsed-v1",
        "the stitcher's sentence and the wrapped scan's clock, as the stitcher writes them");
    // The stitcher's owner comes first.
    refused_with(asked(forward, counted, nullptr), owners + "is not set" + lines, "that plan with no owner");
  }

  // The frame count: named by the line, by one key, and the plan's number of pairs.
  for (const char* key :
       {"stitching.calibration_frame_count",
        "hstream_ui.stitching_calibration.frame_count",
        "pipeline.hmstitcher.calibration_frame_count",
        "pipeline.hmstitcher.calibration-frame-count"}) {
    opened(asked(pending, {std::string(key) + "=1"}), std::string("the plan's count named by ") + key);
    refused_with(
        asked(pending, {std::string(key) + "=2"}),
        std::string("calibrating: the line's frame count is 2 (") + key +
            ") and the frame plan game saves has 1 pairs: the application's configurator would replace the plan and "
            "delete the calibration's files",
        std::string("another count than the plan's, named by ") + key);
  }
  const std::string counts = "a materialization whose frame count ";
  refused_with(
      asked(pending, {}),
      counts +
          "the line does not name: it names the number of pairs of the frame plan game saves "
          "(pipeline.hmstitcher.calibration-frame-count)",
      "a line that names no count");
  refused_with(
      asked(pending, {"pipeline.hmstitcher.calibration-frame-count=1", "stitching.calibration_frame_count=1"}),
      counts +
          "the line names by more than one key (stitching.calibration_frame_count and "
          "pipeline.hmstitcher.calibration-frame-count)",
      "a line that names the count by two keys");
  refused_with(
      asked(pending, {"pipeline.hmstitcher.calibration-frame-count=0"}),
      counts +
          "does not read (pipeline.hmstitcher.calibration-frame-count): stitching.calibration_frame_count must "
          "be in the range 1..64",
      "a count of nought");
  {
    // In the library's words, which name where in the document the number stands.
    const auto unread = asked(pending, {"pipeline.hmstitcher.calibration-frame-count=some"});
    const std::string words = counts +
        "does not read (pipeline.hmstitcher.calibration-frame-count): Invalid stitching.calibration_frame_count: ";
    Expect(
        unread && unread->size() > words.size() && unread->compare(0, words.size(), words) == 0,
        "a count that is no number is refused: " + Text(unread));
  }

  // The reference, where the line names one: the plan's anchor.
  opened(asked(pending, counted, "capture", "00:00:05"), "the plan's reference on the line");
  opened(asked(pending, counted, "capture", "5"), "the plan's reference by another spelling");
  const std::string references = "a materialization whose reference is not the one its game holds it to: ";
  refused_with(
      asked(pending, counted, "capture", "00:00:06"),
      references +
          "The saved player-rich frames fix the reference time. Restore that time or explicitly change the frame "
          "count to replace the selection; the saved frames have been preserved.",
      "another reference than the plan's");
  {
    const auto unread = st::checked_selected_frame_reference(pending, std::nullopt, YAML::Node("noon"));
    Expect(!unread.ok(), "a reference that is no time does not read");
    refused_with(
        asked(pending, counted, "capture", "noon"),
        references + std::string(unread.status().message()),
        "a reference that is no time");
  }
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 5) {
    std::cout << "expected the baseline, the application's file, the camera's and an inference file" << std::endl;
    return 2;
  }
  const Tree tree = MakeTree("amd-scan-launch", argv + 1);
  the_tree = &tree;
  // The two recordings a frame plan binds: files that hold a word.
  for (const char* chapter : {"left.mp4", "right.mp4"})
    std::ofstream(tree.game / chapter) << "camera";

  TestTheScansLine();
  TestTheWordsOfAScansLine();
  TestTheMaterializationsLine();
  TestTheMark();
  TestWhatAScansLineMayName();
  TestTheScansLaunch(tree);
  TestAGameToCalibrate();
  TestTheMaterialization(tree);
  std::error_code ignored;
  fs::remove_all(tree.root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
