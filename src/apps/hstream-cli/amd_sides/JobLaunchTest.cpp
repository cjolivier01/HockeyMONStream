// The exported job, at the start of a launch (JobLaunch.h): which lines hold the job's flag, the line the AMD
// launcher's parser is handed and what that parser makes of it, what a job's line may not hold, each by its
// name and in the order they are asked, and the application's statements that are said a second time, each
// standing once in its source. Words and an environment of the test's own: no launch, no game and no device.
// docs/gpu-backend-one-application-plan.md, unit 31g.
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "src/apps/hstream-cli/AmdPipelineOptions.h"
#include "src/apps/hstream-cli/amd_sides/JobLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ScanLaunch.h"

namespace {
namespace amd = hm::application::amd;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
  }
}

std::string Said(const std::optional<std::string>& words) {
  return words ? *words : std::string("(nothing)");
}

using Environment = std::map<std::string, std::string>;
// A managed run's environment: a manifest that is named.
const Environment kManaged{{"HSTREAM_JOB_MANIFEST", "/work/game/runs/1/run.yaml"}};

std::vector<char*> Pointers(std::vector<std::string>& words) {
  std::vector<char*> pointers;
  for (std::string& word : words)
    pointers.push_back(word.data());
  pointers.push_back(nullptr);
  return pointers;
}

// What a process's words are refused with under an environment of the test's own: the first of them is the
// program's own name.
std::optional<std::string> RefusedOfAProcess(std::vector<std::string> words, const Environment& environment) {
  std::vector<char*> pointers = Pointers(words);
  return amd::JobLineRefused(static_cast<int>(words.size()), pointers.data(), [&](const char* name) -> const char* {
    const auto found = environment.find(name);
    return found == environment.end() ? nullptr : found->second.c_str();
  });
}

// What the line is refused with in a managed run, or under another environment of the test's own.
std::optional<std::string> Refused(std::vector<std::string> words, const Environment& environment = kManaged) {
  words.insert(words.begin(), "hstream-cli-one");
  return RefusedOfAProcess(std::move(words), environment);
}

