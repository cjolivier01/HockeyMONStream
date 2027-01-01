// The forms of a launch's line that the one application for AMD does not take (LaunchForms.h): one table
// of the words that are named, the kinds the two option tables do not read alike, the two sets of sinks,
// the scaled window, three questions of the launch's settings, what the application ends a launch for
// itself, the configuration's root, and the structural file's name.
// docs/gpu-backend-one-application-plan.md, unit 31h.
#include "src/apps/hstream-cli/amd_sides/LaunchForms.h"

#include <sys/stat.h>
#include <sys/types.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <map>
#include <system_error>
#include <utility>

#include "hstream/src/gst-plugins/gst-rink-map/RinkMapOverlay.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/detection/TileInferenceConfig.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "src/apps/hstream-cli/PlaybackProgress.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"

namespace hm::application::amd::forms {
namespace {

// A long option that is named, by its name without the dashes: what it is, and what to write instead.
struct Named {
  const char* name;
  const char* what;
  const char* write;
};

constexpr char kLeaveOut[] = "leave it out";
constexpr char kNoInt8[] = "leave it out: the AMD detector runs FP16 or FP32 and has no INT8 engine to calibrate";
constexpr char kWriteOptions[] = "write --options=KEY=VALUE";
constexpr char kWriteSources[] = "write --enable-sources=URI-MULTIPLE";
constexpr char kWriteSinks[] = "write --enable-sinks=SINKS";
constexpr char kWriteDevice[] = "write --options=runtime.amd.gpu_id=N";
constexpr char kWriteAGame[] = "write -g GAME --enable-sources=URI-MULTIPLE, which plays a game's two cameras";

// The one table of the long options that are named. The first is the AMD launcher's own; the others are
// the NVIDIA application's, which the launcher never had.
constexpr Named kOptions[] = {
    {"benchmark-stitching",
     "the AMD launcher's own stitching benchmark",
     "write --benchmark-stitching-only, which measures this program's graph"},
    {"show-stitching",
     "the stitcher's own window",
     "write --stitching-calibration-only with --enable-sinks=RENDER, which shows the panorama"},
    {"show-playtracker",
     "the play tracker's own window",
     "leave it out: a preview's Play layer draws the play tracker"},
    {"headless-render-video",
     "a render sink that shows no picture",
     "write --enable-sinks=FAKE, which plays into no window"},
    {"ui-preview-realtime", "the old name of a preview's pace", "write --render-realtime"},
    {"int8-sample-output", "the sampler of INT8 calibration images", kNoInt8},
    {"int8-sample-count", "the sampler of INT8 calibration images", kNoInt8},
    {"int8-sample-width", "the sampler of INT8 calibration images", kNoInt8},
    {"int8-sample-height", "the sampler of INT8 calibration images", kNoInt8},
    {"web-preview-run-id",
     "a browser's preview session",
     "leave it out: a preview of this program is --enable-sinks=RENDER"},
    {"source-render-window-ids",
     "the cameras' own render windows",
     "write each camera as a channel of --ui-preview-windows, source0:WINDOW"},
    {"tiledtext", "the tiled display's labels", "leave it out: this program's graph has no tiled display"},
    {"dump-pipeline-dot", "a dot file of the pipeline", kLeaveOut},
    {"gpu-id", "the NVIDIA application's option for the device", kWriteDevice},
    {"input-uri", "one stream by its address", kWriteAGame},
};

// A letter one of the two tables does not have, with the long form both read. `-o` is the launcher's; the
// others are the application's.
struct Letter {
  char letter;
  const char* what;
  const char* write;
};
constexpr Letter kLetters[] = {
    {'o', "the AMD launcher's letter for a launch's options", kWriteOptions},
    {'p', "the NVIDIA application's letter for a launch's options", kWriteOptions},
    {'e', "the NVIDIA application's letter for a launch's sources", kWriteSources},
    {'k', "the NVIDIA application's letter for a launch's sinks", kWriteSinks},
    {'x', "the NVIDIA application's letter for the device", kWriteDevice},
    {'d', "the NVIDIA application's letter for a dot file of the pipeline", kLeaveOut},
    {'i', "the NVIDIA application's letter for one stream by its address", kWriteAGame},
};

// The words that ask the application about itself, which it answers where one stands alone.
constexpr const char* kQuestions[] = {
    "--help",
    "-h",
    "-?",
    "--help-all",
    "--help-gst",
    "--version",
    "-v",
    "--version-all",
    "--benchmark-backend",
    "--program-batch-capabilities"};

bool IsAQuestion(std::string_view word) {
  return std::any_of(
      std::begin(kQuestions), std::end(kQuestions), [&](const char* question) { return word == question; });
}

// A number both tables read alike: decimal digits with no nought before them, short enough for an `int`.
bool PlainNumber(std::string_view text) {
  if (text.empty() || text.size() > 9 || (text.size() > 1 && text[0] == '0'))
    return false;
  return std::all_of(text.begin(), text.end(), [](char digit) { return digit >= '0' && digit <= '9'; });
}

NotTaken Of(const char* what, std::string_view spelled, const char* write) {
  return {std::string(what) + " (" + std::string(spelled) + ")", write};
}

// The long name a letter that takes a value stands for.
const char* LongName(char letter) {
  switch (letter) {
    case 'g':
      return "game-id";
    case 's':
      return "start-time";
    case 't':
      return "time-limit";
    case 'c':
      return "cfg-file";
  }
  return "";
}

// The three names a line holds once, and what a line names them for.
constexpr std::pair<const char*, const char*> kOnce[] = {
    {"game-id", "the game"},
    {"enable-sinks", "the sinks"},
    {"enable-sources", "the sources"}};

} // namespace

std::string NotTakenText(const char* function, const NotTaken& form) {
  return amd::NotTakenText(function, form.what.c_str(), form.write.c_str());
}

std::optional<NotTaken> LineFormRefused(int argc, char* argv[], const OptionKinds& takes) {
  if (argc < 2)
    return NotTaken{"a launch of no words", "write -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=SINKS"};
  // A line of questions alone is the application's to answer.
  if (std::all_of(argv + 1, argv + argc, [](const char* word) { return IsAQuestion(word); }))
    return std::nullopt;
  int named[3] = {0, 0, 0};
  // The benchmark a line asks for, by its flag as the line spells it; and its duration.
  std::string_view benchmark;
  bool clip_end = false, limit = false;
  for (int index = 1; index < argc; ++index) {
    const std::string_view word = argv[index];
    std::string_view name;
    std::string_view value;
    bool has_value = false;
    Takes kind = Takes::kValue;
    if (IsAQuestion(word) || IsAQuestion(word.substr(0, word.find('='))))
      return Of("a question among a launch's words", word, "ask it alone");
    if (word == "--")
      return Of(
          "the word that ends a line's options",
          word,
          "leave it out: every word of a launch's line is an option or an option's value");
    if (word.substr(0, 2) == "--") {
      const size_t equals = word.find('=');
      name = word.substr(2, equals == std::string_view::npos ? word.npos : equals - 2);
      has_value = equals != std::string_view::npos;
      if (has_value)
        value = word.substr(equals + 1);
      for (const Named& option : kOptions)
        if (name == option.name)
          return Of(option.what, "--" + std::string(name), option.write);
      kind = takes ? takes(name) : Takes::kNoWord;
      if (kind == Takes::kNoWord) {
        // A word of neither table and not of the list: not named, and neither is the word behind it, which
        // may be its value.
        if (!has_value && index + 1 < argc && argv[index + 1][0] != '-')
          ++index;
        continue;
      }
      if (kind == Takes::kBare) {
        if (has_value)
          return NotTaken{"a flag that is given a value (" + std::string(word) + ")", "write --" + std::string(name)};
        if (benchmark.empty() && (name == "benchmark-detection" || name == "benchmark-stitching-only"))
          benchmark = name;
        continue;
      }
    } else if (word.size() >= 2 && word[0] == '-') {
      const char letter = word[1];
      if (word.size() == 2 && std::strchr(kBareLetters, letter))
        continue;
      if (word.size() == 2 && std::strchr(kLettersWithAValue, letter)) {
        name = LongName(letter);
      } else if (word.substr(0, 3) == "-t=") {
        name = LongName('t');
        has_value = true;
        value = word.substr(3);
      } else if (word.size() == 2) {
        for (const Letter& known : kLetters)
          if (letter == known.letter)
            return Of(known.what, word, known.write);
        // A letter neither table has: both refuse it, in their own words. The word behind it is not judged.
        if (index + 1 < argc && argv[index + 1][0] != '-')
          ++index;
        continue;
      } else {
        return Of(
            "letters in a group, or a letter with its value attached",
            word,
            "write each option as a word of its own, and its value as --name=value");
      }
    } else {
      return Of("a word that is neither an option nor an option's value", word, "write it as --name=value");
    }
    // An option that takes a value: behind its `=`, or the next word.
    if (!has_value) {
      // A value's option as the line's last word: both tables refuse it alike.
      if (index + 1 >= argc)
        break;
      value = argv[index + 1];
      if (!value.empty() && value[0] == '-')
        return NotTaken{
            "a value that begins with a dash as a word of its own (" + std::string(word) + " " + std::string(value) +
                ")",
            "write --" + std::string(name) + "=" + std::string(value)};
      ++index;
    }
    if (kind == Takes::kNumber && !PlainNumber(value))
      return NotTaken{
          "a number the two option tables do not read alike (--" + std::string(name) + "=" + std::string(value) + ")",
          "write it in decimal digits with no nought before them"};
    for (size_t once = 0; once < std::size(kOnce); ++once) {
      if (name != kOnce[once].first)
        continue;
      if (++named[once] == 2)
        return NotTaken{
            std::string(kOnce[once].second) + " named twice (--" + std::string(name) + ")",
            "name " + std::string(once == 0 ? "it" : "them") + " once"};
    }
    clip_end = clip_end || name == "clip-end-time";
    limit = limit || name == "time-limit";
  }
  if (!benchmark.empty() && !limit) {
    if (clip_end)
      return NotTaken{"a benchmark's duration by a clip's end (--clip-end-time)", "write --time-limit=SECONDS"};
    return NotTaken{
        std::string(benchmark == "benchmark-detection" ? "the detection benchmark" : "the stitching benchmark") +
            " without a time limit (--" + std::string(benchmark) + ")",
        "write --time-limit=SECONDS"};
  }
  if (named[0] == 1 && named[1] == 1 && named[2] == 0)
    return NotTaken{"a line that does not name its sources", kWriteSources};
  return std::nullopt;
}

std::optional<NotTaken> SinkSetRefused(const std::set<std::string>& sinks, bool calibration_only) {
  static const std::set<std::string> kArchives{
      "ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE", "ENCODE_PROGRAM_MOBILE_FILE", "ENCODE_STITCHED_FILE"};
  if (calibration_only || !sinks.count("FAKE"))
    return std::nullopt;
  const bool archives =
      std::any_of(sinks.begin(), sinks.end(), [](const std::string& sink) { return kArchives.count(sink) != 0; });
  if (!archives)
    return std::nullopt;
  std::string list;
  for (const std::string& sink : sinks)
    list += (list.empty() ? "" : ",") + sink;
  return NotTaken{
      std::string("the sink that discards beside ") + (sinks.count("RENDER") ? "a preview and archives" : "archives") +
          " (--enable-sinks=" + list + ")",
      "leave FAKE out: it adds nothing to a launch that writes an archive"};
}

std::optional<NotTaken> ShowScaledRefused(double ratio, bool calibration_only, bool renders) {
  if (ratio == 0)
    return NotTaken{
        "a window scaled to nought (--show-scaled=0)", "write --enable-sinks=FAKE, which plays into no window"};
  if (!std::isfinite(ratio) || ratio < 0)
    return NotTaken{"a window's scale that is no ratio above nought (--show-scaled)", "write a ratio above nought"};
  if (!calibration_only)
    return NotTaken{
        "the panorama's scaled window on a line that is not the panorama's (--show-scaled)",
        "leave it out: Program's preview has the size its settings give; the panorama's line is "
        "--stitching-calibration-only"};
  if (!renders)
    return NotTaken{
        "the panorama's scaled window without the render sink (--show-scaled)",
        "write --enable-sinks=RENDER beside it"};
  return std::nullopt;
}

std::optional<NotTaken> ShowScaledLineRefused(int argc, char* argv[]) {
  // The line's words as both option tables read them: a flag stands bare, and an option's value stands
  // behind its `=` or is the next word. Of an option that stands twice the last is read.
  bool stage = false, renders = false;
  const char* ratio = nullptr;
  for (int index = 1; index < argc; ++index) {
    const std::string_view word = argv[index];
    if (word.substr(0, 2) != "--")
      continue;
    const size_t equals = word.find('=');
    const std::string_view name = word.substr(2, equals == std::string_view::npos ? word.npos : equals - 2);
    if (equals == std::string_view::npos && name == "stitching-calibration-only")
      stage = true;
    if (name != "show-scaled" && name != "enable-sinks")
      continue;
    const char* value = equals != std::string_view::npos ? argv[index] + equals + 1
        : index + 1 < argc                               ? argv[index + 1]
                                                         : "";
    if (name == "show-scaled") {
      ratio = value;
      continue;
    }
    renders = false;
    const std::string_view sinks = value;
    for (size_t begin = 0; begin <= sinks.size();) {
      const size_t end = std::min(sinks.find(',', begin), sinks.size());
      renders = renders || sinks.substr(begin, end - begin) == "RENDER";
      begin = end + 1;
    }
  }
  if (!ratio)
    return std::nullopt;
  char* end = nullptr;
  errno = 0;
  double read = std::strtod(ratio, &end);
  if (!*ratio || *end || errno == ERANGE)
    read = std::numeric_limits<double>::quiet_NaN();
  return ShowScaledRefused(read, stage, renders);
}

std::optional<NotTaken> CropperMapsNamed(const ProgramLaunch& launch) {
  // The crop first, then the size: in the order the launcher's own resolver names them.
  static constexpr std::pair<const char*, bool> kNames[] = {
      {"no-crop", true},
      {"no_crop", true},
      {"output-width", false},
      {"output_width", false},
      {"output-height", false},
      {"output_height", false}};
  for (const auto& [name, crop] : kNames) {
    for (const char* map : {"properties", "private-properties"}) {
      const std::string path = std::string("pipeline.hmplaycropper.") + map + "." + name;
      const auto found = launch.configuration.ranks.find(path);
      if (found == launch.configuration.ranks.end() || found->second <= 0)
        continue;
      return NotTaken{
          std::string("the cropper's own property map for its ") + (crop ? "crop" : "size") + " (" + path + ")",
          crop ? "write apply_camera.crop_output_image, or pipeline.hmplaycropper.no-crop"
               : "write video_out.output_width and video_out.output_height"};
    }
  }
  return std::nullopt;
}

std::optional<NotTaken> RinkMapSettingsOfAnotherLine(const ProgramLaunch& launch) {
  std::string why;
  try {
    const auto settings = hm::rink_map::ResolveSettings(launch.configuration.values);
    if (settings.ok())
      return std::nullopt;
    why = std::string(settings.status().message());
  } catch (const std::exception& error) {
    why = error.what();
  }
  return NotTaken{
      "the output's rink map by settings that do not resolve (" + why + ")",
      "correct output.rink-map: the application resolves it for this line too"};
}

std::optional<NotTaken> StitchersPreviewSinkAsked(const ProgramLaunch& launch, bool desktop_windows) {
  if (desktop_windows)
    return std::nullopt;
  try {
    const YAML::Node stitcher = launch.configuration.values["pipeline"]["hmstitcher"];
    if (!stitcher.IsMap())
      return std::nullopt;
    // The application's parser reads the key in either spelling, as a number.
    for (const char* key : {"ui-preview", "ui_preview"}) {
      const YAML::Node asked = stitcher[key];
      if (!asked.IsDefined() || !asked.IsScalar())
        continue;
      int number = 0;
      try {
        number = asked.as<int>();
      } catch (const std::exception&) {
        continue;
      }
      if (number != 0)
        return NotTaken{
            std::string("the stitcher's own preview sink (pipeline.hmstitcher.") + key + ")",
            "take the key out of the settings: --stitching-calibration-only with --enable-sinks=RENDER shows the "
            "panorama"};
    }
  } catch (const std::exception&) {
    // Settings that do not read are another question's.
  }
  return std::nullopt;
}

std::optional<std::string> RunnerVariableSaid(const char* value) {
  if (!value || !*value)
    return std::nullopt;
  return "AMD session: HSTREAM_AMD_PROGRAM_RUNNER=" + std::string(value) +
      " is ignored: this program has one Program graph.";
}

namespace {
// A file or a directory by its identity, behind whatever links lead to it.
using Identity = std::pair<dev_t, ino_t>;

// Why a directory could not be walked to its end.
enum class Unread { kNothing, kListing, kEntry, kLoop, kTooMany };

// A directory walked: every regular file below it, by its name below the directory, with its identity
// behind its links; or why the walk stopped, and at which entry.
struct Walked {
  std::map<std::string, Identity> files;
  Unread why = Unread::kNothing;
  std::string at;
};

// Reads one directory into `walked`, its entries in the order of their names, and the directories below
// it. A directory is read once, by its identity: a link that leads to one that was read is a loop, or a
// second name for it, and ends the walk. False where the walk ended.
bool ReadInto(
    const std::filesystem::path& directory,
    const std::string& below,
    std::set<Identity>& read,
    Walked& walked,
    RootAsked& cost) {
  const auto stopped = [&](Unread why, const std::string& at) {
    walked.why = why;
    walked.at = at;
    return false;
  };
  struct stat is{};
  if (::stat(directory.c_str(), &is) != 0 || !S_ISDIR(is.st_mode))
    return stopped(below.empty() ? Unread::kListing : Unread::kEntry, below);
  if (!read.emplace(is.st_dev, is.st_ino).second)
    return stopped(Unread::kLoop, below);
  std::vector<std::string> names;
  std::error_code failed;
  for (std::filesystem::directory_iterator entry(directory, failed), end; !failed && entry != end;
       entry.increment(failed))
    names.push_back(entry->path().filename().string());
  if (failed)
    return stopped(below.empty() ? Unread::kListing : Unread::kEntry, below);
  ++cost.directories;
  std::sort(names.begin(), names.end());
  for (const std::string& name : names) {
    const std::string entry = below.empty() ? name : below + "/" + name;
    if (++cost.entries > kMostRootEntries)
      return stopped(Unread::kTooMany, entry);
    struct stat found{};
    if (::stat((directory / name).c_str(), &found) != 0)
      return stopped(Unread::kEntry, entry);
    if (S_ISDIR(found.st_mode)) {
      if (!ReadInto(directory / name, entry, read, walked, cost))
        return false;
    } else if (S_ISREG(found.st_mode)) {
      walked.files.emplace(entry, Identity{found.st_dev, found.st_ino});
    } else {
      return stopped(Unread::kEntry, entry);
    }
  }
  return true;
}

Walked Walk(const std::filesystem::path& directory, RootAsked& cost) {
  Walked walked;
  std::set<Identity> read;
  ReadInto(directory, std::string(), read, walked, cost);
  return walked;
}
} // namespace

RootAsked ConfigurationRootAsked(
    const std::filesystem::path& root,
    const std::filesystem::path& applications,
    bool names_structural_file) {
  RootAsked asked;
  // The program's own directory, by the directory's identity: nothing is opened.
  std::error_code failed;
  if (std::filesystem::equivalent(root, applications, failed) && !failed)
    return asked;
  // What works for a launch by hand and for a desktop, which hands its own root to every runner and takes
  // the variable first where it is started with it.
  const std::string own =
      "start the desktop or the launch with HM_CONFIG_ROOT=" + applications.string() + ", this program's own directory";
  const auto refused = [&](const std::string& what, const std::string& write) {
    asked.refused = NotTaken{"a configuration root " + what + " (HM_CONFIG_ROOT)", write};
    return asked;
  };
  const Walked theirs = Walk(root, asked);
  switch (theirs.why) {
    case Unread::kNothing:
      break;
    case Unread::kListing:
      return refused("that cannot be listed", own);
    case Unread::kEntry:
      return refused("whose " + theirs.at + " cannot be read", own);
    case Unread::kLoop:
      return refused("whose " + theirs.at + " leads to a directory that was read before", own);
    case Unread::kTooMany:
      return refused("of more than " + std::to_string(kMostRootEntries) + " entries", own);
  }
  // 1. Every file under the root is the program's own file of its name.
  for (const auto& [name, identity] : theirs.files) {
    struct stat ours{};
    if (::stat((applications / name).c_str(), &ours) != 0 || !S_ISREG(ours.st_mode))
      return refused("whose " + name + " is no file of this program's own configs", own);
    if (Identity{ours.st_dev, ours.st_ino} != identity)
      return refused("whose " + name + " is another file than this program's own", own);
  }
  // 2. The two files both readers read under the root.
  for (const char* needed : {"baseline.yaml", "ds_hockey_app_config.yaml"})
    if (theirs.files.count(needed) == 0)
      return refused(std::string("without ") + needed, own);
  // 3. A line that names no structural file: the application looks in its own directory first, so the root
  //    lacks none of that directory's files.
  if (!names_structural_file) {
    const Walked ours = Walk(applications, asked);
    if (ours.why != Unread::kNothing)
      return refused("beside this program's own configs, which cannot be listed", own);
    for (const auto& [name, identity] : ours.files)
      if (theirs.files.count(name) == 0)
        return refused(
            "without this program's " + name + ", on a line that names no structural file",
            "name the root's ds_hockey_app_config.yaml with --cfg-file, or " + own);
  }
  return asked;
}

std::optional<NotTaken> StructuralFileNameIsNoYaml(const std::vector<std::string>& named) {
  // The application's own test of a structural file's name (PipelineApp.cpp): by its end, as it is given.
  const auto ends = [](const std::string& name, std::string_view end) {
    return name.size() >= end.size() && name.compare(name.size() - end.size(), end.size(), end) == 0;
  };
  for (const std::string& name : named)
    if (!ends(name, ".yaml") && !ends(name, ".yml"))
      return NotTaken{
          "a structural file under a name the application does not read as YAML (--cfg-file " + name + ")",
          "name the bundled ds_hockey_app_config.yaml by its own name, or leave the option out"};
  return std::nullopt;
}

std::optional<NotTaken> PlaybackTimesRefused(
    const ProgramLaunch& launch,
    const hm::program::AmdPipelineOptions& line,
    bool launchers_main) {
  // The launcher's main, before it claims the game (AmdPipelineApp.cpp): its output's settings.
  if (launchers_main) {
    const auto output = hm::program::ResolveProgramOutputConfig(launch.configuration);
    if (!output.ok())
      return NotTaken{
          "settings the AMD launcher ends a launch for (" + std::string(output.status().message()) + ")",
          "correct the setting that sentence names"};
  }
  // The application's own reading of the two settings of `playback`, for every launch (PipelineApp.cpp):
  // the start as a number of seconds that fits its clock, and the pace as a truth value, which is not the
  // launcher's reading: yaml-cpp's takes `true` and `false` and their kin, and no `1` or `0`.
  uint64_t start_nearest = 0;
  try {
    const YAML::Node playback = launch.configuration.values["playback"];
    const double seconds = playback["start_seconds"].as<double>();
    if (!std::isfinite(seconds) || seconds < 0 ||
        static_cast<long double>(seconds) * 1'000'000'000 > std::numeric_limits<int64_t>::max())
      return NotTaken{
          "a start the application does not read (playback.start_seconds: playback.start_seconds must fit "
          "nonnegative nanoseconds)",
          "write playback.start_seconds as a number of seconds that is not below nought"};
    start_nearest = hm::seconds_to_nearest_nanoseconds(seconds);
    try {
      (void)playback["realtime"].as<bool>();
    } catch (const YAML::Exception& error) {
      return NotTaken{
          std::string("a pace the application does not read (playback.realtime: Invalid playback settings: ") +
              error.what() + ")",
          "write playback.realtime as true or false"};
    }
  } catch (const YAML::Exception& error) {
    return NotTaken{
        std::string("a start the application does not read (playback.start_seconds: Invalid playback settings: ") +
            error.what() + ")",
        "write playback.start_seconds as a number of seconds that is not below nought"};
  }
  // A clip: its end behind the launch's start, and its time limit no shorter than the clip, of the times
  // read to the nearest nanosecond. The launcher's main and its benchmark ask it before they claim
  // anything, and the application once it holds the game.
  if (line.clip_end && line.clip_end_nearest) {
    if (line.start && line.start_nearest)
      start_nearest = *line.start_nearest;
    const auto clip = hm::ClipEndWatchdogSeconds(start_nearest, *line.clip_end_nearest, line.limit_nearest.value_or(0));
    if (!clip.ok())
      return NotTaken{
          "a clip both programs end a launch for (" + std::string(clip.status().message()) + ")",
          "write a --clip-end-time behind the launch's start, and a --time-limit that covers the clip or none"};
  }
  return std::nullopt;
}

std::optional<NotTaken> ConverterByAnOption(const ProgramLaunch& launch) {
  // The configurator's own test of an option's key, as the line writes it (configurator.cpp,
  // is_video_converter_config_option): the two keys, with a dash or an underscore.
  for (const auto& [written, setting] : launch.option_settings) {
    std::string normalized = written;
    std::replace(normalized.begin(), normalized.end(), '-', '_');
    if (normalized == "runtime.video_converter" || normalized == "pipeline.application.video_converter")
      return NotTaken{
          "the video converter by an option of the line (--options=" + written +
              ": Video converter selection must be set in YAML config files)",
          "leave it out: this program has one converter, for both of the names a settings file can hold"};
  }
  return std::nullopt;
}

std::optional<NotTaken> ConfigurationNotCompleted(const ProgramLaunch& launch) {
  const char* const kKey = "pipeline.application.complete-configuration";
  const std::string as_bundled = "leave the key as the bundled structural file has it, 1";
  try {
    // As the application reads it: a number, and nought where the key is not there.
    if (hm::get_node_value(launch.configuration.values, kKey, false))
      return std::nullopt;
  } catch (const std::exception& error) {
    return NotTaken{
        std::string("a completion's switch that is no number (") + kKey +
            ": Invalid complete-configuration setting: " + error.what() + ")",
        as_bundled};
  }
  return NotTaken{
      std::string("a launch whose configuration is not completed (") + kKey + " is nought or not there)",
      as_bundled + ": without it the application reads no game, neither its cameras nor its calibration"};
}

std::optional<NotTaken> MemoryProfileIsNone(const ProgramLaunch& launch) {
  // The configurator's choice among the key's two spellings and three places (configurator.cpp,
  // apply_gpu_memory_profile): the baseline's, then the account's, then the line's, each replacing what
  // stood for its spelling; a layer whose `runtime` is no map leaves neither. The game's layer is not read.
  struct Alias {
    int rank = -1;
    YAML::Node value;
  } dashed, underscored;
  const char* const kDashed = "runtime.gpu-memory-profile";
  const char* const kUnderscored = "runtime.gpu_memory_profile";
  const auto layer_of = [&](size_t index, int rank) {
    if (index >= launch.configuration.layers.size())
      return;
    const YAML::Node& layer = launch.configuration.layers[index];
    const auto runtime = hm::get_node(layer, "runtime");
    if (runtime && !runtime->IsMap()) {
      dashed = {};
      underscored = {};
      return;
    }
    if (const auto value = hm::get_node(layer, kDashed))
      dashed = {rank, YAML::Clone(*value)};
    if (const auto value = hm::get_node(layer, kUnderscored))
      underscored = {rank, YAML::Clone(*value)};
  };
  layer_of(0, 0);
  layer_of(1, 1);
  const auto of_the_line = [&](const char* path, Alias* candidate) {
    const auto rank = launch.configuration.ranks.find(path);
    if (rank == launch.configuration.ranks.end() || rank->second < 3)
      return;
    const auto value = hm::get_node(launch.configuration.values, path);
    *candidate = {3, value ? YAML::Clone(*value) : YAML::Node()};
  };
  of_the_line(kDashed, &dashed);
  of_the_line(kUnderscored, &underscored);
  const auto text = [](const Alias& candidate) -> std::optional<std::string> {
    if (candidate.rank < 0 || !candidate.value.IsScalar())
      return std::nullopt;
    try {
      return candidate.value.as<std::string>();
    } catch (const YAML::Exception&) {
      return std::nullopt;
    }
  };
  const Alias& preferred = dashed.rank >= underscored.rank ? dashed : underscored;
  const Alias& fallback = dashed.rank >= underscored.rank ? underscored : dashed;
  std::optional<std::string> configured = text(preferred);
  if (!configured)
    configured = text(fallback);
  std::string profile = configured.value_or("auto");
  std::transform(profile.begin(), profile.end(), profile.begin(), [](unsigned char character) {
    return static_cast<char>(std::tolower(character));
  });
  std::replace(profile.begin(), profile.end(), '_', '-');
  if (profile == "low-memory")
    profile = "low";
  if (profile == "full" || profile == "normal")
    profile = "standard";
  if (profile == "auto" || profile == "low" || profile == "standard")
    return std::nullopt;
  return NotTaken{
      "a memory profile that is none (runtime.gpu_memory_profile must be auto, low, or standard (got '" + profile +
          "'))",
      "write auto, low or standard"};
}

std::optional<NotTaken> TilesWithAnotherBatch(const ProgramLaunch& launch) {
  const char* const kBatch = "pipeline.primary-gie.batch-size";
  const std::string unread = "tiled-inference settings that do not read (pipeline.primary-gie.tiled-inference: ";
  const std::string correct = "correct the setting that sentence names";
  YAML::Node detector;
  bool tiles = false;
  try {
    detector.reset(launch.configuration.values["pipeline"]["primary-gie"]);
    const auto tiling = hm::detection::ReadTileInferenceSettings(detector["tiled-inference"]);
    if (!tiling.ok())
      return NotTaken{unread + std::string(tiling.status().message()) + ")", correct};
    tiles = tiling->has_value();
  } catch (const std::exception& error) {
    return NotTaken{unread + error.what() + ")", correct};
  }
  if (!tiles)
    return std::nullopt;
  // A batch size that a layer above the baseline names: the account's, the game's or the line's.
  const auto rank = launch.configuration.ranks.find(kBatch);
  if (rank == launch.configuration.ranks.end() || rank->second < 1)
    return std::nullopt;
  const std::string two = "write 2, or leave the batch size out: two tiles choose it";
  try {
    const YAML::Node batch = detector["batch-size"];
    if (batch.as<int>() != 2)
      return NotTaken{
          std::string("two tiles with a batch size that is not two (") + kBatch + "=" + batch.Scalar() +
              ": Two-tile inference requires primary-gie.batch-size=2)",
          two};
  } catch (const std::exception& error) {
    return NotTaken{
        std::string("two tiles with a batch size that is no number (") + kBatch + ": " + error.what() + ")", two};
  }
  return std::nullopt;
}

std::optional<NotTaken> TiledDisplaySwitchedOn(const ProgramLaunch& launch, bool programs_line) {
  if (!programs_line)
    return std::nullopt;
  const char* const kKey = "pipeline.tiled-display.enable";
  const std::string as_bundled = "leave it at 0, as the bundled structural file has it";
  try {
    const YAML::Node display = launch.configuration.values["pipeline"]["tiled-display"];
    if (!display.IsDefined() || !display.IsMap() || !display["enable"].IsDefined())
      return std::nullopt;
    // As the sample's parser reads the switch: a number.
    const int enabled = display["enable"].as<int>();
    if (enabled == 0)
      return std::nullopt;
    return NotTaken{
        std::string("the sample application's tiled display (") + kKey + "=" + std::to_string(enabled) + ")",
        as_bundled + ": this program plays one Program picture and has no tiler"};
  } catch (const std::exception& error) {
    return NotTaken{
        std::string("the tiled display's switch that is no number (") + kKey + ": " + error.what() + ")", as_bundled};
  }
}

} // namespace hm::application::amd::forms
