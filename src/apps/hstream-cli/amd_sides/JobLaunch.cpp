// The exported job, at the start of a launch (JobLaunch.h): what a line with the job's flag may not hold,
// and the line as the AMD launcher's parser is handed it.
// docs/gpu-backend-one-application-plan.md, units 31g and 31j.
#include "src/apps/hstream-cli/amd_sides/JobLaunch.h"

#include <algorithm>
#include <cstdlib>
#include <string_view>

#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ScoreboardLaunch.h"

namespace hm::application::amd {
namespace {
constexpr char kStage[] = "stitching-calibration-only";
constexpr char kDetectionBenchmark[] = "benchmark-detection";
constexpr char kStitchingBenchmark[] = "benchmark-stitching-only";
constexpr char kMaterialization[] = "stitching-materialize-selected-frames";
constexpr char kSinks[] = "enable-sinks";
// The player scan's options: each takes a value, in both option tables.
constexpr const char* kScan[] = {
    "stitching-player-scan-output",
    "stitching-player-scan-reference",
    "stitching-player-scan-playback-start",
    "stitching-player-scan-interval-ms",
    "stitching-player-scan-frame-count"};
// The file encoders, by the names a line gives its sinks: the application's four encoder types
// (kJobConfiguratorStatements), the stitched archive's last.
constexpr const char* kProgramArchives[] = {"ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE", "ENCODE_PROGRAM_MOBILE_FILE"};
constexpr char kStitchedArchive[] = "ENCODE_STITCHED_FILE";

// What the line says of its job, its stage, its sinks and the three kinds of launch a job is none of.
struct Line {
  bool job = false, stage = false, detection_benchmark = false, stitching_benchmark = false, materializes = false;
  // The first of the scan's options the line holds, as it is named.
  std::string scan;
  // Whether the line names its sinks, and the last list it names.
  bool names_sinks = false;
  std::string sinks;
};

// The line's words, as both option tables read them: a flag stands bare, and an option's value stands behind
// its `=` or is the next word, which begins with no dash.
Line Read(int argc, char* argv[]) {
  Line line;
  for (int index = 1; index < argc; ++index) {
    const std::string_view word = argv[index];
    if (word.substr(0, 2) != "--")
      continue;
    const size_t equals = word.find('=');
    const std::string_view name = word.substr(2, equals == std::string_view::npos ? word.npos : equals - 2);
    if (equals == std::string_view::npos) {
      line.job = line.job || name == kJobFlag;
      line.stage = line.stage || name == kStage;
      line.detection_benchmark = line.detection_benchmark || name == kDetectionBenchmark;
      line.stitching_benchmark = line.stitching_benchmark || name == kStitchingBenchmark;
      line.materializes = line.materializes || name == kMaterialization;
    }
    for (const char* option : kScan)
      if (line.scan.empty() && name == option)
        line.scan = option;
    if (name != kSinks)
      continue;
    line.names_sinks = true;
    line.sinks = equals != std::string_view::npos ? std::string(word.substr(equals + 1))
                                                  : std::string(index + 1 < argc ? argv[index + 1] : "");
  }
  return line;
}

std::vector<std::string> Listed(const std::string& list) {
  std::vector<std::string> entries;
  for (size_t begin = 0; begin <= list.size();) {
    const size_t end = std::min(list.find(',', begin), list.size());
    entries.push_back(list.substr(begin, end - begin));
    begin = end + 1;
  }
  return entries;
}

bool IsAProgramArchive(const std::string& sink) {
  return std::any_of(
      std::begin(kProgramArchives), std::end(kProgramArchives), [&](const char* archive) { return sink == archive; });
}
} // namespace

bool LineHoldsTheJobsFlag(int argc, char* argv[]) {
  for (int index = 1; index < argc; ++index)
    if (std::string_view(argv[index]) == std::string("--") + kJobFlag)
      return true;
  return false;
}

std::vector<std::string> WithoutTheJobsFlag(int argc, char* argv[]) {
  std::vector<std::string> words;
  const std::string flag = std::string("--") + kJobFlag;
  for (int index = 0; index < argc; ++index)
    if (index == 0 || argv[index] != flag)
      words.emplace_back(argv[index]);
  return words;
}

bool IsTheStitchedOnlyJob(int argc, char* argv[]) {
  const Line line = Read(argc, argv);
  return line.job && line.stage && line.names_sinks && line.sinks == kStitchedArchive;
}

std::vector<std::string> WithoutTheJobsFlagAndTheStage(int argc, char* argv[]) {
  std::vector<std::string> words;
  const std::string flag = std::string("--") + kJobFlag, stage = std::string("--") + kStage;
  for (int index = 0; index < argc; ++index)
    if (index == 0 || (argv[index] != flag && argv[index] != stage))
      words.emplace_back(argv[index]);
  return words;
}

std::optional<std::string> JobLineRefused(
    int argc,
    char* argv[],
    const std::function<const char*(const char*)>& variable) {
  const Line line = Read(argc, argv);
  if (!line.job)
    return std::nullopt;
  const std::string flag = std::string("--") + kJobFlag;
  // A benchmark, the frames' materialization and a player scan publish nothing: the application's own
  // parser refuses the first two beside the flag, in these sentences.
  if (line.detection_benchmark || line.stitching_benchmark)
    return "an encode job that is a benchmark (" + flag + " with --" +
        (line.detection_benchmark ? kDetectionBenchmark : kStitchingBenchmark) +
        "): " + (line.detection_benchmark ? "The detection benchmark" : "The stitching benchmark") +
        kBenchmarkPublishesNothing;
  if (line.materializes)
    return "an encode job that materializes selected frames (" + flag + " with --" + kMaterialization +
        "): " + kMaterializationPublishesNothing;
  if (!line.scan.empty())
    return "an encode job that scans for players (" + flag + " with --" + line.scan +
        "): a player scan writes its report and no archive";
  // The sinks: file encoders alone, and one at least. The application switches every other sink of a job
  // off, which nothing of the start-up's reading would see.
  const std::vector<std::string> sinks = line.names_sinks ? Listed(line.sinks) : std::vector<std::string>();
  if (std::all_of(sinks.begin(), sinks.end(), [](const std::string& sink) { return sink.empty(); }))
    return "an encode job with no file encoder (--" + std::string(kSinks) + " names none): " + kJobNeedsAFileEncoder;
  for (const std::string& sink : sinks)
    if (!IsAProgramArchive(sink) && sink != kStitchedArchive)
      return "an encode job's line that names a sink that is no file encoder (" + sink +
          "): a job writes archives alone (ENCODE_FILE, ENCODE_PROGRAM_4K_FILE, ENCODE_PROGRAM_MOBILE_FILE, "
          "ENCODE_STITCHED_FILE)";
  // The panorama's line: the application saves the stitched archive alone there, which is the stitched-only
  // job; a Program archive on that line it refuses, in the sentence said here.
  if (line.stage) {
    for (const std::string& sink : sinks)
      if (IsAProgramArchive(sink))
        return "a Stitching Calibration encode job with a Program archive (" + flag + " with --" + kStage + " and " +
            sink + "): " + kPanoramaJobSavesTheStitchedArchive;
    // The stitched archive alone, named once: the stitched-only job, which is read as its own line
    // (IsTheStitchedOnlyJob). A list that names that archive twice is the launcher's parser's to turn down.
  }
  // A managed run, as the publication reads its name: one that is empty is none.
  const auto read = [&](const char* name) { return variable ? variable(name) : std::getenv(name); };
  const char* manifest = read("HSTREAM_JOB_MANIFEST");
  if (!manifest || !*manifest)
    return "an encode job outside a managed run (" + flag +
        " without HSTREAM_JOB_MANIFEST): run the script hstream-job exports";
  // A browser's watch: the application asks whether the variable is set, and no more.
  if (read("HSTREAM_BATCH_PREVIEW_DIR"))
    return "watching a batch run in a browser (" + flag +
        " under HSTREAM_BATCH_PREVIEW_DIR): export the job without --watch-program";
  return std::nullopt;
}

std::optional<std::string> JobNotPlayedYet(const std::string& game, const JobsCalibration& seen) {
  if (!seen.Calibrates())
    return std::nullopt;
  const std::string first = "an encode job of a game that would be calibrated first: " + game + " (" + seen.why + "): ";
  const char* const plays_saved =
      "a job plays a saved alignment, and makes a rink mask only where it is of a selected time, in passes "
      "of its own";
  if (!seen.prompted.empty())
    return first + "a job has no operator to answer a calibration's prompt (" + seen.prompted + ")";
  if (seen.solves)
    return first + plays_saved;
  if (seen.reframes)
    return first + "a job frames no saved alignment again";
  if (seen.in_its_own_graph)
    return first + plays_saved;
  if (seen.for_another_precision)
    return first +
        "a job makes no rink mask again for a frame the game keeps at another precision than the launch stitches at";
  if (seen.masks && seen.stitcher_makes_no_mask)
    return first +
        "the launch's settings switch the stitcher's own rink mask off "
        "(pipeline.hmstitcher.private-properties.calibrate-field-mask), so the application would make none and the "
        "job would play without one";
  return std::nullopt;
}

std::optional<std::string> JobsScoreboardNotPlayed(const ProgramLaunch& launch) {
  const std::string flag = std::string("--") + kJobFlag;
  // The launch's use of a scoreboard as the start-up reads it of every line: the board's own camera, which
  // supplies the picture and needs no corners. A use that does not read is the line's own question's to
  // refuse, and so is what a launch without corners does at its first picture (ScoreboardLaunch.h).
  const auto use = ReadScoreboardUse(launch);
  if (!use.ok())
    return std::nullopt;
  if (use->camera)
    return "an encode job with a scoreboard from its own camera (" + flag +
        " with rink.scoreboard.camera.enabled): no launch has played a job with a scoreboard's camera";
  return std::nullopt;
}

} // namespace hm::application::amd