// A job's line with these sinks, and more: the words the exporter writes.
std::vector<std::string> Job(const std::string& sinks, std::vector<std::string> more = {}) {
  std::vector<std::string> line{
      "-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks, "--encode-job"};
  line.insert(line.end(), more.begin(), more.end());
  return line;
}

bool Holds(std::vector<std::string> words) {
  words.insert(words.begin(), "hstream-cli-one");
  std::vector<char*> pointers = Pointers(words);
  return amd::LineHoldsTheJobsFlag(static_cast<int>(words.size()), pointers.data());
}

std::vector<std::string> Without(std::vector<std::string> words) {
  std::vector<char*> pointers = Pointers(words);
  return amd::WithoutTheJobsFlag(static_cast<int>(words.size()), pointers.data());
}

bool StitchedOnly(std::vector<std::string> words) {
  words.insert(words.begin(), "hstream-cli-one");
  std::vector<char*> pointers = Pointers(words);
  return amd::IsTheStitchedOnlyJob(static_cast<int>(words.size()), pointers.data());
}

std::vector<std::string> WithoutTheStage(std::vector<std::string> words) {
  std::vector<char*> pointers = Pointers(words);
  return amd::WithoutTheJobsFlagAndTheStage(static_cast<int>(words.size()), pointers.data());
}

const std::string kBenchmark =
    " needs a time limit and cannot run calibration, cleanup, scans, previews, pacing or "
    "publication";
const std::string kDetection =
    "an encode job that is a benchmark (--encode-job with --benchmark-detection): The detection benchmark" + kBenchmark;
const std::string kStitching =
    "an encode job that is a benchmark (--encode-job with --benchmark-stitching-only): The stitching benchmark" +
    kBenchmark;
const char kMaterializes[] =
    "an encode job that materializes selected frames (--encode-job with --stitching-materialize-selected-frames): "
    "Frame materialization cannot run previews, publication, scans, masks or cleanup";
const char kNoEncoder[] =
    "an encode job with no file encoder (--enable-sinks names none): An encoding job requires at least one enabled "
    "file encoder";
const char kDirect[] =
    "an encode job outside a managed run (--encode-job without HSTREAM_JOB_MANIFEST): run the script hstream-job "
    "exports";
const char kWatch[] =
    "watching a batch run in a browser (--encode-job under HSTREAM_BATCH_PREVIEW_DIR): export the job without "
    "--watch-program";
std::string Scans(const std::string& option) {
  return "an encode job that scans for players (--encode-job with --" + option +
      "): a player scan writes its report and no archive";
}
std::string NoEncoder(const std::string& sink) {
  return "an encode job's line that names a sink that is no file encoder (" + sink +
      "): a job writes archives alone (ENCODE_FILE, ENCODE_PROGRAM_4K_FILE, ENCODE_PROGRAM_MOBILE_FILE, "
      "ENCODE_STITCHED_FILE)";
}
std::string PanoramaWith(const std::string& sink) {
  return "a Stitching Calibration encode job with a Program archive (--encode-job with --stitching-calibration-only "
         "and " +
      sink + "): Stitching Calibration encoding jobs can only save Archive Stitched";
}

// Which lines hold the flag, and the line without it.
void TestTheFlag() {
  Expect(Holds(Job("ENCODE_FILE")), "the exporter's line holds the flag");
  Expect(Holds({"--encode-job", "-g", "game"}), "the flag as the line's first word");
  Expect(Holds({"-g", "game", "--encode-job", "--encode-job"}), "the flag twice");
  Expect(!Holds({"-g", "game", "--enable-sinks=ENCODE_FILE"}), "a line without the flag");
  // A flag that is given a value is none here: the start-up opens no line with one.
  Expect(!Holds({"-g", "game", "--encode-job=1"}), "the flag with a value is no flag");
  Expect(!Holds({"-g", "game", "--encode-job="}), "nor with an empty one");
  Expect(!Holds({"-g", "game", "--label=--encode-job"}), "the flag's word behind another option's `=` is a value");
  Expect(!Holds({"-g", "game", "--encode-jobs"}), "a word that only begins as the flag");
  Expect(!Holds({"-g", "game", "-encode-job", "encode-job", "--ENCODE-JOB"}), "the flag is written one way");
  // The program's own name is no word of the line.
  {
    std::vector<std::string> words{"--encode-job", "-g", "game"};
    std::vector<char*> pointers = Pointers(words);
    Expect(!amd::LineHoldsTheJobsFlag(3, pointers.data()), "a program called as the flag is written holds no flag");
    Expect(!amd::LineHoldsTheJobsFlag(1, pointers.data()), "the program's name alone");
    Expect(!amd::LineHoldsTheJobsFlag(0, nullptr), "no line");
  }

  using Words = std::vector<std::string>;
  Expect(
      Without({"cli", "-g", "game", "--enable-sinks=ENCODE_FILE", "--encode-job", "--options=a.b=1"}) ==
          Words({"cli", "-g", "game", "--enable-sinks=ENCODE_FILE", "--options=a.b=1"}),
      "the line without the flag keeps every other word in its place");
  Expect(Without({"cli", "--encode-job", "-g", "game"}) == Words({"cli", "-g", "game"}), "the flag first");
  Expect(Without({"cli", "-g", "game", "--encode-job"}) == Words({"cli", "-g", "game"}), "the flag last");
  Expect(
      Without({"cli", "--encode-job", "-g", "game", "--encode-job"}) == Words({"cli", "-g", "game"}),
      "the flag twice is taken out twice");
  Expect(Without({"cli", "-g", "game"}) == Words({"cli", "-g", "game"}), "a line without the flag is itself");
  Expect(
      Without({"cli", "-g", "game", "--encode-job=1", "--label=--encode-job", "--encode-jobs"}) ==
          Words({"cli", "-g", "game", "--encode-job=1", "--label=--encode-job", "--encode-jobs"}),
      "only the flag as it is written is taken out");
  Expect(
      Without({"--encode-job", "-g", "game", "--encode-job"}) == Words({"--encode-job", "-g", "game"}),
      "the program's own name stays, whatever the program is called");
  Expect(Without({"cli"}) == Words({"cli"}), "the program's name alone");
  Expect(amd::WithoutTheJobsFlag(0, nullptr).empty(), "no line is no word");
}

// What the AMD launcher's parser makes of a job's line: nothing with the flag, for which it has no word,
// and Program into the line's archives without it.
void TestTheLaunchersReading() {
  const auto launchers = [](std::vector<std::string> words) {
    return hm::program::ParseAmdPipelineOptions(std::move(words), /*help=*/false, /*shared_application=*/true);
  };
  std::vector<std::string> line = Job("ENCODE_PROGRAM_4K_FILE", {"--options=pipeline.hmaudio.enable=1"});
  line.insert(line.begin(), "hstream-cli-one");
  const auto flagged = launchers(line);
  Expect(
      absl::IsInvalidArgument(flagged.status()) && flagged.status().message() == "Unknown option --encode-job",
      "the launcher's parser has no word for the job's flag, in the launcher's words: " + flagged.status().ToString());
  const auto read = launchers(Without(line));
  Expect(read.ok(), "the launcher's parser reads the line without the flag: " + std::string(read.status().message()));
  if (read.ok()) {
    Expect(read->game == "game", "the game of the line without the flag: " + read->game);
    Expect(read->sinks == std::set<std::string>{"ENCODE_PROGRAM_4K_FILE"}, "its sinks are the line's archive");
    Expect(!read->calibration_only && !read->benchmark_detection && !read->benchmark_stitching, "it is Program's");
    Expect(
        read->options == std::vector<std::string>{"pipeline.hmaudio.enable=1"},
        "and its options are the line's, in their order");
  }
  // The four archives, as the exporter orders them.
  line = Job("ENCODE_FILE,ENCODE_PROGRAM_4K_FILE,ENCODE_PROGRAM_MOBILE_FILE,ENCODE_STITCHED_FILE");
  line.insert(line.begin(), "hstream-cli-one");
  const auto four = launchers(Without(line));
  Expect(four.ok() && four->sinks.size() == 4, "the four archives of a job's line without the flag");
}

// The stitched-only job: which lines are it, the line the launcher's parser is handed for it, and what that
// parser makes of the line with the stage's word and without.
void TestTheStitchedOnlyJob() {
  const std::vector<std::string> stage{"--stitching-calibration-only"};
  Expect(StitchedOnly(Job("ENCODE_STITCHED_FILE", stage)), "the exporter's line of a stitched-only job");
  Expect(
      StitchedOnly(
          {"--stitching-calibration-only", "--encode-job", "-g", "game", "--enable-sinks", "ENCODE_STITCHED_FILE"}),
      "its words in another order, the sinks as a word of their own");
  Expect(!StitchedOnly(Job("ENCODE_STITCHED_FILE")), "without the stage's flag it is Program's line");
  Expect(
      !StitchedOnly({"-g", "game", "--enable-sinks=ENCODE_STITCHED_FILE", "--stitching-calibration-only"}),
      "without the job's flag it is no job");
  Expect(!StitchedOnly(Job("ENCODE_STITCHED_FILE,ENCODE_FILE", stage)), "a Program archive beside the stitched one");
  Expect(!StitchedOnly(Job("ENCODE_STITCHED_FILE,ENCODE_STITCHED_FILE", stage)), "the stitched archive twice");
  Expect(!StitchedOnly(Job("ENCODE_STITCHED_FILE,", stage)), "an empty name behind the stitched archive");
  Expect(!StitchedOnly(Job("FAKE", stage)), "the sink that discards on the panorama's line");
  Expect(!StitchedOnly(Job("", stage)), "no sink on the panorama's line");
  Expect(!StitchedOnly({"-g", "game", "--encode-job", "--stitching-calibration-only"}), "no sinks named");
  Expect(
      !StitchedOnly(Job("ENCODE_STITCHED_FILE", {"--stitching-calibration-only=1"})),
      "the stage's flag with a value is no stage");
  Expect(
      !StitchedOnly(Job("ENCODE_STITCHED_FILE", {"--stitching-calibration-only", "--enable-sinks=ENCODE_FILE"})),
      "the sinks named twice: the last list is read");

  using Words = std::vector<std::string>;
  Expect(
      WithoutTheStage(
          {"cli",
           "-g",
           "game",
           "--stitching-calibration-only",
           "--enable-sinks=ENCODE_STITCHED_FILE",
           "--encode-job",
           "--options=a.b=1"}) ==
          Words({"cli", "-g", "game", "--enable-sinks=ENCODE_STITCHED_FILE", "--options=a.b=1"}),
      "the line without the job's flag and the stage's keeps every other word in its place");
  Expect(
      WithoutTheStage({"--encode-job", "--stitching-calibration-only", "--encode-job"}) == Words({"--encode-job"}),
      "the program's own name stays, whatever the program is called");
  Expect(
      WithoutTheStage({"cli", "--stitching-calibration-only=1", "--label=--stitching-calibration-only"}) ==
          Words({"cli", "--stitching-calibration-only=1", "--label=--stitching-calibration-only"}),
      "only the two words as they are written are taken out");
  Expect(amd::WithoutTheJobsFlagAndTheStage(0, nullptr).empty(), "no line is no word");

  const auto launchers = [](std::vector<std::string> words) {
    return hm::program::ParseAmdPipelineOptions(std::move(words), /*help=*/false, /*shared_application=*/true);
  };
  std::vector<std::string> line =
      Job("ENCODE_STITCHED_FILE", {"--stitching-calibration-only", "--options=hstream_ui.job.capture_telemetry=false"});
  line.insert(line.begin(), "hstream-cli-one");
  const auto panorama = launchers(Without(line));
  Expect(
      !panorama.ok() &&
          panorama.status().message() == "Stitched calibration playback supports the RENDER and FAKE sinks",
      "the launcher's parser takes no archive on the panorama's line: " + std::string(panorama.status().message()));
  const auto read = launchers(WithoutTheStage(line));
  Expect(
      read.ok(),
      "the launcher's parser reads the line without the stage's word: " + std::string(read.status().message()));
  if (read.ok()) {
    Expect(read->game == "game", "the game of that line: " + read->game);
    Expect(read->sinks == std::set<std::string>{"ENCODE_STITCHED_FILE"}, "its one sink is the stitched archive");
    Expect(!read->calibration_only, "and it is Program's line to the parser: the start-up puts the stage back");
    Expect(
        read->options == std::vector<std::string>{"hstream_ui.job.capture_telemetry=false"},
        "its options are the line's");
  }
}

void TestTheLine() {
  // A line without the flag is none of this, whatever it holds and under whatever environment.
  const Environment watched{{"HSTREAM_BATCH_PREVIEW_DIR", "/games/game"}};
  for (const auto& line : std::vector<std::vector<std::string>>{
           {"-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_FILE"},
           {"-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--benchmark-detection", "-t=5"},
           {"-g", "game", "--enable-sinks=RENDER", "--stitching-calibration-only"},
           {"-g", "game", "--enable-sinks=ENCODE_STITCHED_FILE", "--stitching-calibration-only"},
           {"-g", "game", "--enable-sinks=WEBRTC", "--stitching-player-scan-output=/tmp/report"},
           {"-g", "game", "--enable-sinks=FAKE", "--encode-job=1"},
           {"-g", "game", "--enable-sinks=FAKE", "--label=--encode-job"},
           {"-g", "game"},
           {}}) {
    Expect(!Refused(line), "a line without the flag is not asked: " + Said(Refused(line)));
    Expect(!Refused(line, {}), "nor outside a managed run: " + Said(Refused(line, {})));
    Expect(!Refused(line, watched), "nor under a browser's watch: " + Said(Refused(line, watched)));
  }
  // The program's own name is no word of the line.
  Expect(
      !RefusedOfAProcess({"--encode-job", "-g", "game", "--enable-sinks=FAKE"}, {}),
      "a program called as the flag is written runs no job");

  // The job the start-up opens: each archive alone, all four, in any order, each sink once or twice, with
  // the words a recipe keeps, the flag wherever it stands.
  for (const auto& line : std::vector<std::vector<std::string>>{
           Job("ENCODE_FILE"),
           Job("ENCODE_PROGRAM_4K_FILE"),
           Job("ENCODE_PROGRAM_MOBILE_FILE"),
           Job("ENCODE_STITCHED_FILE,ENCODE_FILE"),
           Job("ENCODE_FILE,ENCODE_PROGRAM_4K_FILE,ENCODE_PROGRAM_MOBILE_FILE,ENCODE_STITCHED_FILE"),
           Job("ENCODE_STITCHED_FILE,ENCODE_PROGRAM_MOBILE_FILE,ENCODE_PROGRAM_4K_FILE,ENCODE_FILE"),
           Job("ENCODE_FILE,ENCODE_FILE"),
           Job("ENCODE_PROGRAM_4K_FILE",
               {"--options=hstream_ui.job.capture_telemetry=false", "--options=pipeline.hmaudio.enable=1"}),
           Job("ENCODE_PROGRAM_4K_FILE", {"--output-label=evening", "--start-time=60", "-t", "2"}),
           {"--encode-job", "-g", "game", "--enable-sources", "URI-MULTIPLE", "--enable-sinks", "ENCODE_FILE"},
           {"-g", "game", "--encode-job", "--enable-sinks=ENCODE_FILE", "--encode-job"}})
    Expect(
        !Refused(line),
        "a job into file encoders under a manifest holds nothing that is refused: " + Said(Refused(line)));
  // Another variable of a managed run, and the variable of a browser's watch for a run that is watched some
  // other way, are not asked.
  Environment more = kManaged;
  more["HSTREAM_JOB_MANAGED_RUNTIME"] = "1";
  more["HSTREAM_PROGRAM_WATCH"] = "1";
  more["HSTREAM_ARCHIVE_RUN_ID"] = "1";
  Expect(
      !Refused(Job("ENCODE_FILE"), more),
      "what else a finalizer and a script set: " + Said(Refused(Job("ENCODE_FILE"), more)));

  // A benchmark's flag beside the job's: the application's sentence, the detection benchmark's for both.
  Expect(
      Refused(Job("ENCODE_FILE", {"--benchmark-detection", "-t=5"})) == kDetection,
      "the detection benchmark as a job: " + Said(Refused(Job("ENCODE_FILE", {"--benchmark-detection", "-t=5"}))));
  Expect(
      Refused(Job("FAKE", {"--benchmark-stitching-only", "-t=5"})) == kStitching,
      "the stitching benchmark as a job: " + Said(Refused(Job("FAKE", {"--benchmark-stitching-only", "-t=5"}))));
  Expect(
      Refused(Job("FAKE", {"--benchmark-stitching-only", "--benchmark-detection"})) == kDetection,
      "both benchmarks: the detection benchmark's sentence, as the application says it");
  Expect(
      !Refused(Job("ENCODE_FILE", {"--benchmark-detection=1", "--label=--benchmark-stitching-only"})),
      "a benchmark's flag with a value, or as a label's value, is no benchmark");

  // The frames' materialization: the application's sentence.
  Expect(
      Refused(Job("ENCODE_STITCHED_FILE", {"--stitching-materialize-selected-frames"})) == kMaterializes,
      "the frames' materialization as a job: " +
          Said(Refused(Job("ENCODE_STITCHED_FILE", {"--stitching-materialize-selected-frames"}))));
  Expect(
      !Refused(Job("ENCODE_FILE", {"--stitching-materialize-selected-frames=1"})),
      "the materialization's flag with a value is no flag");

  // A player scan, by the first of its five options, in either form of an option with a value.
  for (const char* option :
       {"stitching-player-scan-output",
        "stitching-player-scan-reference",
        "stitching-player-scan-playback-start",
        "stitching-player-scan-interval-ms",
        "stitching-player-scan-frame-count"}) {
    Expect(
        Refused(Job("ENCODE_FILE", {std::string("--") + option + "=7"})) == Scans(option),
        std::string("a player scan as a job, by --") + option +
            "=: " + Said(Refused(Job("ENCODE_FILE", {std::string("--") + option + "=7"}))));
    Expect(
        Refused(Job("FAKE", {std::string("--") + option, "7"})) == Scans(option),
        std::string("and by --") + option + " as a word of its own");
  }
  Expect(
      Refused(Job("ENCODE_FILE", {"--stitching-player-scan-frame-count=4", "--stitching-player-scan-output=/r"})) ==
          Scans("stitching-player-scan-frame-count"),
      "two of the scan's options: the first on the line is named");
  Expect(
      !Refused(Job("ENCODE_FILE", {"--label=--stitching-player-scan-output", "--stitching-player-scan-outputs=1"})),
      "a scan's option as a label's value, and a word that only begins as one, are no scan");
  // The words the start-up knows a scan's line and a materialization's by (ScanLaunch.h, unit 31f): every
  // word of a playback's line comes to this question, so each of those is one this file refuses beside the
  // job's flag. A word added to that unit's lists and not to this file's fails here.
  for (const char* option : amd::scan::kScanValues)
    Expect(
        Refused(Job("ENCODE_FILE", {std::string("--") + option + "=7"})) == Scans(option),
        std::string("the start-up's word of a scan's line is refused of a job: --") + option);
  for (const char* option : amd::scan::kScanNumbers)
    Expect(
        Refused(Job("ENCODE_FILE", {std::string("--") + option + "=7"})) == Scans(option),
        std::string("the start-up's number of a scan's line is refused of a job: --") + option);
  Expect(
      Refused(Job("ENCODE_FILE", {std::string("--") + amd::scan::kMaterializationFlag})) == kMaterializes,
      "the start-up's flag of a materialization's line is refused of a job");

  // The sinks: none.
  Expect(
      Refused({"-g", "game", "--encode-job"}) == kNoEncoder,
      "a job that names no sinks: " + Said(Refused({"-g", "game", "--encode-job"})));
  Expect(Refused(Job("")) == kNoEncoder, "a job whose sinks' list is empty: " + Said(Refused(Job(""))));
  Expect(Refused(Job(",")) == kNoEncoder, "a job whose sinks' list holds empty names alone");
  Expect(
      Refused({"-g", "game", "--encode-job", "--enable-sinks"}) == kNoEncoder,
      "the sinks named as the line's last word are none, and nothing behind the line's end is read");
  // A sink that is no file encoder, by the first such name as it is written.
  for (const char* sink :
       {"FAKE", "RENDER", "WEBRTC", "RTSP", "ENCODE_FILE2", "encode_file", " ENCODE_FILE", "ENCODE_FILE "})
    Expect(
        Refused(Job(sink)) == NoEncoder(sink),
        std::string("a sink that is no file encoder: [") + sink + "]: " + Said(Refused(Job(sink))));
  Expect(
      Refused(Job("ENCODE_FILE,FAKE,RENDER")) == NoEncoder("FAKE"),
      "an archive, the sink that discards and the render sink: the first that is no file encoder is named");
  Expect(Refused(Job("RENDER,ENCODE_FILE")) == NoEncoder("RENDER"), "the render sink before an archive");
  Expect(Refused(Job("ENCODE_FILE,")) == NoEncoder(""), "an empty name behind an archive is no file encoder");
  Expect(
      Refused({"-g", "game", "--enable-sinks", "ENCODE_PROGRAM_4K_FILE,WEBRTC", "--encode-job"}) == NoEncoder("WEBRTC"),
      "the sinks as a word of their own");
  // The sinks named twice: the last list is the launch's.
  Expect(
      Refused(Job("ENCODE_FILE", {"--enable-sinks=FAKE"})) == NoEncoder("FAKE"),
      "the sinks named twice, the last with the sink that discards");
  Expect(!Refused(Job("FAKE", {"--enable-sinks", "ENCODE_FILE"})), "the sinks named twice, the last an archive");

  // The panorama's line: a Program archive on it in the application's sentence, by the first of the list;
  // the stitched archive alone is the stitched-only job.
  const std::vector<std::string> stage{"--stitching-calibration-only"};
  Expect(
      Refused(Job("ENCODE_STITCHED_FILE,ENCODE_FILE", stage)) == PanoramaWith("ENCODE_FILE"),
      "the Program archive on the panorama's line: " + Said(Refused(Job("ENCODE_STITCHED_FILE,ENCODE_FILE", stage))));
  Expect(
      Refused(Job("ENCODE_PROGRAM_MOBILE_FILE,ENCODE_PROGRAM_4K_FILE", stage)) ==
          PanoramaWith("ENCODE_PROGRAM_MOBILE_FILE"),
      "two copies on the panorama's line: the first is named");
  Expect(
      Refused(Job("ENCODE_PROGRAM_4K_FILE", stage)) == PanoramaWith("ENCODE_PROGRAM_4K_FILE"),
      "the 4K copy alone on the panorama's line");
  // The stitched archive alone on that line is the stitched-only job, which nothing here refuses under a
  // manifest; the stitched archive twice is the launcher's parser's to turn down.
  const std::vector<std::string> exported =
      Job("ENCODE_STITCHED_FILE", {"--stitching-calibration-only", "--options=hstream_ui.job.capture_telemetry=false"});
  Expect(
      !Refused(Job("ENCODE_STITCHED_FILE", stage)),
      "the stitched-only job: " + Said(Refused(Job("ENCODE_STITCHED_FILE", stage))));
  Expect(!Refused(exported), "the stitched-only job as the exporter writes it: " + Said(Refused(exported)));
  Expect(Refused(exported, {}) == kDirect, "the stitched-only job with no manifest");
  Expect(
      !Refused(Job("ENCODE_STITCHED_FILE,ENCODE_STITCHED_FILE", stage)),
      "the stitched archive twice is not refused here");
  Expect(
      !Refused(Job("ENCODE_STITCHED_FILE", {"--stitching-calibration-only=1", "--label=--stitching-calibration-only"})),
      "the stage's flag with a value, or as a label's value, is no stage: the stitched archive on Program's line");

  // Outside a managed run: a manifest that is not named, or named nothing.
  Expect(
      Refused(Job("ENCODE_FILE"), {}) == kDirect, "a job with no manifest: " + Said(Refused(Job("ENCODE_FILE"), {})));
  Expect(Refused(Job("ENCODE_FILE"), {{"HSTREAM_JOB_MANIFEST", ""}}) == kDirect, "a manifest's name that is empty");
  Expect(
      Refused(Job("ENCODE_FILE"), {{"HSTREAM_JOB_MANAGED_RUNTIME", "1"}, {"HSTREAM_ARCHIVE_RUN_ID", "1"}}) == kDirect,
      "another variable of a managed run names no manifest");
  // A browser's watch: the variable set, whatever it holds.
  for (const char* directory : {"/games/game", "", "0"}) {
    Environment watch = kManaged;
    watch["HSTREAM_BATCH_PREVIEW_DIR"] = directory;
    Expect(
        Refused(Job("ENCODE_FILE"), watch) == kWatch,
        std::string("a job under a browser's watch [") + directory + "]: " + Said(Refused(Job("ENCODE_FILE"), watch)));
  }

  // The order: a benchmark, the materialization, a scan, the sinks, the panorama's line, the manifest, the
  // watch.
  std::vector<std::string> all = Job("FAKE", {"--stitching-calibration-only", "--stitching-player-scan-output=/r"});
  Expect(Refused(all, watched) == Scans("stitching-player-scan-output"), "a scan is named before the sinks");
  all.push_back("--stitching-materialize-selected-frames");
  Expect(Refused(all, watched) == kMaterializes, "the materialization before a scan");
  all.push_back("--benchmark-stitching-only");
  Expect(Refused(all, watched) == kStitching, "and a benchmark before all of them");
  Expect(
      Refused(Job("FAKE", stage), watched) == NoEncoder("FAKE"),
      "a sink that is no file encoder is named before the panorama's line");
  Expect(Refused(Job("", stage), watched) == kNoEncoder, "and no sink at all before it too");
  Expect(
      Refused(Job("ENCODE_STITCHED_FILE,ENCODE_FILE", stage), watched) == PanoramaWith("ENCODE_FILE"),
      "a Program archive on the panorama's line before the manifest and the watch");
  Expect(Refused(Job("ENCODE_STITCHED_FILE", stage), watched) == kDirect, "the stitched-only job with no manifest");
  Expect(Refused(Job("ENCODE_FILE"), watched) == kDirect, "no manifest before the watch");
}

// The process's own environment, where none is handed over.
void TestTheProcessEnvironment() {
  std::vector<std::string> words{"hstream-cli-one", "-g", "game", "--enable-sinks=ENCODE_FILE", "--encode-job"};
  std::vector<char*> pointers = Pointers(words);
  const int count = static_cast<int>(words.size());
  unsetenv("HSTREAM_JOB_MANIFEST");
  unsetenv("HSTREAM_BATCH_PREVIEW_DIR");
  Expect(amd::JobLineRefused(count, pointers.data()) == kDirect, "no manifest in an environment that names none");
  setenv("HSTREAM_JOB_MANIFEST", "/runs/2/run.yaml", 1);
  Expect(!amd::JobLineRefused(count, pointers.data()), "the process's own manifest is read");
  setenv("HSTREAM_BATCH_PREVIEW_DIR", "", 1);
  Expect(amd::JobLineRefused(count, pointers.data()) == kWatch, "and the process's own watch, set to nothing");
  unsetenv("HSTREAM_BATCH_PREVIEW_DIR");
  unsetenv("HSTREAM_JOB_MANIFEST");
  // No word at all, and the program's name alone.
  Expect(!amd::JobLineRefused(1, pointers.data()), "a line of the program's name alone");
  Expect(!amd::JobLineRefused(0, nullptr), "no line");
}

// The application's statements that the refusals say a second time stand, each once, in the application's
// sources, and each sentence said here is a listed statement's own.
void TestTheApplicationsStatements(const char* configurator, const char* application) {
  const auto read = [](const char* source) {
    std::ifstream file(source);
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  };
  const auto stand_once = [&](const char* source, const auto& statements, const std::vector<const char*>& sentences) {
    const std::string code = read(source);
    Expect(!code.empty(), std::string("the application's source is read: ") + source);
    for (const char* statement : statements) {
      const size_t first = code.find(statement);
      Expect(
          first != std::string::npos && code.find(statement, first + 1) == std::string::npos,
          std::string("the application's statement stands once in ") + source + ": " + statement);
    }
    for (const char* sentence : sentences) {
      bool listed = false;
      for (const char* statement : statements)
        listed = listed || std::string(statement).find(sentence) != std::string::npos;
      Expect(listed, std::string("a sentence said a second time is a listed statement's: ") + sentence);
    }
  };
  stand_once(
      configurator,
      amd::kJobConfiguratorStatements,
      {amd::kJobNeedsAFileEncoder, amd::kPanoramaJobSavesTheStitchedArchive, "HSTREAM_BATCH_PREVIEW_DIR"});
  stand_once(
      application,
      amd::kJobApplicationStatements,
      {amd::kBenchmarkPublishesNothing,
       amd::kMaterializationPublishesNothing,
       "The detection benchmark",
       "The stitching benchmark"});
  // What a job's mask in passes stands on: each statement once, and the three in their order: the pace's
  // test, the stage the configurator is handed, the pass's own shaping behind the configurator.
  stand_once(application, amd::kJobPassStatements, {});
  const std::string code = read(application);
  size_t before = 0;
  for (const char* statement : amd::kJobPassStatements) {
    const size_t at = code.find(statement);
    Expect(
        at != std::string::npos && at >= before,
        std::string("the application's statements of a pass stand in their order: ") + statement);
    before = at == std::string::npos ? before : at;
  }
}
} // namespace

