// The forms of a launch's line that the one application for AMD does not take (LaunchForms.h): a row for
// every sentence, with the word as the line spells it and what to write instead; the order in which a
// line's words are asked; the words that are not named because a unit opens them; a line's sets of sinks,
// every one; the scaled window; and the three questions of a launch's settings, on documents of the test's
// own. Words alone: no launch, no game and no device.
// docs/gpu-backend-one-application-plan.md, unit 31h.
#include <cmath>
#include <iostream>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/LaunchForms.h"
#include "yaml-cpp/yaml.h"

namespace {
using hm::application::amd::ProgramLaunch;
using hm::application::amd::forms::CropperMapsNamed;
using hm::application::amd::forms::LineFormRefused;
using hm::application::amd::forms::NotTaken;
using hm::application::amd::forms::NotTakenText;
using hm::application::amd::forms::RinkMapSettingsOfAnotherLine;
using hm::application::amd::forms::RunnerVariableSaid;
using hm::application::amd::forms::ShowScaledLineRefused;
using hm::application::amd::forms::ShowScaledRefused;
using hm::application::amd::forms::SinkSetRefused;
using hm::application::amd::forms::StitchersPreviewSinkAsked;
using hm::application::amd::forms::Takes;

int failures = 0;
int checks = 0;
// Every sentence the test was given, for the words no sentence may hold.
std::vector<std::string> sentences;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
  }
}

std::string Said(const std::optional<NotTaken>& form) {
  if (!form)
    return "(nothing)";
  sentences.push_back(form->what + ": " + form->write);
  return form->what + ": " + form->write;
}

// How the start-up's two tables take a long option, as they stand before this unit: the words of a line
// that plays, calibrates, shows a preview, draws its progress, replays a recording or measures.
Takes Tables(std::string_view name) {
  for (const char* flag :
       {"stitching-calibration-only",
        "benchmark-stitching-only",
        "render-realtime",
        "progress-ui",
        "progress-ui-graph",
        "progress-ui-no-graph",
        "progress-ui-no-capture",
        "stitching-calibration-with-ice-mask",
        "force-reconfigure",
        "require-telemetry-replay",
        "benchmark-detection"})
    if (name == flag)
      return Takes::kBare;
  for (const char* number :
       {"render-window-id",
        "progress-bar-lines",
        "progress-ui-lines",
        "progress-ui-refresh-ms",
        "progress-ui-start-threshold"})
    if (name == number)
      return Takes::kNumber;
  for (const char* value :
       {"game-id",
        "enable-sources",
        "enable-sinks",
        "start-time",
        "time-limit",
        "clip-end-time",
        "options",
        "settings-overlay",
        "output-label",
        "label",
        "ui-preview-windows",
        "ui-preview-active",
        "stitch-frame-time",
        "clean-expected-invalidation-id",
        "cfg-file"})
    if (name == value)
      return Takes::kValue;
  return Takes::kNoWord;
}

// What a line's words are refused with: the program's own name stands before them.
std::optional<NotTaken> Refused(std::vector<std::string> words, bool tables = true) {
  words.insert(words.begin(), "hstream-cli-one");
  std::vector<char*> pointers;
  for (std::string& word : words)
    pointers.push_back(word.data());
  pointers.push_back(nullptr);
  return LineFormRefused(
      static_cast<int>(words.size()),
      pointers.data(),
      tables ? hm::application::amd::forms::OptionKinds(Tables) : nullptr);
}

// A line that plays Program of a game into the sink that discards, and more.
std::vector<std::string> Line(const std::vector<std::string>& more = {}) {
  std::vector<std::string> words{"-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"};
  words.insert(words.end(), more.begin(), more.end());
  return words;
}

void Named(const std::vector<std::string>& more, const std::string& words, const std::string& why) {
  const std::string said = Said(Refused(Line(more)));
  Expect(said == words, why + ": " + said);
}

void NotNamed(const std::vector<std::string>& words, const std::string& why) {
  const std::string said = Said(Refused(words));
  Expect(said == "(nothing)", why + ": " + said);
}

void TestTheWords() {
  Expect(
      NotTakenText("hm::application::StartUp", {"the letter (-o)", "write --options=KEY=VALUE"}) ==
          "The AMD application does not take the letter (-o): write --options=KEY=VALUE (hm::application::StartUp)",
      "the words of a form that is not taken");
}

