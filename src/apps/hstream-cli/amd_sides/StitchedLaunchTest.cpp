// Stitched playback under a window, at the start of a launch (StitchedLaunch.h): which lines hold what such a
// playback may not, each by its name and in the order the four are asked, in each form of a word both option
// tables read alike; which lines are none of its business; and the render sink's own section by the rule of
// Program's preview. Words and an environment of the test's own: no launch, no game and no device.
// docs/gpu-backend-one-application-plan.md, unit 29b.
#include <cstdlib>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/StitchedLaunch.h"

namespace {
using hm::application::amd::ProgramLaunch;
using hm::application::amd::ProgramPreviewNotShown;
using hm::application::amd::StitchedPreviewLineRefused;
using hm::application::amd::StitchedPreviewNotShown;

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

// What a process's words are refused with under an environment of the test's own: the first of them is the
// program's own name, and no word stands behind the last.
std::optional<std::string> RefusedOfAProcess(
    std::vector<std::string> words,
    const std::map<std::string, std::string>& environment = {}) {
  std::vector<char*> pointers;
  for (std::string& word : words)
    pointers.push_back(word.data());
  pointers.push_back(nullptr);
  return StitchedPreviewLineRefused(
      static_cast<int>(words.size()), pointers.data(), [&](const char* name) -> const char* {
        const auto found = environment.find(name);
        return found == environment.end() ? nullptr : found->second.c_str();
      });
}

// What the line is refused with under an environment of the test's own.
std::optional<std::string> Refused(
    std::vector<std::string> words,
    const std::map<std::string, std::string>& environment = {}) {
  words.insert(words.begin(), "hstream-cli-one");
  return RefusedOfAProcess(std::move(words), environment);
}

// The line of a stitched playback with these sinks, and more.
std::vector<std::string> Stitched(const std::string& sinks, std::vector<std::string> more = {}) {
  std::vector<std::string> line{
      "-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks, "--stitching-calibration-only"};
  line.insert(line.end(), more.begin(), more.end());
  return line;
}

const char kBenchmark[] = "the stitching benchmark into a window (--benchmark-stitching-only with the render sink)";
const char kPrograms[] =
    "a window for Program on a stitched playback (--ui-preview-windows names program with "
    "--stitching-calibration-only)";
const char kManaged[] =
    "a stitched playback into a window in a managed run (HSTREAM_JOB_MANIFEST with the render sink)";
std::string Archive(const std::string& sink) {
  return "a stitched playback into a window with an archive beside it (" + sink +
      " with the render sink and --stitching-calibration-only)";
}

void TestTheLine() {
  const std::map<std::string, std::string> managed{{"HSTREAM_JOB_MANIFEST", "/runs/1/run.yaml"}};
  // The line the start-up opens holds none of the four, in any form of its words.
  for (const auto& line : std::vector<std::vector<std::string>>{
           Stitched("RENDER"),
           Stitched("RENDER,FAKE"),
           Stitched("FAKE,RENDER"),
           Stitched("RENDER", {"--render-realtime", "--render-window-id=41943046", "-t=5", "--start-time", "1"}),
           Stitched("RENDER", {"--ui-preview-windows=stitched:7,source0:8,source1:9", "--ui-preview-active=stitched"}),
           Stitched("RENDER", {"--ui-preview-windows", "stitched:7", "--ui-preview-active", "none"}),
           {"--game-id",
            "game",
            "--enable-sources",
            "URI-MULTIPLE",
            "--enable-sinks",
            "RENDER",
            "--stitching-calibration-only"}})
    Expect(!Refused(line), "a stitched playback under a window holds nothing that is refused: " + Said(Refused(line)));
  // A line without a render sink is none of this: the stitched playback into the sink that discards, a
  // managed run of it, its archives, and the benchmark's own line.
  for (const auto& line : std::vector<std::vector<std::string>>{
           Stitched("FAKE"),
           Stitched("ENCODE_STITCHED_FILE"),
           Stitched("ENCODE_FILE,FAKE"),
           Stitched("FAKE", {"--ui-preview-windows=program:7", "--ui-preview-active=program"}),
           {"-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--benchmark-stitching-only", "-t=5"},
           {"-g", "game", "--enable-sources=URI-MULTIPLE", "--stitching-calibration-only"}})
    Expect(
        !Refused(line) && !Refused(line, managed),
        "a line without a render sink is not asked: " + Said(Refused(line, managed)));
  // Program's line is none of this either, whatever it holds: no stage's flag and no benchmark's.
  for (const auto& line : std::vector<std::vector<std::string>>{
           {"-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER"},
           {"-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER,ENCODE_FILE"},
           {"-g",
            "game",
            "--enable-sources=URI-MULTIPLE",
            "--enable-sinks=RENDER",
            "--ui-preview-windows=program:7,stitched:8",
            "--ui-preview-active=program"}})
    Expect(!Refused(line) && !Refused(line, managed), "Program's line is not asked: " + Said(Refused(line, managed)));
  // The stage's flag or the benchmark's as another option's value is no flag: a value that stands as a word
  // of its own begins with no dash, and one that does is written behind its `=`.
  Expect(
      !Refused({"-g", "game", "--enable-sinks=RENDER,ENCODE_FILE", "--label=--stitching-calibration-only"}),
      "the stage's flag as a label's value is no stage");
  Expect(
      !Refused({"-g", "game", "--enable-sinks=RENDER", "--output-label=--benchmark-stitching-only"}),
      "nor the benchmark's");
  // A flag that is given a value is none to either table.
  Expect(
      !Refused({"-g", "game", "--enable-sinks=RENDER,ENCODE_FILE", "--stitching-calibration-only=1"}),
      "the stage's flag with a value is no flag");
  // The program's own name is no word of the line, whatever the program is called.
  Expect(
      !RefusedOfAProcess({"--stitching-calibration-only", "-g", "game", "--enable-sinks=RENDER,ENCODE_FILE"}),
      "a program called as the stage's flag is written plays Program's line");
  Expect(
      !RefusedOfAProcess({"--benchmark-stitching-only", "-g", "game", "--enable-sinks=RENDER"}),
      "and one called as the benchmark's flag is written runs no benchmark");
  // An option that is the line's last word has no value, and nothing behind the line's end is read for one.
  Expect(
      !Refused(Stitched("RENDER", {"--ui-preview-windows"})),
      "the desktop's windows named as the line's last word are no window for Program");
  Expect(
      !Refused({"-g", "game", "--stitching-calibration-only", "--enable-sinks"}),
      "the sinks named as the line's last word are no render sink");

  // The stitching benchmark with the render sink.
  for (const auto& line : std::vector<std::vector<std::string>>{
           {"-g", "game", "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER", "--benchmark-stitching-only"},
           {"-g", "game", "--enable-sinks", "FAKE,RENDER", "--benchmark-stitching-only", "-t", "5"},
           {"--benchmark-stitching-only", "-g", "game", "--enable-sinks=RENDER", "--render-realtime"}})
    Expect(Refused(line) == kBenchmark, "the stitching benchmark with the render sink: " + Said(Refused(line)));

  // An archive beside the window: named by the first archive of the line's list.
  Expect(Refused(Stitched("RENDER,ENCODE_FILE")) == Archive("ENCODE_FILE"), "the Program archive beside the window");
  Expect(
      Refused(Stitched("ENCODE_STITCHED_FILE,RENDER")) == Archive("ENCODE_STITCHED_FILE"),
      "the stitched archive before the window");
  Expect(
      Refused(Stitched("RENDER,FAKE,ENCODE_PROGRAM_MOBILE_FILE,ENCODE_PROGRAM_4K_FILE")) ==
          Archive("ENCODE_PROGRAM_MOBILE_FILE"),
      "two copies beside the window and the sink that discards: the first is named");
  Expect(
      Refused({"-g", "game", "--enable-sinks", "ENCODE_PROGRAM_4K_FILE,RENDER", "--stitching-calibration-only"}) ==
          Archive("ENCODE_PROGRAM_4K_FILE"),
      "the sinks as a word of their own");
  // A sink that is no archive's name is not this refusal's: the launcher's parser has the line.
  for (const char* sinks : {"RENDER,WEBRTC", "RENDER,encode_file", "RENDER, ENCODE_FILE", "RENDER,ENCODE_FILE2"})
    Expect(!Refused(Stitched(sinks)), std::string("a sink that is no archive's name: ") + sinks);
  // The render sink by its own name alone.
  for (const char* sinks : {"render,ENCODE_FILE", "RENDERER,ENCODE_FILE", " RENDER,ENCODE_FILE"})
    Expect(!Refused(Stitched(sinks)), std::string("a sink that is not the render sink's name: ") + sinks);

  // A window for Program among the desktop's.
  for (const auto& more : std::vector<std::vector<std::string>>{
           {"--ui-preview-windows=program:7", "--ui-preview-active=program"},
           {"--ui-preview-windows=stitched:8,program:7", "--ui-preview-active=stitched"},
           {"--ui-preview-windows=source0:9,stitched:8,program:7"},
           {"--ui-preview-windows", "program:7,stitched:8"},
           {"--ui-preview-windows=program"}})
    Expect(
        Refused(Stitched("RENDER", more)) == kPrograms,
        "a window for Program on a stitched playback: " + more[0] + ": " + Said(Refused(Stitched("RENDER", more))));
  // Only the channel's own name is Program's, and only among the windows.
  for (const auto& more : std::vector<std::vector<std::string>>{
           {"--ui-preview-windows=programs:7,stitched:8"},
           {"--ui-preview-windows=stitched:8,Program:7"},
           {"--ui-preview-windows=stitched:8, program:7"},
           {"--ui-preview-windows=stitched:8", "--ui-preview-active=program"},
           {"--ui-preview-windows=stitched:8", "--label=program:7"}})
    Expect(!Refused(Stitched("RENDER", more)), "no window for Program: " + more[0]);

  // The windows named twice: the last list is the launch's, as both option tables keep the last of an option
  // that is given twice. The sinks named twice are read the same way here; the start-up opens no line that
  // names them twice.
  Expect(
      Refused(Stitched("RENDER", {"--ui-preview-windows=stitched:8", "--ui-preview-windows=program:7,stitched:8"})) ==
          kPrograms,
      "the windows named twice, the last with Program's: a window for Program");
  Expect(
      !Refused(Stitched("RENDER", {"--ui-preview-windows=program:7,stitched:8", "--ui-preview-windows", "stitched:8"})),
      "the windows named twice, the first with Program's and the last without: no window for Program");
  Expect(
      Refused(Stitched("FAKE", {"--enable-sinks=RENDER,ENCODE_FILE"})) == Archive("ENCODE_FILE"),
      "the sinks named twice, the last with the window and an archive: an archive beside the window");
  Expect(
      !Refused(Stitched("RENDER,ENCODE_FILE", {"--enable-sinks", "FAKE"})),
      "the sinks named twice, the last without a render sink: not asked");

  // A managed run: a manifest that is named. One that is named nothing is no managed run.
  Expect(Refused(Stitched("RENDER"), managed) == kManaged, "a managed run of a stitched playback under a window");
  Expect(Refused(Stitched("FAKE,RENDER"), managed) == kManaged, "and with the sink that discards beside the window");
  Expect(!Refused(Stitched("RENDER"), {{"HSTREAM_JOB_MANIFEST", ""}}), "a manifest's name that is empty");
  Expect(!Refused(Stitched("RENDER"), {{"HSTREAM_JOB_MANAGED_RUNTIME", "1"}}), "another variable of a managed run");

  // The order: the benchmark, an archive, a window for Program, a managed run.
  const std::vector<std::string> windows{"--ui-preview-windows=program:7", "--ui-preview-active=program"};
  std::vector<std::string> all = Stitched("RENDER,ENCODE_FILE", windows);
  Expect(Refused(all, managed) == Archive("ENCODE_FILE"), "an archive is named before a window for Program");
  Expect(Refused(Stitched("RENDER", windows), managed) == kPrograms, "a window for Program before a managed run");
  all.push_back("--benchmark-stitching-only");
  Expect(Refused(all, managed) == kBenchmark, "and the benchmark before all of them");
}

// The process's own environment, where none is handed over.
void TestTheProcessEnvironment() {
  std::vector<std::string> words{
      "hstream-cli-one", "-g", "game", "--enable-sinks=RENDER", "--stitching-calibration-only"};
  std::vector<char*> pointers;
  for (std::string& word : words)
    pointers.push_back(word.data());
  pointers.push_back(nullptr);
  const int count = static_cast<int>(words.size());
  unsetenv("HSTREAM_JOB_MANIFEST");
  Expect(!StitchedPreviewLineRefused(count, pointers.data()), "no managed run in an environment that names none");
  setenv("HSTREAM_JOB_MANIFEST", "/runs/2/run.yaml", 1);
  Expect(StitchedPreviewLineRefused(count, pointers.data()) == kManaged, "the process's own environment is read");
  unsetenv("HSTREAM_JOB_MANIFEST");
  // No word at all, and the program's name alone.
  Expect(!StitchedPreviewLineRefused(1, pointers.data()), "a line of the program's name alone");
  Expect(!StitchedPreviewLineRefused(0, nullptr), "no line");
}

// The render sink's own section, by the rule of Program's preview: a size, a clock or a lateness that a layer
// above the structural file names there.
void TestTheRenderSinksSection() {
  ProgramLaunch launch;
  launch.configuration.values = YAML::Load(
      "pipeline:\n"
      "  sink0: {enable: 0, type: 1, sync: 0}\n"
      "  sink1: {enable: 1, type: 2, sync: 1, width: 1280, height: 720, qos: 0}\n"
      "  sink2: {enable: 0, type: 3, sync: 1}\n"
      "  hmstitcher: {enable: 1}\n");
  Expect(
      !StitchedPreviewNotShown(launch),
      "the structural file's own render sink: " + Said(StitchedPreviewNotShown(launch)));
  // A key that a layer names: the first of the four in their order.
  const struct {
    const char* key;
    const char* what;
  } own[] = {{"width", "size"}, {"height", "size"}, {"sync", "clock"}, {"qos", "lateness"}};
  for (const auto& [key, what] : own) {
    ProgramLaunch named = launch;
    named.configuration.ranks[std::string("pipeline.sink1.") + key] = 3;
    Expect(
        StitchedPreviewNotShown(named) ==
            std::string("a render sink's ") + what + " by its own section (pipeline.sink1." + key + ")",
        std::string("the render sink's ") + key + " by a layer: " + Said(StitchedPreviewNotShown(named)));
  }
  // The same keys of a sink that is no render sink are that sink's.
  ProgramLaunch other = launch;
  other.configuration.ranks["pipeline.sink2.sync"] = 3;
  other.configuration.ranks["pipeline.sink0.sync"] = 3;
  Expect(!StitchedPreviewNotShown(other), "an archive's and a discarding sink's clock are no render sink's");
  // Settings that do not read are said in this line's name: the sentence of Program's preview with its
  // first words replaced, and the whole of it.
  ProgramLaunch unread = launch;
  unread.configuration.values["pipeline"]["sink1"]["type"] = "a window";
  const auto said = StitchedPreviewNotShown(unread);
  const auto of_program = ProgramPreviewNotShown(unread);
  const std::string programs = "a Program launch whose settings do not read: ";
  const bool worded = of_program && of_program->size() > programs.size() && of_program->rfind(programs, 0) == 0;
  Expect(worded, "Program's preview says a render sink's type that is no number in its own name: " + Said(of_program));
  Expect(
      said && worded &&
          *said == "a stitched playback whose settings do not read: " + of_program->substr(programs.size()),
      "a render sink's type that is no number, the whole sentence: " + Said(said));
  Expect(said && said->find("Program") == std::string::npos, "and the sentence names no Program launch: " + Said(said));
}
} // namespace

int main() {
  TestTheLine();
  TestTheProcessEnvironment();
  TestTheRenderSinksSection();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