// A job that is not played yet (JobNotPlayedYet), each in its own sentence and in this order: one that
// calibrates while a prompt's variable asks for its prompt, one that makes its alignment, one that frames a
// saved alignment again, one that calibrates in the graph it asks for, and one whose rink mask is made again
// for a kept frame of another precision; nothing for a job that plays, for one whose rink mask is made in
// passes with nobody asked, and for one that turns the saved output and makes none of these.
void TestAJobNotPlayedYet() {
  // What the start-up sees, by what is set.
  const auto seen = [](const std::string& why, std::initializer_list<bool amd::JobsCalibration::*> set = {}) {
    amd::JobsCalibration launch;
    launch.why = why;
    for (const auto member : set)
      launch.*member = true;
    return launch;
  };
  const auto under = [](amd::JobsCalibration launch, const std::string& variables) {
    launch.prompted = variables;
    return launch;
  };
  const auto solves = &amd::JobsCalibration::solves;
  const auto reframes = &amd::JobsCalibration::reframes;
  const auto own_graph = &amd::JobsCalibration::in_its_own_graph;
  const auto masks = &amd::JobsCalibration::masks;
  const auto precision = &amd::JobsCalibration::for_another_precision;
  const auto switched_off = &amd::JobsCalibration::stitcher_makes_no_mask;
  const auto says = [](const std::string& why, const std::string& sentence) {
    return std::optional<std::string>(
        "an encode job of a game that would be calibrated first: game (" + why + "): " + sentence);
  };
  const std::string plays_saved =
      "a job plays a saved alignment, and makes a rink mask only where it is of a selected time, in passes of its "
      "own";
  const std::string frames = "a job frames no saved alignment again";
  const std::string another_precision =
      "a job makes no rink mask again for a frame the game keeps at another precision than the launch stitches at";
  const std::string makes_none =
      "the launch's settings switch the stitcher's own rink mask off "
      "(pipeline.hmstitcher.private-properties.calibrate-field-mask), so the application would make none and the job "
      "would play without one";
  const auto no_operator = [](const std::string& variables) {
    return "a job has no operator to answer a calibration's prompt (" + variables + ")";
  };
  const auto ask = [](const amd::JobsCalibration& launch) { return amd::JobNotPlayedYet("game", launch); };

  // Played: a game that plays, whatever the words and whatever the prompts' variables say; a rink mask in
  // passes of its own; a turn, which is none of these.
  Expect(!ask(seen("")), "a job of a game that plays is asked nothing more");
  Expect(!ask(seen("words that say nothing")), "whatever the words");
  Expect(
      !ask(under(seen(""), "HSTREAM_RINK_MASK_PAINT_FLOW")),
      "a job of a game that plays under a prompt's variable: no calibration, and no prompt");
  Expect(!ask(seen("no saved rink mask", {masks})), "a job whose rink mask is made in passes of its own is played");
  Expect(!ask(seen("the saved output is of another rotation")), "and a job that turns the saved output");
  // A prompt's variable, on a launch that calibrates in whatever way: said first.
  for (const auto& set : std::vector<std::vector<bool amd::JobsCalibration::*>>{
           {masks}, {solves}, {reframes, masks}, {own_graph, masks}, {masks, precision}, {solves, own_graph}}) {
    amd::JobsCalibration launch;
    launch.why = "why";
    for (const auto member : set)
      launch.*member = true;
    Expect(
        ask(under(launch, "HSTREAM_RINK_LEVELING_FLOW")) == says("why", no_operator("HSTREAM_RINK_LEVELING_FLOW")),
        "a job that calibrates under a prompt's variable is refused for the prompt, whatever it would make");
  }
  Expect(
      ask(under(seen("why", {masks}), "HSTREAM_PROJECTION_CROP_FLOW, HSTREAM_RINK_MASK_PAINT_FLOW")) ==
          says("why", no_operator("HSTREAM_PROJECTION_CROP_FLOW, HSTREAM_RINK_MASK_PAINT_FLOW")),
      "under two variables, both are named");
  // An alignment, and the launch's own graph.
  Expect(
      ask(seen("a pending calibration", {solves})) == says("a pending calibration", plays_saved),
      "a job that makes its alignment");
  Expect(
      ask(seen("no saved rink mask", {own_graph, masks})) == says("no saved rink mask", plays_saved),
      "a job whose rink mask is made in the graph it asks for");
  Expect(
      ask(seen("a completion the environment asks for", {own_graph})) ==
          says("a completion the environment asks for", plays_saved),
      "a job whose own graph completes a calibration");
  Expect(
      ask(seen("no saved state", {solves, own_graph, masks})) == says("no saved state", plays_saved),
      "a job that solves in the graph it asks for");
  // A saved alignment framed again (a pending view edit, unit 30g), whichever graph frames it: behind a
  // solve and before the launch's own graph and a mask of another precision.
  Expect(
      ask(seen("a pending view edit", {reframes, masks})) == says("a pending view edit", frames),
      "a job that frames a saved alignment again, its mask made in passes");
  Expect(
      ask(seen("a pending view edit", {reframes, own_graph})) == says("a pending view edit", frames),
      "a job that frames a saved alignment again in the graph it asks for");
  Expect(
      ask(seen("a pending view edit", {reframes, masks, precision})) == says("a pending view edit", frames),
      "a job that frames again over a kept frame of another precision");
  Expect(
      ask(seen("why", {solves, reframes, own_graph})) == says("why", plays_saved),
      "a job that makes its alignment is refused for that before a view edit");
  // A mask made again for a kept frame of another precision: the job's own sentence for it, behind the others.
  Expect(
      ask(seen("the saved rink mask keeps its frame at ten bits", {masks, precision})) ==
          says("the saved rink mask keeps its frame at ten bits", another_precision),
      "a job whose mask would be made again for another precision");
  Expect(
      ask(seen("why", {solves, masks, precision})) == says("why", plays_saved),
      "a job that makes its alignment is refused for that first");
  Expect(
      ask(seen("why", {own_graph, masks, precision})) == says("why", plays_saved),
      "and a job that calibrates in its own graph before a mask of another precision");
  // The stitcher's own switch of the mask, off in the launch's settings: the job the start-up sees make its mask
  // would make none. Asked of a job that makes a mask and of no other, and behind every other refusal.
  Expect(
      ask(seen("no saved rink mask", {masks, switched_off})) == says("no saved rink mask", makes_none),
      "a job whose rink mask the stitcher's own switch would not make");
  Expect(
      ask(seen("the saved output is of another rotation", {masks, switched_off})) ==
          says("the saved output is of another rotation", makes_none),
      "and a job that turns, whose turned output's mask it would not make");
  Expect(!ask(seen("", {switched_off})), "a job of a game that plays with the switch off makes no mask and is played");
  Expect(
      !ask(seen("the saved output is of another rotation", {switched_off})),
      "and a job that turns and makes no mask, as the stitched-only job does");
  Expect(
      ask(under(seen("why", {masks, switched_off}), "HSTREAM_RINK_LEVELING_FLOW")) ==
          says("why", no_operator("HSTREAM_RINK_LEVELING_FLOW")),
      "a prompt's variable is said before the switch");
  Expect(ask(seen("why", {solves, masks, switched_off})) == says("why", plays_saved), "an alignment before the switch");
  Expect(ask(seen("why", {reframes, masks, switched_off})) == says("why", frames), "a view framed again before it");
  Expect(
      ask(seen("why", {own_graph, masks, switched_off})) == says("why", plays_saved),
      "the launch's own graph before it");
  Expect(
      ask(seen("why", {masks, precision, switched_off})) == says("why", another_precision),
      "and a mask made again for another precision before it: the game has a mask, and the job would play with it");
}

int main(int argc, char* argv[]) {
  if (argc != 3) {
    std::cerr << "usage: " << argv[0] << " configurator.cpp PipelineApp.cpp" << std::endl;
    return 2;
  }
  TestTheFlag();
  TestAJobNotPlayedYet();
  TestTheLaunchersReading();
  TestTheStitchedOnlyJob();
  TestTheLine();
  TestTheProcessEnvironment();
  TestTheApplicationsStatements(argv[1], argv[2]);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