// The long options that are named: each by its own name, bare, with a value behind `=` and with one as the
// next word, wherever it stands among a line's other words.
void TestTheOptionsThatAreNamed() {
  struct Row {
    const char* option;
    const char* value;
    const char* words;
  };
  const std::string int8 =
      "the sampler of INT8 calibration images (--int8-sample-NAME): leave it out: the AMD detector runs FP16 or FP32 "
      "and has no INT8 engine to calibrate";
  const auto sampler = [&](const char* name) {
    std::string words = int8;
    words.replace(words.find("NAME"), 4, name);
    return words;
  };
  const std::string output = sampler("output"), count = sampler("count"), width = sampler("width"),
                    height = sampler("height");
  for (
      const Row& row : {
          Row{"--benchmark-stitching",
              nullptr,
              "the AMD launcher's own stitching benchmark (--benchmark-stitching): write --benchmark-stitching-only, "
              "which measures this program's graph"},
          Row{"--show-stitching",
              "0.5",
              "the stitcher's own window (--show-stitching): write --stitching-calibration-only with "
              "--enable-sinks=RENDER, which shows the panorama"},
          Row{"--show-playtracker",
              "0.5",
              "the play tracker's own window (--show-playtracker): leave it out: a preview's Play layer draws the play "
              "tracker"},
          Row{"--headless-render-video",
              nullptr,
              "a render sink that shows no picture (--headless-render-video): write --enable-sinks=FAKE, which plays "
              "into no window"},
          Row{"--ui-preview-realtime",
              nullptr,
              "the old name of a preview's pace (--ui-preview-realtime): write --render-realtime"},
          Row{"--int8-sample-output", "samples", output.c_str()},
          Row{"--int8-sample-count", "64", count.c_str()},
          Row{"--int8-sample-width", "640", width.c_str()},
          Row{"--int8-sample-height", "384", height.c_str()},
          Row{"--web-preview-run-id",
              "5f0b7b9e-3c1a-4d53-9e3b-0d8f3a1b2c4d",
              "a browser's preview session (--web-preview-run-id): leave it out: a preview of this program is "
              "--enable-sinks=RENDER"},
          Row{"--source-render-window-ids",
              "1,2",
              "the cameras' own render windows (--source-render-window-ids): write each camera as a channel of "
              "--ui-preview-windows, source0:WINDOW"},
          Row{"--tiledtext",
              nullptr,
              "the tiled display's labels (--tiledtext): leave it out: this program's graph has no tiled display"},
          Row{"--dump-pipeline-dot", nullptr, "a dot file of the pipeline (--dump-pipeline-dot): leave it out"},
          Row{"--gpu-id",
              "0",
              "the NVIDIA application's option for the device (--gpu-id): write --options=runtime.amd.gpu_id=N"},
          Row{"--input-uri",
              "file:///a.mp4",
              "one stream by its address (--input-uri): write -g GAME --enable-sources=URI-MULTIPLE, which plays a "
              "game's two cameras"},
      }) {
    const std::string option = row.option;
    if (row.value) {
      Named({option + "=" + row.value}, row.words, option + " with its value behind it");
      Named({option, row.value}, row.words, option + " with its value as the next word");
      Named({"--label", "x", option + "=" + row.value, "--render-realtime"}, row.words, option + " among other words");
    } else {
      Named({option}, row.words, option);
      Named({"--label", "x", option, "--render-realtime"}, row.words, option + " among other words");
    }
    // Without the start-up's tables the list still knows its own words.
    std::vector<std::string> alone{option};
    if (row.value)
      alone.push_back(row.value);
    const std::string said = Said(Refused(alone, /*tables=*/false));
    Expect(said == row.words, option + " on a line whose other words nobody knows: " + said);
  }
}

