// The forms of a launch's line that the one application for AMD does not take (LaunchForms.h): one table
// of the words that are named, the kinds the two option tables do not read alike, the two sets of sinks,
// the scaled window, and three questions of the launch's settings.
// docs/gpu-backend-one-application-plan.md, unit 31h.
#include "src/apps/hstream-cli/amd_sides/LaunchForms.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>

#include "hstream/src/gst-plugins/gst-rink-map/RinkMapOverlay.h"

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
  return "The AMD application does not take " + form.what + ": " + form.write + " (" + function + ")";
}

std::optional<NotTaken> LineFormRefused(int argc, char* argv[], const OptionKinds& takes) {
  if (argc < 2)
    return NotTaken{"a launch of no words", "write -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=SINKS"};
  // A line of questions alone is the application's to answer.
  if (std::all_of(argv + 1, argv + argc, [](const char* word) { return IsAQuestion(word); }))
    return std::nullopt;
  int named[3] = {0, 0, 0};
  bool benchmark = false, clip_end = false, limit = false;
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
        benchmark = benchmark || name == "benchmark-detection";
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
  if (benchmark && clip_end && !limit)
    return NotTaken{"a benchmark's duration by a clip's end (--clip-end-time)", "write --time-limit=SECONDS"};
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

NotTaken AnotherRootsStructuralFile() {
  return {
      "a configuration root whose ds_hockey_app_config.yaml is not this program's own (HM_CONFIG_ROOT)",
      "unset HM_CONFIG_ROOT, or name the root this program is installed with"};
}

} // namespace hm::application::amd::forms