void TestTheLetters() {
  struct Row {
    const char* letter;
    const char* words;
  };
  for (const Row& row : {
           Row{"-o", "the AMD launcher's letter for a launch's options (-o): write --options=KEY=VALUE"},
           Row{"-p", "the NVIDIA application's letter for a launch's options (-p): write --options=KEY=VALUE"},
           Row{"-e",
               "the NVIDIA application's letter for a launch's sources (-e): write --enable-sources=URI-MULTIPLE"},
           Row{"-k", "the NVIDIA application's letter for a launch's sinks (-k): write --enable-sinks=SINKS"},
           Row{"-x", "the NVIDIA application's letter for the device (-x): write --options=runtime.amd.gpu_id=N"},
           Row{"-d", "the NVIDIA application's letter for a dot file of the pipeline (-d): leave it out"},
           Row{"-i",
               "the NVIDIA application's letter for one stream by its address (-i): write -g GAME "
               "--enable-sources=URI-MULTIPLE, which plays a game's two cameras"},
       }) {
    Named({row.letter, "a=b"}, row.words, std::string(row.letter) + " before a word");
    Named({row.letter}, row.words, std::string(row.letter) + " as the line's last word");
  }
  // The letters a line may hold as words of their own are not named: four before their value, the forced
  // calibration's bare, and the time limit's with its value behind `=`.
  NotNamed({"-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "-s", "60", "-t", "5"}, "-g, -s, -t");
  NotNamed(Line({"-c", "ds_hockey_app_config.yaml"}), "-c");
  NotNamed(Line({"-t=5"}), "-t=5");
  NotNamed(Line({"-f"}), "the forced calibration's letter");
  NotNamed(Line({"-f", "-t=5", "--label=x"}), "the forced calibration's letter among other words");
  // A letter neither table has is refused by both alike, and is not named; nor is the word behind it.
  NotNamed(Line({"-z"}), "a letter neither table has");
  NotNamed(Line({"-z", "stray"}), "a letter neither table has, and the word behind it");
  // Letters in a group, and a letter with its value attached.
  const std::string group =
      "letters in a group, or a letter with its value attached (WORD): write each option as a "
      "word of its own, and its value as --name=value";
  for (const char* word : {"-gs", "-ggame", "-t5", "-fg", "-f1", "-g=game", "-s=60", "-ft=5", "-of"}) {
    std::string words = group;
    words.replace(words.find("WORD"), 4, word);
    const std::string said = Said(Refused({word, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"}));
    Expect(said == words, std::string(word) + ": " + said);
  }
}

void TestTheQuestions() {
  for (const char* question :
       {"--help",
        "-h",
        "-?",
        "--help-all",
        "--help-gst",
        "--version",
        "-v",
        "--version-all",
        "--benchmark-backend",
        "--program-batch-capabilities"}) {
    const std::string words = std::string("a question among a launch's words (") + question + "): ask it alone";
    Named({question}, words, std::string(question) + " behind a line's words");
    const std::string first = Said(Refused({question, "-g", "game"}));
    Expect(first == words, std::string(question) + " before a line's words: " + first);
    // Alone, and among questions alone, it is the application's to answer.
    NotNamed({question}, std::string(question) + " alone");
    NotNamed({question, "--version"}, std::string(question) + " beside another question");
  }
  Named({"--version=1"}, "a question among a launch's words (--version=1): ask it alone", "a question given a value");
  // A question's word in a value's place is the value.
  Named(
      {"--label", "-v"},
      "a value that begins with a dash as a word of its own (--label -v): write --label=-v",
      "a question's word where a label's value stands");
  NotNamed(Line({"--label=--version"}), "a question's word as a label's value behind `=`");
}

void TestWhatTheTablesDoNotReadAlike() {
  Named(
      {"--"},
      "the word that ends a line's options (--): leave it out: every word of a launch's line is an option or an "
      "option's value",
      "the word that ends the options");
  Named(
      {"--", "--benchmark-stitching"},
      "the word that ends a line's options (--): leave it out: every word of a launch's line is an option or an "
      "option's value",
      "the word that ends the options, before a named word");
  for (const char* word : {"stray", "-", "game2", "a=b"}) {
    Named(
        {word},
        std::string("a word that is neither an option nor an option's value (") + word + "): write it as --name=value",
        std::string("a word of its own: ") + word);
  }
  {
    const std::string said = Said(Refused({"stray", "-g", "game"}));
    Expect(
        said == "a word that is neither an option nor an option's value (stray): write it as --name=value",
        "a word of its own as the line's first: " + said);
  }
  // A value that begins with a dash, as a word of its own: by the long name, and by a letter's.
  Named(
      {"--label", "--force-reconfigure"},
      "a value that begins with a dash as a word of its own (--label --force-reconfigure): write "
      "--label=--force-reconfigure",
      "an option's word in a value's place");
  Named(
      {"--start-time", "-5"},
      "a value that begins with a dash as a word of its own (--start-time -5): write --start-time=-5",
      "a time below nought as a word of its own");
  Named(
      {"-s", "-5"},
      "a value that begins with a dash as a word of its own (-s -5): write --start-time=-5",
      "the same behind the letter");
  {
    const std::string said = Said(Refused({"-g", "-game", "--enable-sinks=FAKE"}));
    Expect(
        said == "a value that begins with a dash as a word of its own (-g -game): write --game-id=-game",
        "a game whose name begins with a dash: " + said);
  }
  NotNamed(Line({"--start-time=-5"}), "a value that begins with a dash behind `=`");
  NotNamed(Line({"--label=--"}), "the options' end as a value behind `=`");
  // A flag that is given a value.
  for (const char* flag :
       {"force-reconfigure",
        "stitching-calibration-only",
        "render-realtime",
        "progress-ui",
        "benchmark-detection",
        "require-telemetry-replay"}) {
    Named(
        {std::string("--") + flag + "=1"},
        std::string("a flag that is given a value (--") + flag + "=1): write --" + flag,
        std::string("--") + flag + " given a value");
    // Bare, with a time limit beside it: a benchmark's flag without one is named for that, below.
    NotNamed(Line({std::string("--") + flag, "-t=5"}), std::string("--") + flag + " bare");
  }
  // A number: decimal digits with no nought before them, short enough for an `int`.
  for (const char* number : {"010", "0x10", "+5", " 5", "5 ", "1e3", "", "1234567890", "five", "5.0"}) {
    const std::string words = std::string("a number the two option tables do not read alike (--render-window-id=") +
        number + "): write it in decimal digits with no nought before them";
    Named({std::string("--render-window-id=") + number}, words, std::string("a window's number behind `=`: ") + number);
    if (*number && *number != '-')
      Named({"--render-window-id", number}, words, std::string("a window's number as the next word: ") + number);
  }
  for (const char* option :
       {"progress-bar-lines", "progress-ui-lines", "progress-ui-refresh-ms", "progress-ui-start-threshold"}) {
    Named(
        {std::string("--") + option + "=007"},
        std::string("a number the two option tables do not read alike (--") + option +
            "=007): write it in decimal digits with no nought before them",
        std::string("--") + option + " with noughts before its digits");
    NotNamed(Line({std::string("--") + option + "=7"}), std::string("--") + option + " in decimal digits");
    NotNamed(Line({std::string("--") + option, "0"}), std::string("--") + option + " of nought");
  }
  NotNamed(Line({"--render-window-id=41943046"}), "a window's number as the desktop writes it");
  // A value that is no number of the tables is not asked for digits.
  NotNamed(Line({"--label=010", "--start-time=0x10"}), "a label and a time are not numbers of the tables");
  // The game, the sinks, the sources: each once.
  struct Twice {
    std::vector<std::string> more;
    const char* words;
  };
  for (const Twice& row : {
           Twice{{"-g", "other"}, "the game named twice (--game-id): name it once"},
           Twice{{"--game-id=other"}, "the game named twice (--game-id): name it once"},
           Twice{{"--game-id", "other"}, "the game named twice (--game-id): name it once"},
           Twice{{"--enable-sinks=RENDER"}, "the sinks named twice (--enable-sinks): name them once"},
           Twice{{"--enable-sinks", "RENDER"}, "the sinks named twice (--enable-sinks): name them once"},
           Twice{{"--enable-sources=URI-MULTIPLE"}, "the sources named twice (--enable-sources): name them once"},
       })
    Named(row.more, row.words, "named twice: " + row.more.front());
  NotNamed(Line({"--label=a", "--label=b", "--options=a=1", "--options=b=2"}), "another option twice");
  // A line that names its game and its sinks and not its sources.
  {
    const std::string none = "a line that does not name its sources: write --enable-sources=URI-MULTIPLE";
    for (const std::vector<std::string>& words : std::vector<std::vector<std::string>>{
             {"-g", "game", "--enable-sinks=FAKE"},
             {"--game-id=game", "--enable-sinks", "ENCODE_FILE", "--label=x", "-t=5"},
             {"-g", "game", "--enable-sinks=RENDER", "--stitching-calibration-only"},
             // A word the tables do not know leaves the line without its sources all the same.
             {"-g", "game", "--enable-sinks=FAKE", "--show"},
         }) {
      const std::string said = Said(Refused(words));
      Expect(said == none, "a line without its sources (" + words.back() + "): " + said);
    }
    // Without a game or without its sinks the line is refused by both tables alike.
    NotNamed({"-g", "game"}, "a game alone");
    NotNamed({"--enable-sinks=FAKE"}, "sinks alone");
    NotNamed({"--label=x"}, "a label alone");
    // A value's option as the line's last word is refused by both alike: nothing is named for it.
    NotNamed(Line({"--label"}), "a label without its value");
    NotNamed({"--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "-g"}, "the game's letter without its value");
  }
  // A benchmark's duration: a time limit. A clip's end in its place is named for that, and so is a
  // benchmark with neither, the detection benchmark's line and the stitching benchmark's alike.
  {
    const std::string clip = "a benchmark's duration by a clip's end (--clip-end-time): write --time-limit=SECONDS";
    const std::string detection =
        "the detection benchmark without a time limit (--benchmark-detection): write --time-limit=SECONDS";
    const std::string stitching =
        "the stitching benchmark without a time limit (--benchmark-stitching-only): write --time-limit=SECONDS";
    for (const char* flag : {"--benchmark-detection", "--benchmark-stitching-only"}) {
      const std::string of = std::string(" (") + flag + ")";
      Named({flag, "--clip-end-time=00:00:10"}, clip, "a benchmark by a clip's end" + of);
      Named({"--clip-end-time", "00:00:10", flag}, clip, "the same in another order" + of);
      NotNamed(Line({flag, "--clip-end-time=00:00:10", "--time-limit=5"}), "a benchmark with a limit" + of);
      NotNamed(Line({flag, "-t=5"}), "a benchmark by its limit's letter" + of);
      NotNamed(Line({flag, "-t", "5"}), "a benchmark by its limit's letter and a word" + of);
      NotNamed(Line({"--time-limit", "5", flag}), "a limit before the benchmark's flag" + of);
    }
    Named({"--benchmark-detection"}, detection, "the detection benchmark with no duration");
    Named({"--benchmark-stitching-only"}, stitching, "the stitching benchmark with no duration");
    Named({"--start-time=00:00:10", "--benchmark-stitching-only"}, stitching, "with a start and no duration");
    // A benchmark without a duration on a line that does not name its sources either: the duration is
    // asked first, and the line is named for it.
    {
      const std::string said = Said(Refused({"-g", "game", "--enable-sinks=FAKE", "--benchmark-detection"}));
      Expect(said == detection, "a benchmark with no duration and no sources: " + said);
      const std::string limited =
          Said(Refused({"-g", "game", "--enable-sinks=FAKE", "--benchmark-detection", "--time-limit=5"}));
      Expect(
          limited == "a line that does not name its sources: write --enable-sources=URI-MULTIPLE",
          "the same line with its duration is named for its sources: " + limited);
    }
    // The first of the two flags names the line where both stand: both tables turn such a line down.
    Named({"--benchmark-stitching-only", "--benchmark-detection"}, stitching, "both flags, the stitching one first");
    NotNamed(Line({"--clip-end-time=00:00:10"}), "a clip's end on a line that is no benchmark's");
    NotNamed(Line({}), "a line that is no benchmark's and names no limit");
    // The launcher's own benchmark is named for itself, before its duration is looked at.
    Named(
        {"--benchmark-stitching"},
        "the AMD launcher's own stitching benchmark (--benchmark-stitching): write --benchmark-stitching-only, which "
        "measures this program's graph",
        "the launcher's benchmark with no duration");
    // The flag as an option's value names no benchmark.
    NotNamed(Line({"--label=benchmark-stitching-only"}), "the flag's name as a label");
  }
  // No word at all.
  {
    const std::string said = Said(Refused({}));
    Expect(
        said == "a launch of no words: write -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=SINKS",
        "a launch of no words: " + said);
  }
}

// By the first word of the line that is a form of the list: a word the tables do not know is passed over,
// with the word behind it, which may be its value.
void TestTheOrder() {
  const std::string letter = "the AMD launcher's letter for a launch's options (-o): write --options=KEY=VALUE";
  const std::string benchmark =
      "the AMD launcher's own stitching benchmark (--benchmark-stitching): write --benchmark-stitching-only, which "
      "measures this program's graph";
  Named({"-o", "a=b", "--benchmark-stitching"}, letter, "the letter before the benchmark");
  Named({"--benchmark-stitching", "-o", "a=b"}, benchmark, "the benchmark before the letter");
  Named({"--show", "-o", "a=b"}, letter, "a word the tables do not know before the letter");
  Named({"--stitch-rotate-degrees", "1.5", "-o", "a=b"}, letter, "a word the tables do not know and its value");
  Named({"--stitch-rotate-degrees=1.5", "--benchmark-stitching"}, benchmark, "the same with its value behind `=`");
  // The word behind a word the tables do not know is its value, whatever it says.
  NotNamed(Line({"--stitching-player-scan-output", "stray"}), "a word behind an option the tables do not know");
  NotNamed(Line({"--stitching-player-scan-output", "benchmark-stitching"}), "a value that spells a named word's name");
  // A word that begins with a dash is no such value.
  Named(
      {"--show", "--gpu-id", "0"},
      "the NVIDIA application's option for the device (--gpu-id): write --options=runtime.amd.gpu_id=N",
      "a named word behind a flag the tables do not know");
  // A named word in a value's place is the value.
  NotNamed(Line({"--label=--benchmark-stitching"}), "a named word as a value behind `=`");
  NotNamed(Line({"--label", "benchmark-stitching"}), "a named word's name as a value");
  Named(
      {"--label", "--benchmark-stitching"},
      "a value that begins with a dash as a word of its own (--label --benchmark-stitching): write "
      "--label=--benchmark-stitching",
      "a named word where a value stands, as a word of its own");
}

// The words a unit opens, or is about to: none is named, whatever stands beside it, so that such a line
// stays refused in the start-up's own words until its unit, and is opened by that unit alone.
void TestTheWordsThatAreNotNamed() {
  for (const std::vector<std::string>& more : std::vector<std::vector<std::string>>{
           {"--show"},
           {"--show-scaled=0.5"},
           {"--show-scaled", "0.5"},
           {"--show-scaled=0"},
           {"--stitch-rotate-degrees=1.5"},
           {"--stitch-rotate-degrees", "1.5"},
           {"--stitching-player-scan-output=report.yaml"},
           {"--stitching-player-scan-output", "report.yaml"},
           {"--stitching-player-scan-interval-ms=500"},
           {"--stitching-player-scan-frame-count=2"},
           {"--stitching-player-scan-reference=00:01:00"},
           {"--stitching-player-scan-playback-start=00:01:00"},
           {"--stitching-materialize-selected-frames"},
           {"--encode-job"},
           {"--clean"},
           {"--clean-from-control-points"},
           // The scan's line and the materialization's, whole.
           {"--stitching-player-scan-output=report.yaml",
            "--stitching-player-scan-interval-ms=500",
            "--stitching-player-scan-frame-count=2",
            "-t=10",
            "--stitching-player-scan-reference=-00:00:02",
            "--stitching-player-scan-playback-start=00:01:00"},
           {"--stitching-materialize-selected-frames",
            "--clean-expected-invalidation-id=owner",
            "--stitch-frame-time=00:01:00",
            "-t=1"},
           // The desktop's line of the panorama under a window of the launch's own.
           {"--stitching-calibration-only", "-c", "ds_hockey_app_config.yaml", "--show", "--show-scaled=0.5"},
       })
    NotNamed(Line(more), "not named: " + more.front());
  // A line every word of which the tables take is no form of the list.
  NotNamed(Line(), "Program into the sink that discards");
  NotNamed(
      {"--output-label=",
       "-g",
       "game",
       "--enable-sources=URI-MULTIPLE",
       "--enable-sinks=ENCODE_FILE,ENCODE_PROGRAM_4K_FILE",
       "--clean-expected-invalidation-id=8829c680-ca2d-4a48-90ac-4c39669a597e",
       "-c",
       "ds_hockey_app_config.yaml",
       "-t=5"},
      "a desktop's line into archives");
  NotNamed(
      {"-g",
       "game",
       "--enable-sources=URI-MULTIPLE",
       "--enable-sinks=RENDER",
       "--options=pipeline.hmaudio.enable=1",
       "--render-window-id",
       "41943046",
       "--render-realtime",
       "--progress-ui-lines=0"},
      "a line into a window");
  NotNamed(
      {"-g",
       "game",
       "--enable-sources=URI-MULTIPLE",
       "--enable-sinks=RENDER",
       "--ui-preview-windows=program:41943047,stitched:41943048",
       "--ui-preview-active=program"},
      "a desktop's line under its channels");
  // Without the start-up's tables every long option is a word nobody knows: only the list's own are named.
  {
    const std::string said = Said(Refused(Line({"--label", "x", "--force-reconfigure=1"}), /*tables=*/false));
    Expect(said == "(nothing)", "a line read without the start-up's tables: " + said);
  }
}

void TestTheSinks() {
  const std::vector<std::string> all{
      "FAKE", "RENDER", "ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE", "ENCODE_PROGRAM_MOBILE_FILE", "ENCODE_STITCHED_FILE"};
  int refused = 0, taken = 0;
  for (unsigned mask = 1; mask < (1u << all.size()); ++mask) {
    std::set<std::string> sinks;
    for (size_t bit = 0; bit < all.size(); ++bit)
      if (mask & (1u << bit))
        sinks.insert(all[bit]);
    const bool discards = sinks.count("FAKE") != 0, renders = sinks.count("RENDER") != 0;
    const bool archives = sinks.size() > static_cast<size_t>(discards) + static_cast<size_t>(renders);
    const auto said = SinkSetRefused(sinks, /*calibration_only=*/false);
    std::string list;
    for (const std::string& sink : sinks)
      list += (list.empty() ? "" : ",") + sink;
    if (discards && archives) {
      ++refused;
      const std::string words = std::string("the sink that discards beside ") +
          (renders ? "a preview and archives" : "archives") + " (--enable-sinks=" + list +
          "): leave FAKE out: it adds nothing to a launch that writes an archive";
      Expect(Said(said) == words, "the sink that discards beside an archive (" + list + "): " + Said(said));
    } else {
      ++taken;
      Expect(!said, "a set the start-up opens (" + list + "): " + Said(said));
    }
    // The panorama's line: the launcher's parser has closed its sets.
    Expect(!SinkSetRefused(sinks, /*calibration_only=*/true), "the panorama's line (" + list + ")");
  }
  // Of the 63 sets, the sink that discards stands beside an archive in 30: 15 sets of archives, with a preview
  // and without.
  Expect(refused == 30 && taken == 33, "30 sets are named and 33 are not: " + std::to_string(refused));
  Expect(!SinkSetRefused({}, false), "no sink at all is the parser's to refuse");
}

void TestTheScaledWindow() {
  struct Row {
    double ratio;
    bool calibration_only, renders;
    const char* words;
  };
  const char* nought =
      "a window scaled to nought (--show-scaled=0): write --enable-sinks=FAKE, which plays into no "
      "window";
  const char* no_ratio = "a window's scale that is no ratio above nought (--show-scaled): write a ratio above nought";
  const char* another =
      "the panorama's scaled window on a line that is not the panorama's (--show-scaled): leave it "
      "out: Program's preview has the size its settings give; the panorama's line is "
      "--stitching-calibration-only";
  const char* no_sink =
      "the panorama's scaled window without the render sink (--show-scaled): write "
      "--enable-sinks=RENDER beside it";
  for (const Row& row : {
           Row{0.5, true, true, "(nothing)"},
           Row{1, true, true, "(nothing)"},
           Row{2.5, true, true, "(nothing)"},
           Row{0, true, true, nought},
           Row{0, false, true, nought},
           Row{0, true, false, nought},
           Row{-0.0, true, true, nought},
           Row{-1, true, true, no_ratio},
           Row{std::numeric_limits<double>::infinity(), true, true, no_ratio},
           Row{std::numeric_limits<double>::quiet_NaN(), true, true, no_ratio},
           Row{0.5, false, true, another},
           Row{0.5, false, false, another},
           Row{0.5, true, false, no_sink},
       }) {
    const std::string said = Said(ShowScaledRefused(row.ratio, row.calibration_only, row.renders));
    Expect(
        said == row.words,
        "a window scaled by " + std::to_string(row.ratio) + (row.calibration_only ? ", the panorama's line" : "") +
            (row.renders ? ", the render sink" : "") + ": " + said);
  }
  // The same of a line's own words, which the start-up asks before it looks at the launcher's reading: the
  // stage is the stage's flag, the render sink is among the line's sinks, and the ratio is read with the C
  // library, behind its `=` or as the next word.
  struct Spelled {
    std::vector<std::string> words;
    const char* said;
  };
  const std::string stage = "--stitching-calibration-only";
  for (const Spelled& line : {
           Spelled{{"-g", "game", "--enable-sinks=RENDER", stage, "--show-scaled=0.5"}, "(nothing)"},
           Spelled{{"-g", "game", "--enable-sinks", "RENDER", stage, "--show-scaled", "0.5"}, "(nothing)"},
           Spelled{{"--show-scaled=2", stage, "--enable-sinks=FAKE,RENDER"}, "(nothing)"},
           Spelled{{"--show-scaled=1e-1", stage, "--enable-sinks=RENDER"}, "(nothing)"},
           // A line without the option says nothing of it, whatever else it holds.
           Spelled{{"-g", "game", "--enable-sinks=RENDER", stage}, "(nothing)"},
           Spelled{{"-g", "game", "--enable-sinks=FAKE"}, "(nothing)"},
           Spelled{{"--show", "--enable-sinks=RENDER"}, "(nothing)"},
           Spelled{{}, "(nothing)"},
           // The option's word inside another word is not the option.
           Spelled{{"--label=--show-scaled=0", "--enable-sinks=RENDER"}, "(nothing)"},
           Spelled{{"-g", "game", "--enable-sinks=RENDER", stage, "--show-scaled=0"}, nought},
           Spelled{{"-g", "game", "--enable-sinks=RENDER", stage, "--show-scaled=0.0"}, nought},
           Spelled{{"-g", "game", "--enable-sinks=RENDER", stage, "--show-scaled", "0"}, nought},
           Spelled{{"-g", "game", "--enable-sinks=FAKE", "--show-scaled=0"}, nought},
           Spelled{{"-g", "game", "--enable-sinks=RENDER", stage, "--show-scaled=-1"}, no_ratio},
           Spelled{{"-g", "game", "--enable-sinks=RENDER", stage, "--show-scaled", "-0.5"}, no_ratio},
           Spelled{{"-g", "game", "--enable-sinks=RENDER", stage, "--show-scaled=half"}, no_ratio},
           Spelled{{"-g", "game", "--enable-sinks=RENDER", stage, "--show-scaled=0.5x"}, no_ratio},
           Spelled{{"-g", "game", "--enable-sinks=RENDER", stage, "--show-scaled="}, no_ratio},
           Spelled{{"-g", "game", "--enable-sinks=RENDER", stage, "--show-scaled"}, no_ratio},
           Spelled{{"-g", "game", "--enable-sinks=RENDER", stage, "--show-scaled=inf"}, no_ratio},
           Spelled{{"-g", "game", "--enable-sinks=RENDER", stage, "--show-scaled=nan"}, no_ratio},
           Spelled{{"-g", "game", "--enable-sinks=RENDER", stage, "--show-scaled=1e999"}, no_ratio},
           Spelled{{"-g", "game", "--enable-sinks=RENDER", "--show-scaled=0.5"}, another},
           Spelled{{"-g", "game", "--enable-sinks=FAKE", "--show-scaled=0.5"}, another},
           // The benchmark's flag is not the stage's, and a flag that is given a value is no flag.
           Spelled{{"--benchmark-stitching-only", "--enable-sinks=FAKE", "--show-scaled=0.5"}, another},
           Spelled{{"--stitching-calibration-only=1", "--enable-sinks=RENDER", "--show-scaled=0.5"}, another},
           Spelled{{"-g", "game", "--enable-sinks=FAKE", stage, "--show-scaled=0.5"}, no_sink},
           Spelled{{"-g", "game", stage, "--show-scaled=0.5"}, no_sink},
           Spelled{{"-g", "game", "--enable-sinks=RENDERED,FAKE", stage, "--show-scaled=0.5"}, no_sink},
           // Of an option that stands twice the last is read.
           Spelled{{"--enable-sinks=RENDER", "--enable-sinks=FAKE", stage, "--show-scaled=0.5"}, no_sink},
           Spelled{{"--enable-sinks=FAKE", "--enable-sinks=RENDER", stage, "--show-scaled=0.5"}, "(nothing)"},
           Spelled{{"--enable-sinks=RENDER", stage, "--show-scaled=0", "--show-scaled=0.5"}, "(nothing)"},
           Spelled{{"--enable-sinks=RENDER", stage, "--show-scaled=0.5", "--show-scaled=0"}, nought},
       }) {
    std::vector<std::string> words = line.words;
    words.insert(words.begin(), "hstream-cli-one");
    std::vector<char*> pointers;
    for (std::string& word : words)
      pointers.push_back(word.data());
    pointers.push_back(nullptr);
    const std::string said = Said(ShowScaledLineRefused(static_cast<int>(words.size()), pointers.data()));
    std::string spelled;
    for (const std::string& word : line.words)
      spelled += (spelled.empty() ? "" : " ") + word;
    Expect(said == line.said, "the scaled window of the line \"" + spelled + "\": " + said);
  }
}

ProgramLaunch Launch(const std::string& document) {
  ProgramLaunch launch;
  launch.game = "game";
  launch.configuration.values = YAML::Load(document);
  return launch;
}

void TestTheCroppersMaps() {
  struct Row {
    const char* path;
    bool crop;
  };
  const std::string crop = "write apply_camera.crop_output_image, or pipeline.hmplaycropper.no-crop";
  const std::string size = "write video_out.output_width and video_out.output_height";
  for (const Row& row : {
           Row{"pipeline.hmplaycropper.properties.no-crop", true},
           Row{"pipeline.hmplaycropper.properties.no_crop", true},
           Row{"pipeline.hmplaycropper.private-properties.no-crop", true},
           Row{"pipeline.hmplaycropper.private-properties.no_crop", true},
           Row{"pipeline.hmplaycropper.properties.output-width", false},
           Row{"pipeline.hmplaycropper.properties.output_width", false},
           Row{"pipeline.hmplaycropper.private-properties.output-width", false},
           Row{"pipeline.hmplaycropper.private-properties.output_width", false},
           Row{"pipeline.hmplaycropper.properties.output-height", false},
           Row{"pipeline.hmplaycropper.properties.output_height", false},
           Row{"pipeline.hmplaycropper.private-properties.output-height", false},
           Row{"pipeline.hmplaycropper.private-properties.output_height", false},
       }) {
    const std::string words = std::string("the cropper's own property map for its ") + (row.crop ? "crop" : "size") +
        " (" + row.path + "): " + (row.crop ? crop : size);
    // Whichever layer above the baseline names it: the account's, the game's, the line's.
    for (int rank : {1, 2, 3}) {
      ProgramLaunch launch = Launch("{}");
      launch.configuration.ranks[row.path] = rank;
      const std::string said = Said(CropperMapsNamed(launch));
      Expect(said == words, std::string(row.path) + " at rank " + std::to_string(rank) + ": " + said);
    }
    ProgramLaunch baseline = Launch("{}");
    baseline.configuration.ranks[row.path] = 0;
    Expect(!CropperMapsNamed(baseline), std::string(row.path) + " of the baseline alone is not named");
  }
  // The crop's own setting, the section's own key and the size's settings keep playing; so does any other
  // name of the two maps.
  for (const char* path :
       {"apply_camera.crop_output_image",
        "pipeline.hmplaycropper.no-crop",
        "pipeline.hmplaycropper.output-width",
        "pipeline.hmplaycropper.output-height",
        "video_out.output_width",
        "video_out.output_height",
        "runtime.amd.output.width",
        "pipeline.hmplaycropper.properties.show-scoreboard",
        "pipeline.hmplaycropper.private-properties.show-scoreboard",
        "pipeline.hmplaycropper.private_properties.no-crop",
        "pipeline.hmstitcher.properties.output-width",
        "pipeline.hmplaycropper.properties.no-crop.more"}) {
    ProgramLaunch launch = Launch("{}");
    launch.configuration.ranks[path] = 3;
    Expect(!CropperMapsNamed(launch), std::string(path) + " is not one of the cropper's maps for its crop or size");
  }
  // The crop is named before the size.
  {
    ProgramLaunch launch = Launch("{}");
    launch.configuration.ranks["pipeline.hmplaycropper.private-properties.output-height"] = 3;
    launch.configuration.ranks["pipeline.hmplaycropper.properties.no_crop"] = 1;
    const std::string said = Said(CropperMapsNamed(launch));
    Expect(
        said == "the cropper's own property map for its crop (pipeline.hmplaycropper.properties.no_crop): " + crop,
        "the crop before the size: " + said);
  }
  Expect(!CropperMapsNamed(Launch("{}")), "a launch that names nothing");
}

void TestTheRinkMapsSettings() {
  const std::string write = ": correct output.rink-map: the application resolves it for this line too";
  Expect(
      !RinkMapSettingsOfAnotherLine(
          Launch("output: {rink-map: {enable: false, size: compact, position: upper-right, pool-frames: 8}}")),
      "the baseline's settings resolve");
  Expect(
      !RinkMapSettingsOfAnotherLine(
          Launch("output: {rink-map: {enable: true, size: large, position: lower-left, pool-frames: 32}}")),
      "the map on, with settings that resolve");
  struct Row {
    const char* document;
    const char* why;
  };
  const char* invalid = "Invalid output.rink-map size, position or pool-frames (2..32)";
  for (const Row& row : {
           Row{"output: {rink-map: {enable: false, size: huge, position: upper-right, pool-frames: 8}}", invalid},
           Row{"output: {rink-map: {enable: false, size: compact, position: centre, pool-frames: 8}}", invalid},
           Row{"output: {rink-map: {enable: false, size: compact, position: upper-right, pool-frames: 1}}", invalid},
           Row{"output: {rink-map: {enable: true, size: compact, position: upper-right, pool-frames: 33}}", invalid},
       }) {
    const std::string said = Said(RinkMapSettingsOfAnotherLine(Launch(row.document)));
    Expect(
        said == std::string("the output's rink map by settings that do not resolve (") + row.why + ")" + write,
        std::string(row.document) + ": " + said);
  }
  // Settings that are not there, or do not read: in the resolver's words, whatever they are.
  for (const char* document :
       {"{}",
        "output: {}",
        "output: {rink-map: {enable: maybe, size: compact, position: upper-right, pool-frames: 8}}",
        "output: {rink-map: {enable: false, size: compact, position: upper-right, pool-frames: few}}",
        "output: {rink-map: [1, 2]}"}) {
    const std::string said = Said(RinkMapSettingsOfAnotherLine(Launch(document)));
    Expect(
        said.rfind(
            "the output's rink map by settings that do not resolve (Missing or invalid output.rink-map settings: ",
            0) == 0 &&
            said.size() > write.size() && said.compare(said.size() - write.size(), write.size(), write) == 0,
        std::string(document) + ": " + said);
  }
}

void TestTheStitchersPreviewSink() {
  const std::string write =
      ": take the key out of the settings: --stitching-calibration-only with --enable-sinks=RENDER shows the panorama";
  struct Row {
    const char* document;
    const char* key;
  };
  for (const Row& row : {
           Row{"pipeline: {hmstitcher: {ui-preview: 1}}", "ui-preview"},
           Row{"pipeline: {hmstitcher: {ui_preview: 1}}", "ui_preview"},
           Row{"pipeline: {hmstitcher: {ui-preview: 2}}", "ui-preview"},
           Row{"pipeline: {hmstitcher: {ui-preview: -1}}", "ui-preview"},
           Row{"pipeline: {hmstitcher: {ui-preview: '1'}}", "ui-preview"},
           Row{"pipeline: {hmstitcher: {enable: 1, ui_preview: 0, ui-preview: 1}}", "ui-preview"},
           Row{"pipeline: {hmstitcher: {ui-preview: 0, ui_preview: 1}}", "ui_preview"},
       }) {
    const std::string said = Said(StitchersPreviewSinkAsked(Launch(row.document), /*desktop_windows=*/false));
    Expect(
        said == std::string("the stitcher's own preview sink (pipeline.hmstitcher.") + row.key + ")" + write,
        std::string(row.document) + ": " + said);
    // Under the desktop's windows the application decides the sink itself.
    Expect(
        !StitchersPreviewSinkAsked(Launch(row.document), /*desktop_windows=*/true),
        std::string(row.document) + " under the desktop's windows");
  }
  // A key that is nought, that is no number as the application's parser reads one, or that is not there.
  for (const char* document :
       {"{}",
        "pipeline: {}",
        "pipeline: {hmstitcher: {}}",
        "pipeline: {hmstitcher: {enable: 1}}",
        "pipeline: {hmstitcher: {ui-preview: 0}}",
        "pipeline: {hmstitcher: {ui_preview: 0, ui-preview: 0}}",
        "pipeline: {hmstitcher: {ui-preview: true}}",
        "pipeline: {hmstitcher: {ui-preview: yes}}",
        "pipeline: {hmstitcher: {ui-preview: [1]}}",
        "pipeline: {hmstitcher: {ui-preview: {a: 1}}}",
        "pipeline: {hmstitcher: {ui-preview: ~}}",
        "pipeline: {hmstitcher: [1]}",
        "pipeline: {ui-preview: 1}",
        "pipeline: {hmplaycropper: {ui-preview: 1}}"})
    Expect(
        !StitchersPreviewSinkAsked(Launch(document), /*desktop_windows=*/false),
        std::string(document) +
            " asks for no sink: " + Said(StitchersPreviewSinkAsked(Launch(document), /*desktop_windows=*/false)));
}

void TestTheRunnersVariable() {
  Expect(!RunnerVariableSaid(nullptr), "no variable says nothing");
  Expect(!RunnerVariableSaid(""), "an empty variable says nothing");
  for (const char* value : {"streaming", "default", "shared", "0", " "}) {
    const auto said = RunnerVariableSaid(value);
    Expect(
        said &&
            *said ==
                std::string("AMD session: HSTREAM_AMD_PROGRAM_RUNNER=") + value +
                    " is ignored: this program has one Program graph.",
        std::string("the variable set to '") + value + "': " + (said ? *said : std::string("(nothing)")));
  }
}

// No sentence of this file's names a word a unit opens, or the variable of the scoreboard's layout frame.
void TestWhatNoSentenceHolds() {
  Expect(sentences.size() > 150, "the sentences the rows were given: " + std::to_string(sentences.size()));
  const auto holds = [](const std::string& sentence, const std::string& word) {
    for (size_t at = sentence.find(word); at != std::string::npos; at = sentence.find(word, at + 1)) {
      const char behind = at + word.size() < sentence.size() ? sentence[at + word.size()] : ' ';
      // The word itself, not a longer option that begins with it.
      if (behind != '-' && !(behind >= 'a' && behind <= 'z'))
        return true;
    }
    return false;
  };
  for (const char* word :
       {"--show",
        "--stitch-rotate-degrees",
        "--stitching-player-scan-output",
        "--stitching-player-scan-interval-ms",
        "--stitching-player-scan-frame-count",
        "--stitching-player-scan-reference",
        "--stitching-player-scan-playback-start",
        "--stitching-materialize-selected-frames",
        "--encode-job",
        "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR"}) {
    size_t found = 0;
    for (const std::string& sentence : sentences)
      // A line's own words are said back in a sentence about another form (a value where it stands).
      found += holds(sentence, word) && sentence.rfind("a value that begins with a dash", 0) != 0;
    Expect(found == 0, std::string("no sentence names ") + word + ": " + std::to_string(found));
  }
}

} // namespace

int main() {
  TestTheWords();
  TestTheOptionsThatAreNamed();
  TestTheLetters();
  TestTheQuestions();
  TestWhatTheTablesDoNotReadAlike();
  TestTheOrder();
  TestTheWordsThatAreNotNamed();
  TestTheSinks();
  TestTheScaledWindow();
  TestTheCroppersMaps();
  TestTheRinkMapsSettings();
  TestTheStitchersPreviewSink();
  TestTheRunnersVariable();
  TestWhatNoSentenceHolds();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
