// What each AMD side of the one application says at this unit: the answers AMD has today, and for every
// other function of the seams its refusal: the words, where they are said, and what is handed back.
// The words are spelled out here, a function a line, and not taken from the sides: a side that says
// another function's name, or a thing it was not asked for, fails its line.
//
// The start-up is asked here for what it decides of a launch that is no cleanup: a cleanup, which claims
// and changes a game, is the launcher's test's, run against the program (amd_clean_only_one_test). The
// test is built twice: as it is, against the library the application links, and with the capture
// program's definition (amd_sides_capture_test), where a launch that is given the place for the
// configurator's document goes on. Model preparation and the resolved document with an application's
// contexts are amd_resolved_document_test's.
// docs/gpu-backend-one-application-plan.md, units 22 and 23.
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include <gst/gst.h>

#include "hstream/src/apps/apps-common/EncoderDimensions.h"
#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/program/SinkSchema.h"
#include "hstream/src/libs/program/VideoConverter.h"
#include "src/apps/apps-common/ApplicationSources.h"
#include "src/apps/apps-common/FactoryTable.h"
#include "src/apps/hstream-cli/ApplicationPreview.h"
#include "src/apps/hstream-cli/ApplicationStartup.h"
#include "src/apps/hstream-cli/BackendIdentity.h"
#include "src/apps/hstream-cli/BrowserSession.h"
#include "src/apps/hstream-cli/DeepStreamPlayerFrameScan.h"
#include "src/apps/hstream-cli/ModelPreparation.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationRecord.h"
#include "src/apps/hstream-cli/amd_sides/LentReader.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/ResolvedDocument.h"
#include "src/apps/hstream-cli/amd_sides/RunPause.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"
#include "src/apps/hstream-cli/amd_sides/RunSeek.h"
#include "src/apps/hstream-cli/amd_sides/SelectionWatch.h"
#include "src/apps/hstream-cli/amd_sides/StartUpRecord.h"
#include "src/apps/hstream-cli/deepstream_app.h"

namespace {
int failures = 0;
int checked = 0;

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

// What `call` writes to the descriptor while it runs.
std::string Written(int descriptor, const std::function<void()>& call) {
  std::fflush(stdout);
  std::fflush(stderr);
  FILE* file = std::tmpfile();
  const int saved = dup(descriptor);
  dup2(fileno(file), descriptor);
  call();
  std::fflush(stdout);
  std::fflush(stderr);
  dup2(saved, descriptor);
  close(saved);
  std::string text;
  std::rewind(file);
  char buffer[4096];
  for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, file)) > 0;)
    text.append(buffer, count);
  std::fclose(file);
  return text;
}

std::string Words(const char* function, const char* what) {
  return std::string("The AMD application does not yet support ") + what + " (" + function + ")";
}

// The start-up's words for a form of a line that the application does not take (unit 31h, LaunchForms.h).
std::string NotTaken(const std::string& what, const std::string& write) {
  return "The AMD application does not take " + what + ": " + write + " (hm::application::StartUp)";
}

// What `call` writes to stderr while it runs; what it writes to stdout goes to `printed`.
std::string Said(const std::function<void()>& call, std::string* printed) {
  std::string said;
  *printed = Written(STDOUT_FILENO, [&] { said = Written(STDERR_FILENO, call); });
  return said;
}

// A function with no status: its words on stderr, one line and nothing else, nothing on stdout, and its
// failure value, which `call` says it handed back.
void Says(const char* function, const char* what, const std::function<bool()>& call) {
  bool failed = false;
  std::string printed;
  const std::string said = Said([&] { failed = call(); }, &printed);
  Expect(
      said == Words(function, what) + "\n" && printed.empty(),
      std::string(function) + " says: " + said + " and prints: " + printed);
  Expect(failed, std::string(function) + " hands back its failure value");
}

// A function with a status: the words are the status's, and nothing is printed on either stream.
void Returns(const char* function, const char* what, const std::function<absl::Status()>& call) {
  absl::Status status;
  std::string printed;
  const std::string said = Said([&] { status = call(); }, &printed);
  Expect(said.empty() && printed.empty(), std::string(function) + " prints nothing: " + said + printed);
  Expect(
      status.code() == absl::StatusCode::kUnimplemented && status.message() == Words(function, what),
      std::string(function) + " returns: " + status.ToString());
}

// A builder that stops for something other than what AMD does not do yet: one line on stderr that names
// what it could not make, the function and the status, nothing on stdout, and its failure value.
void Stops(const char* function, const char* what, const char* status, const std::function<bool()>& call) {
  bool failed = false;
  std::string printed;
  const std::string said = Said([&] { failed = call(); }, &printed);
  Expect(
      said == std::string("The AMD application could not make ") + what + " (" + function + "): " + status + "\n" &&
          printed.empty(),
      std::string(function) + " says: " + said + " and prints: " + printed);
  Expect(failed, std::string(function) + " hands back its failure value");
}

// A step that stops with a line of its own: that line on stderr and nothing else, nothing on stdout, and
// its failure value, which `call` says it handed back.
void Fails(const char* function, const char* line, const std::function<bool()>& call) {
  bool failed = false;
  std::string printed;
  const std::string said = Said([&] { failed = call(); }, &printed);
  Expect(
      said == std::string(line) + "\n" && printed.empty(),
      std::string(function) + " says: " + said + " and prints: " + printed);
  Expect(failed, std::string(function) + " hands back its failure value");
}

// An answer without text: nothing on stderr and nothing on stdout.
void Silent(const char* function, const std::function<void()>& call) {
  std::string printed;
  const std::string said = Said(call, &printed);
  Expect(said.empty() && printed.empty(), std::string(function) + " says nothing: " + said + printed);
}

// The time limit the AMD side's entry reads from a command line, or the parse's own words.
std::string TimeLimit(const char* value, uint64_t* nanoseconds) {
  GOptionEntry entries[] = {hm::application::TimeLimitOption(), {nullptr}};
  GOptionContext* context = g_option_context_new(hm::application::OptionsSummary());
  g_option_context_add_main_entries(context, entries, nullptr);
  std::vector<std::string> words = {"program", "--time-limit", value};
  std::vector<char*> pointers;
  for (auto& word : words)
    pointers.push_back(word.data());
  pointers.push_back(nullptr);
  int argc = static_cast<int>(words.size());
  char** argv = pointers.data();
  GError* error = nullptr;
  std::string problem;
  if (!g_option_context_parse(context, &argc, &argv, &error)) {
    problem = error->message;
    g_clear_error(&error);
  }
  g_option_context_free(context);
  *nanoseconds = hm::application::TimeLimitNanoseconds();
  return problem;
}

std::optional<int> Start(std::vector<std::string> words) {
  std::vector<char*> pointers;
  for (auto& word : words)
    pointers.push_back(word.data());
  pointers.push_back(nullptr);
  return hm::application::StartUp(static_cast<int>(words.size()), pointers.data());
}

void StartupAndIdentity() {
  using namespace hm::application;
  Expect(std::string(BackendName()) == "amd", "the backend's word is the launcher's");
  Expect(std::string(OptionsSummary()) == "— the one application, built for AMD", "the option table's words");

  // The process this test starts in: a home of its own with no private runtime in it, no runtime named, a
  // registry named so that the selection makes no directory for one, and no library path. Every launch but
  // a valid cleanup selects its runtime before anything else; here that finds nothing to select, says why
  // in a note and does not execute the test again.
  const std::filesystem::path home =
      std::filesystem::path(std::getenv("TEST_TMPDIR") ? std::getenv("TEST_TMPDIR") : "/tmp") /
      ("amd-sides-home-" + std::to_string(getpid()));
  std::filesystem::create_directories(home);
  setenv("HOME", home.c_str(), 1);
  setenv("GST_REGISTRY_1_0", (home / "registry.bin").c_str(), 1);
  for (const char* name :
       {"HSTREAM_AMD_VA_RUNTIME",
        "HSTREAM_AMD_MIGRAPHX_RUNTIME",
        "LD_LIBRARY_PATH",
        "LIBVA_DRIVER_NAME",
        "USE_NEW_NVSTREAMMUX",
        "HSTREAM_CONFIGURATOR_GUARD_OUTPUT"})
    unsetenv(name);

  // A question goes on, and nothing is said of it: a command line of question words alone, or one of
  // main's three forms, whatever the value of the two that take one.
  for (const std::vector<std::string>& question : std::vector<std::vector<std::string>>{
           {"p", "--help"},
           {"p", "-h"},
           {"p", "-?"},
           {"p", "--help-all"},
           {"p", "--help-gst"},
           {"p", "--version"},
           {"p", "-v"},
           {"p", "--version-all"},
           {"p", "--version", "--help"},
           {"p", "-v", "--version-all", "-?"},
           {"p", "--help", "--version"},
           {"p", "--tensorrt-runtime-info"},
           {"p", "--resolve-engine-path", "x"},
           {"p", "--resolve-engine-path", "-v"},
           {"p", "--int8-sample-verify", "x"}}) {
    std::optional<int> finished = 1;
    Silent("StartUp", [&] { finished = Start(question); });
    Expect(!finished, "a question goes on: " + question.back());
  }
  // A launch that goes on has selected its runtime: the replacement stream mux is chosen, and what the
  // selection found is kept for the log.
  Expect(
      std::string(std::getenv("USE_NEW_NVSTREAMMUX") ? std::getenv("USE_NEW_NVSTREAMMUX") : "") == "yes",
      "the replacement stream mux is selected");
  const std::string note = "no private VA runtime: none is installed for release ";
  Expect(
      amd::StartUpKept().runtime_notes.size() == 1 && amd::StartUpKept().runtime_notes[0].rfind(note, 0) == 0 &&
          amd::StartUpKept().runtime_notes[0].find(" under " + (home / ".hstream").string()) != std::string::npos,
      "the runtime's note is kept: " +
          (amd::StartUpKept().runtime_notes.empty() ? std::string("none") : amd::StartUpKept().runtime_notes[0]));
  Expect(
      !amd::StartUpKept().va_driver && amd::StartUpKept().va_plugin.empty(),
      "no driver was named and no plugin selected");
  Expect(!std::filesystem::exists(home / ".hstream"), "selecting a runtime made nothing in the home");
  const std::string noted =
      "AMD runtime: " + amd::StartUpKept().runtime_notes[0] + ". `make perf-rocm` prepares the private builds.\n";
  std::string said = Written(STDERR_FILENO, [] { amd::SayStartUpRecord(); });
  Expect(said == noted, "the record is said in the launcher's words: " + said);
  // The first side the application asks once its diagnostics have started says it.
  said = Written(STDERR_FILENO, [] { hm::gpu_preview::initialize_process(); });
  Expect(said == noted, "preparing the process for its display says the record: " + said);
  // A caller's choice of mux stays, and a VA driver named for another vendor's GPU goes.
  setenv("USE_NEW_NVSTREAMMUX", "no", 1);
  setenv("LIBVA_DRIVER_NAME", "nvidia", 1);
  std::optional<int> finished = 1;
  Silent("StartUp", [&] { finished = Start({"p", "--version"}); });
  Expect(!finished && std::string(std::getenv("USE_NEW_NVSTREAMMUX")) == "no", "the caller's choice of mux stays");
  Expect(
      !std::getenv("LIBVA_DRIVER_NAME") && amd::StartUpKept().va_driver &&
          *amd::StartUpKept().va_driver ==
              "LIBVA_DRIVER_NAME=nvidia is not used: VA on the AMD GPU takes the driver of its render node",
      "another vendor's VA driver is taken out and said: " + amd::StartUpKept().va_driver.value_or("nothing"));
  said = Written(STDERR_FILENO, [] { amd::SayStartUpRecord(); });
  Expect(
      said ==
          noted +
              "AMD session: LIBVA_DRIVER_NAME=nvidia is not used: VA on the AMD GPU takes the driver of its "
              "render node.\n",
      "the driver's line follows the notes: " + said);
  unsetenv("USE_NEW_NVSTREAMMUX");
  // A runtime that is named and cannot be used ends every launch that is no valid cleanup, a question too,
  // with one line and the status of a launch that cannot be made, before anything else is said.
  setenv("HSTREAM_AMD_VA_RUNTIME", "/no-such-va-runtime", 1);
  for (const std::vector<std::string>& launch : std::vector<std::vector<std::string>>{
           {"p", "--help"}, {"p", "-g", "game", "--enable-sinks=FAKE"}, {"p", "-g", "game", "--clean", "--help"}}) {
    said = Written(STDERR_FILENO, [&] { finished = Start(launch); });
    Expect(
        finished && *finished == 78 &&
            said ==
                "hstream-cli runtime setup failed: FAILED_PRECONDITION: HSTREAM_AMD_VA_RUNTIME names an unusable "
                "runtime, /no-such-va-runtime: it has no lib/libgstva-1.0.so.0\n",
        "an unusable runtime ends the launch: " + launch.back() + ": " + said);
    Expect(
        amd::StartUpKept().runtime_notes.empty() && !std::getenv("USE_NEW_NVSTREAMMUX"),
        "and nothing is kept or selected");
  }
  unsetenv("HSTREAM_AMD_VA_RUNTIME");
  // Anything else ends there, with the status of a launch that cannot be made, and says what was asked: a
  // form of a line that the application does not take by its name, with what to write instead (unit 31h),
  // and any other launch by its words.
  const std::string no_sources =
      NotTaken("a line that does not name its sources", "write --enable-sources=URI-MULTIPLE");
  said = Written(STDERR_FILENO, [&] { finished = Start({"p", "-g", "game", "--enable-sinks=FAKE"}); });
  Expect(said == no_sources + "\n", "a launch is refused: " + said);
  Expect(finished && *finished == 78, "a refused launch ends with 78");
  said = Written(STDERR_FILENO, [&] { finished = Start({"p"}); });
  Expect(
      said ==
          NotTaken("a launch of no words", "write -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=SINKS") + "\n",
      "a bare launch is refused: " + said);
  Expect(finished && *finished == amd::kRefusedLaunch, "a bare launch ends with 78");
  said = Written(STDERR_FILENO, [&] { finished = Start({"p", "--no-such-option", "x"}); });
  Expect(
      finished && *finished == 78 &&
          said == Words("hm::application::StartUp", "starting a launch: --no-such-option x") + "\n",
      "a launch of words nobody knows is refused by its words: " + said);
  // The three words are questions only in main's own form.
  for (const std::vector<std::string>& launch : std::vector<std::vector<std::string>>{
           {"p", "--tensorrt-runtime-info", "x"},
           {"p", "--tensorrt-runtime-info", "-v"},
           {"p", "--resolve-engine-path"},
           {"p", "--int8-sample-verify", "x", "y"},
           {"p", "--versions"}}) {
    said = Written(STDERR_FILENO, [&] { finished = Start(launch); });
    Expect(finished && *finished == 78 && !said.empty(), "not a question: " + launch[1]);
  }
  // A question word among other words asks nothing: an option takes it as its value, and the launch it
  // would be is refused like any launch. Neither does a cleanup's word
  // that the launcher's parser reads as another option's value make a cleanup: the line is a launch too,
  // and is not let through to a second reading even where a capture would be. A cleanup's word is one of
  // the two, bare or given a value: a word that only begins as one, or that has its `=` where a cleanup's
  // would stand, names none. Neither does the capture program take a launch that asks for the game to be
  // configured anew, by the option's name or by its letter: the application would clean the game first.
  // (The decode benchmark's line is finished by the start-up, in either program: unit 31c. It starts
  // GStreamer, so the built program is asked: one_application_launch_test.)
  // Each is refused by the first form of the line the start-up names (unit 31h): the question among the
  // words, the value that begins with a dash, the letters in a group, the flag that is given a value, or,
  // where no word of it is one, the sources the line does not name.
  struct Refused {
    std::vector<std::string> launch;
    std::string words;
  };
  const auto question = [](const std::string& word) {
    return NotTaken("a question among a launch's words (" + word + ")", "ask it alone");
  };
  const auto dashed = [](const std::string& option, const std::string& name, const std::string& value) {
    return NotTaken(
        "a value that begins with a dash as a word of its own (" + option + " " + value + ")",
        "write --" + name + "=" + value);
  };
  const auto grouped = [](const std::string& word) {
    return NotTaken(
        "letters in a group, or a letter with its value attached (" + word + ")",
        "write each option as a word of its own, and its value as --name=value");
  };
  for (const Refused& row : std::vector<Refused>{
           {{"p", "--game-id", "g", "--version"}, question("--version")},
           {{"p", "-g", "game", "--enable-sinks=FAKE", "--label", "-v"}, dashed("--label", "label", "-v")},
           {{"p", "-g", "game", "--enable-sinks=FAKE", "--options", "--help"},
            dashed("--options", "options", "--help")},
           {{"p", "--version", "-g", "game"}, question("--version")},
           {{"p", "--label", "--help"}, dashed("--label", "label", "--help")},
           {{"p", "--version", "--label"}, question("--version")},
           {{"p", "-v", "x"}, question("-v")},
           {{"p", "x", "-?"},
            NotTaken("a word that is neither an option nor an option's value (x)", "write it as --name=value")},
           {{"p", "-g", "--clean", "--enable-sinks=FAKE"}, dashed("-g", "game-id", "--clean")},
           {{"p", "-g", "game", "--enable-sinks=FAKE", "--label", "--clean"}, dashed("--label", "label", "--clean")},
           {{"p", "-g", "game", "--enable-sinks=FAKE", "--options", "--clean-from-control-points=1"},
            dashed("--options", "options", "--clean-from-control-points=1")},
           {{"p", "-g", "game", "--enable-sinks=FAKE", "--options", "--clean=0"},
            dashed("--options", "options", "--clean=0")},
           {{"p", "-g", "game", "--enable-sinks=FAKE", "--label=x"}, no_sources},
           {{"p", "-g", "game", "--enable-sinks=FAKE", "--clean-expected-invalidation-id=8829c680"}, no_sources},
           {{"p", "-g", "game", "--enable-sinks=FAKE", "--label", "--cleaner"},
            dashed("--label", "label", "--cleaner")},
           {{"p", "-g", "game", "--enable-sinks=FAKE", "--label", "--clean-from-control-points-too"},
            dashed("--label", "label", "--clean-from-control-points-too")},
           {{"p", "-g", "game", "--enable-sinks=FAKE", "--force-reconfigure"}, no_sources},
           {{"p", "-g", "game", "--enable-sinks=FAKE", "--force-reconfigure=1"},
            NotTaken("a flag that is given a value (--force-reconfigure=1)", "write --force-reconfigure")},
           {{"p", "-g", "game", "--enable-sinks=FAKE", "-f"}, no_sources},
           {{"p", "-fg", "game", "--enable-sinks=FAKE"}, grouped("-fg")},
           {{"p", "-g", "game", "--enable-sinks=FAKE", "--force-reconfigured"}, no_sources},
           {{"p", "-g", "game", "--enable-sinks=FAKE", "-c=configs/of.yaml"}, grouped("-c=configs/of.yaml")},
           // Nor does the job's flag (unit 31g) make a line of words that are none: without its sources, or
           // with the flag's word in a value's place, the line is named by its form like any other.
           {{"p", "-g", "game", "--enable-sinks=ENCODE_FILE", "--encode-job"}, no_sources},
           {{"p",
             "-g",
             "game",
             "--enable-sources=URI-MULTIPLE",
             "--enable-sinks=ENCODE_FILE",
             "--label",
             "--encode-job"},
            dashed("--label", "label", "--encode-job")}}) {
    const std::vector<std::string>& launch = row.launch;
    std::string asked;
    bool cleanup_word = false, anew = false;
    for (size_t index = 1; index < launch.size(); ++index) {
      asked += (index > 1 ? " " : "") + launch[index];
      for (const std::string word : {"--clean", "--clean-from-control-points"})
        cleanup_word = cleanup_word || launch[index] == word || launch[index].rfind(word + "=", 0) == 0;
      // The game configured anew: the option, bare or given a value, or its letter among a word's letters.
      anew = anew || launch[index] == "--force-reconfigure" || launch[index].rfind("--force-reconfigure=", 0) == 0 ||
          launch[index] == "-f" || launch[index] == "-fg";
    }
    for (const char* place : {"", "/somewhere"}) {
      setenv("HSTREAM_CONFIGURATOR_GUARD_OUTPUT", place, 1);
      [[maybe_unused]] const bool stays = cleanup_word || anew;
      finished.reset();
      said = Written(STDERR_FILENO, [&] { finished = Start(launch); });
#ifdef HSTREAM_CONFIGURATOR_GUARD
      // The capture program takes a launch that has the place, but not one that holds a cleanup's word
      // and not one that asks for the game to be configured anew.
      if (*place && !stays) {
        Expect(!finished && said.empty(), "a capture with a question's word as a value goes on: " + asked);
        continue;
      }
#endif
      Expect(
          finished && *finished == 78 && said == row.words + "\n",
          "a launch is refused, whatever word it holds as a value: " + asked + ": " + said);
    }
  }
  unsetenv("HSTREAM_CONFIGURATOR_GUARD_OUTPUT");
  // The place for the configurator's document makes a launch a capture in the program built to capture,
  // and in no other: the application refuses the launch whatever the variable says.
  const std::vector<std::string> launch = {"p", "-g", "game", "--enable-sinks=FAKE"};
  for (const char* place : {"/somewhere", ""}) {
    setenv("HSTREAM_CONFIGURATOR_GUARD_OUTPUT", place, 1);
    said = Written(STDERR_FILENO, [&] { finished = Start(launch); });
#ifdef HSTREAM_CONFIGURATOR_GUARD
    if (*place) {
      Expect(!finished && said.empty(), std::string("the capture program takes a launch that has the place: ") + said);
      continue;
    }
#endif
    Expect(
        finished && *finished == 78 && said == no_sources + "\n",
        std::string("a launch is refused with the capture's place '") + place + "': " + said);
  }
  unsetenv("HSTREAM_CONFIGURATOR_GUARD_OUTPUT");
#ifdef HSTREAM_CONFIGURATOR_GUARD
  said = Written(STDERR_FILENO, [&] { finished = Start(launch); });
  Expect(finished && *finished == 78 && !said.empty(), "the capture program refuses a launch without the place");
#endif

  // The time limit in the launcher's form: seconds, or hours, minutes and seconds, to the nearest nanosecond.
  uint64_t limit = 1;
  Expect(TimeLimit("90", &limit).empty() && limit == 90'000'000'000ull, "ninety seconds");
  Expect(TimeLimit("0:01:30", &limit).empty() && limit == 90'000'000'000ull, "a minute and a half");
  Expect(TimeLimit("0.1", &limit).empty() && limit == 100'000'000ull, "a tenth of a second, to the nanosecond");
  Expect(TimeLimit("0", &limit) == "Time limit must be positive" && limit == 0, "no limit of nothing");
  Expect(TimeLimit("soon", &limit).rfind("Invalid --time-limit: ", 0) == 0 && limit == 0, "a limit that is no time");
  Expect(
      TimeLimit("9300000000", &limit) == "Time exceeds the signed video clock" && limit == 0,
      "a limit past the signed video clock");
  Expect(TimeLimit("90", &limit).empty() && limit == 90'000'000'000ull, "a limit after one that was refused");
  const GOptionEntry entry = TimeLimitOption();
  Expect(TimeLimitNanoseconds() == 0, "a new table has no limit");
  Expect(
      std::string(entry.long_name) == "time-limit" && entry.short_name == 't' && entry.flags == 0 &&
          entry.arg == G_OPTION_ARG_CALLBACK && std::string(entry.description) == "Completed video duration" &&
          std::string(entry.arg_description) == "SECONDS|HH:MM:SS",
      "the time limit's entry is the launcher's");

  // The version: the application's, and what stands under it for AMD.
  std::string version;
  const std::string complaint = Said([] { PrintVersion(false); }, &version);
  Expect(complaint.empty(), "the version says nothing on stderr: " + complaint);
  Expect(
      version ==
          "deepstream-app version 9.2.0\n"
          "AMD backend: the batch layer of DeepStream 9.2.0, built from its published sources\n",
      "the version: " + version);
  const std::string all = Written(STDOUT_FILENO, [] { PrintVersion(true); });
  guint major = 0, minor = 0, micro = 0, nano = 0;
  gst_version(&major, &minor, &micro, &nano);
  const std::string runs_on =
      "GStreamer " + std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(micro) + "\n";
  Expect(major >= 1 && all == version + runs_on, "the version with what it runs on: " + all);

  Says("hm::application::PrintInferenceRuntime", "reporting its inference runtime and device", [] {
    return PrintInferenceRuntime() == 78;
  });
  Returns("hm::application::DeviceName", "naming a device", [] { return DeviceName(0).status(); });
  Expect(EnginePath("a{gpu}b{gpu}", "X{gpu}") == "aX{gpu}bX{gpu}", "every {gpu} of a path, once");
  Expect(EnginePath("plain.engine", "X") == "plain.engine", "a path without one is the same file");
  // Whether the device is an integrated one is HIP's answer for the device this thread's work runs on
  // where no launch is configured, and no where HIP has no device: nothing is said either way (unit 24).
  Silent("hm::application::DeviceIsIntegrated", [] {
    int device = -1;
    hipDeviceProp_t properties{};
    const bool integrated = hipGetDevice(&device) == hipSuccess &&
        hipGetDeviceProperties(&properties, device) == hipSuccess && properties.integrated != 0;
    Expect(DeviceIsIntegrated() == integrated, "the device's own answer");
  });
}

void ModelsPreviewAndGraph() {
  using namespace hm::application;
  const std::filesystem::path path = "x";
  // Model preparation says its first line, in AMD's words, before anything else; then it asks for the
  // launch's resolved document, which no application holds here.
  std::vector<std::string> announced;
  ModelPreparation preparation;
  preparation.announce = [&](const char* message) { announced.push_back(message); };
  absl::Status prepared;
  Silent("PrepareModels", [&] { prepared = PrepareModels(YAML::Node(), path, preparation); });
  Expect(
      prepared.code() == absl::StatusCode::kFailedPrecondition &&
          prepared.message() == "The resolved document was asked for where no application holds one",
      "model preparation without an application: " + prepared.ToString());
  Expect(
      announced == std::vector<std::string>{"Preparing MIGraphX models and compiled programs"},
      "the first line of the models' stage");
  Expect(
      amd::ResolvedDocument().status().message() ==
          "The resolved document was asked for where no application holds one",
      "no application, no resolved document");
  // The release of what model preparation kept also ends a reader that a source left and no source took
  // (unit 29d, LentReader.h): one stands lent here, a stand-in that holds no reader.
  {
    hm::program::VaStereoLentReader lent;
    lent.config.frame_offsets = {1.5, 0};
    amd::LentReaderOfTheProcess().Put(std::move(lent));
  }
  Silent("ReleasePreparedModels", [] { ReleasePreparedModels(); });
  Expect(!amd::LentReaderOfTheProcess().Holds(), "the release of the prepared models ends a reader that stood lent");
  // The detection benchmark's two questions are answered (unit 31c; amd_detection_benchmark_test holds the
  // functions behind the two answers): asked of no section, each says what it could not read, on no
  // stream, and the second says no record.
  Silent("hm::application::SelectedBenchmarkDetector", [&] {
    const absl::Status selected = SelectedBenchmarkDetector(YAML::Node(), path).status();
    Expect(
        selected.code() == absl::StatusCode::kInvalidArgument &&
            selected.message() == "pipeline.primary-gie is not a map",
        "the detection benchmark's detector of no section: " + selected.ToString());
  });
  Silent("hm::application::ReportDetectionBenchmark", [&] {
    const absl::Status reported = ReportDetectionBenchmark(YAML::Node(), path, "x");
    Expect(
        reported.code() == absl::StatusCode::kInvalidArgument &&
            reported.message() == "pipeline.primary-gie is not a map",
        "the detection benchmark's record of no section: " + reported.ToString());
  });
  // Asked of a section whose inference file is named from the configuration's directory, each reads the
  // file in that directory: the first answers the record's words, and the second, while no detector is
  // kept, refuses with the file's own name. What the second hands on of the words that were selected
  // stands in the record alone, which a kept detector says: amd_model_preparation_graph_test asks that on
  // a device.
  const std::filesystem::path models =
      std::filesystem::path(std::getenv("TEST_TMPDIR") ? std::getenv("TEST_TMPDIR") : "/tmp") /
      ("amd-sides-detector-" + std::to_string(getpid()));
  std::filesystem::create_directories(models);
  std::ofstream(models / "half.yaml") << "property:\n  network-mode: 2\n";
  const YAML::Node named = YAML::Load("config-file: half.yaml\n");
  Silent("hm::application::SelectedBenchmarkDetector", [&] {
    const auto selected = SelectedBenchmarkDetector(named, models);
    Expect(
        selected.ok() && *selected == "config=half.yaml precision=fp16 tiled=0",
        "the detection benchmark's detector of a file named from the directory: " + selected.status().ToString());
  });
  Silent("hm::application::ReportDetectionBenchmark", [&] {
    const absl::Status reported = ReportDetectionBenchmark(named, models, "x");
    Expect(
        reported.code() == absl::StatusCode::kFailedPrecondition &&
            reported.message() ==
                "The detection benchmark's record: no detector is kept for " +
                    std::filesystem::canonical(models / "half.yaml").string(),
        "the detection benchmark's record of a file named from the directory, with nothing kept: " +
            reported.ToString());
  });
  // The sides read nothing of the application they are handed but its stitcher bin, which is none here:
  // room for one is enough.
  AppCtx* const app = static_cast<AppCtx*>(std::calloc(1, sizeof(AppCtx)));
  // AMD's detector prepares its own input on the launch's one device: with a detector or without, there
  // is nothing to check, nothing is said, and no device is marked as checked (unit 25). A stage whose
  // stitcher bin makes Program no copy of a ten-bit panorama has nothing to prepare either (unit 26;
  // amd_panorama_copy_test holds a stage that has one).
  for (const gboolean detector : {gboolean(FALSE), gboolean(TRUE)}) {
    app->config.primary_gie_config.enable = detector;
    Silent("hm::application::CheckDetectorDevice", [&] {
      std::set<unsigned> seen;
      Expect(CheckDetectorDevice(*app, seen).ok() && seen.empty(), "nothing to check, and no device marked");
    });
  }
  app->config.primary_gie_config.enable = FALSE;
  // The low-memory profile keeps the detector in force, a bundled one as any other, and says nothing.
  Silent("LowMemoryDetectorFile", [&] {
    Expect(!LowMemoryDetectorFile(path, {}), "no file for a detector that is not bundled");
    Expect(
        !LowMemoryDetectorFile("configs/config_infer_yolov8_hockey.yaml", {"config_infer_yolov8_hockey"}),
        "and none for a bundled one: AMD keeps the file in force");
  });
  Returns("hm::application::CreateFrameSampler", "sampling frames for a quantized detector", [&] {
    return CreateFrameSampler(app, path, path, 1, 1, 1, 1).status();
  });
  Returns("hm::application::VerifyFrameSamples", "verifying sampled frames", [&] { return VerifyFrameSamples(path); });
  Returns("hm::preview::PrepareBrowserSession", "a browser's preview session", [&] {
    return hm::preview::PrepareBrowserSession(*app, YAML::Node(), {}, "", "").status();
  });
  std::free(app);

  // The preview: an object in every launch. A launch that named no window and has no sink that takes one
  // gets nothing of it and hears nothing (unit 24). What its builder does not build it refuses by name;
  // every other question is answered, and thin where no preview stands (unit 28).
  std::map<std::string, guint64> windows;
  std::vector<guint64> source_windows;
  gint64 render_window = 0;
  hm::preview::RouteOwner routes;
  std::map<std::string, PreviewChannel> channels;
  hm::pipeline_internal::PreviewOverlayRuntimeState overlays;
  gchar** game = nullptr;
  bool rink_requested = false, rink_active = false;
  volatile sig_atomic_t interrupted = 0, scan_interrupted = 0;
  std::optional<guint> layers;
  std::map<long, std::map<int, guintptr>> stage_windows;
  std::map<long, std::vector<std::shared_ptr<HmApp>>> stage_contexts;
  long stage = 0;
  gboolean quit = FALSE;
  GMainLoop* loop = nullptr;
  std::unique_ptr<hm::pipeline::PlayerFrameScan> scan;
  std::atomic<bool> recreation{false}, seek_blocks{false};
  std::mutex access;
  std::unique_ptr<Preview> preview;
  Silent("MakePreview", [&] {
    preview = MakePreview({windows, source_windows,   render_window,  routes,      channels,    overlays,
                           game,    rink_requested,   rink_active,    interrupted, layers,      {},
                           {},      stage_windows,    stage_contexts, stage,       quit,        loop,
                           scan,    scan_interrupted, recreation,     access,      seek_blocks, nullptr,
                           nullptr, nullptr,          nullptr});
  });
  Expect(preview != nullptr, "the application has a preview object");
  // The object keeps the application's stages: the resolved document is asked of them, and this
  // application has configured none.
  Expect(
      amd::ResolvedDocument().status().code() == absl::StatusCode::kFailedPrecondition &&
          amd::ResolvedDocument().status().message() == "Stage 0 has no configured pipeline",
      "an application without a context has no document: " + amd::ResolvedDocument().status().ToString());
  stage = -1;
  Expect(
      amd::ResolvedDocument().status().message() == "Stage -1 has no configured pipeline",
      "the stage asked is the one the application is on");
  stage = 0;
  const std::vector<std::shared_ptr<HmApp>> contexts;
  Silent("hm::application::Preview::Build", [&] {
    Expect(preview->Build(contexts, false, false).ok(), "a launch that named no window gets no preview");
    Expect(preview->Build(contexts, true, true).ok(), "nor after a seek, nor on a graph that is retired");
    Expect(channels.empty(), "and no channel");
  });
  // The desktop's channels are built on the one pipeline of a stage: a stage without one, which is what
  // this application has, is refused by name. A window a camera for the older renderer is refused before
  // anything else is looked at, with the desktop's channels beside it or without. What a stage's pipeline
  // is refused for is amd_playing_sides_test's, which has contexts.
  windows["program"] = 7;
  Returns("hm::application::Preview::Build", "the desktop's preview on a stage that is not one pipeline", [&] {
    return preview->Build(contexts, false, false);
  });
  source_windows.push_back(9);
  Returns(
      "hm::application::Preview::Build", "a window a camera for the older renderer (--source-render-window-ids)", [&] {
        return preview->Build(contexts, false, false);
      });
  windows.clear();
  Returns(
      "hm::application::Preview::Build", "a window a camera for the older renderer (--source-render-window-ids)", [&] {
        return preview->Build(contexts, true, false);
      });
  source_windows.clear();
  Expect(channels.empty(), "a builder that refuses leaves no channel");
  // No preview of Program stands: there is no sink to capture and none to release, no camera has one, and
  // no sink takes a window. Nothing is said of any.
  Silent("hm::application::Preview::CaptureProgramSink", [&] {
    bool release = true;
    Expect(preview->CaptureProgramSink(contexts, release) == nullptr && !release, "no sink of Program's to capture");
  });
  Silent("hm::application::Preview::CaptureSourceSink", [&] {
    Expect(preview->CaptureSourceSink(contexts, 0) == nullptr, "no sink of a camera's to capture");
  });
  Silent("hm::application::Preview::GiveRenderSinksWindow", [&] {
    Expect(preview->GiveRenderSinksWindow(contexts, 1) == 0, "no sink took the window");
  });
  // The windows of contexts that have no render sink: nothing to open, to make or to end. What a context
  // with a render sink gets is amd_playing_sides_test's, which has contexts.
  Silent(
      "hm::application::Preview::OpenWindows", [&] { Expect(preview->OpenWindows(contexts).ok(), "nothing to open"); });
  Silent("hm::application::Preview::MakeWindows", [&] {
    std::map<int, guintptr> made;
    preview->MakeWindows(contexts, 0, made, nullptr);
    Expect(made.empty(), "no window is made");
  });
  // A stage that ends has its windows forgotten, whoever made them: the application gives a sink that is
  // made again the window it finds there. Another stage's stay. A launch that drew into a window says
  // nothing of its draws.
  stage_windows[0] = {{0, 11}, {1, 12}};
  stage_windows[1] = {{0, 13}};
  Silent("hm::application::Preview::EndWindows", [&] {
    preview->EndWindows(0, nullptr);
    Expect(
        stage_windows[0] == (std::map<int, guintptr>{{0, 0}, {1, 0}}) &&
            stage_windows[1] == (std::map<int, guintptr>{{0, 13}}),
        "the ended stage's windows are forgotten, and no other's");
    preview->EndWindows(1, std::make_shared<std::set<guintptr>>(std::set<guintptr>{13}));
    Expect(stage_windows[1] == (std::map<int, guintptr>{{0, 0}}), "with the windows the stage owned or without");
    preview->EndWindows(7, std::make_shared<std::set<guintptr>>());
    Expect(stage_windows.size() == 2, "a stage that had no window gets no entry");
  });

  // The renderer is what the start-up selects for a launch it opens with a render sink: no start-up of
  // this process opened one. The elements a preview is made of are GStreamer's, asked of its registry:
  // amd_playing_sides_test asks, where GStreamer has started.
  Silent("hm::gpu_preview::renderer_available", [] {
    Expect(!hm::gpu_preview::renderer_available(), "no renderer where the start-up selected none");
  });
  // An element that is no channel of the preview's has no picture to capture and none to hold.
  std::string error = "kept";
  std::optional<hm::gpu_preview::CapturedFrameIdentity> identity = hm::gpu_preview::CapturedFrameIdentity{};
  Silent("hm::gpu_preview::capture_presented_frame", [&] {
    std::vector<std::uint8_t> rgba{1};
    unsigned width = 3, height = 4;
    Expect(
        !hm::gpu_preview::capture_presented_frame(nullptr, &rgba, &width, &height, &error, &identity),
        "no frame is captured");
    Expect(rgba == std::vector<std::uint8_t>{1} && width == 3 && height == 4, "and nothing is written for one");
    Expect(
        !hm::gpu_preview::capture_presented_frame(nullptr, nullptr, nullptr, nullptr, nullptr), "nor without places");
  });
  Expect(
      error == "A presented picture was asked of an element that is no preview channel",
      "the capture's error says why: " + error);
  Expect(!identity, "a capture that fails names no picture");
  Silent("hm::gpu_preview::hold_presented_frame", [] {
    Expect(hm::gpu_preview::hold_presented_frame(nullptr, {}) == GST_CLOCK_TIME_NONE, "no picture is held");
    Expect(hm::gpu_preview::hold_presented_frame(nullptr, 3) == GST_CLOCK_TIME_NONE, "under a request or without");
  });
  Says("create_hmstitcher_preview_sink", "the stitcher's preview sink", [] {
    return !create_hmstitcher_preview_sink(nullptr, nullptr);
  });

  // The elements' names: none is given, and what is handed back names no factory.
  using Name = const char* (*)();
  for (const auto& [function, what, name] : std::vector<std::tuple<const char*, const char*, Name>>{
           {"hm::factories::SourceBatchDemux", "naming the demux behind its sources", hm::factories::SourceBatchDemux},
           {"hm::factories::FieldMask", "naming the field mask's element", hm::factories::FieldMask},
           {"hm::factories::SinkWithItsOwnWindow",
            "naming a sink that has a window of its own",
            hm::factories::SinkWithItsOwnWindow},
           {"hm::factories::PlayerAnalytics", "naming the player analytics' element", hm::factories::PlayerAnalytics}})
    Says(function, what, [name = name] {
      const char* text = name();
      return text != nullptr && *text == '\0';
    });
  // One name is asked while a launch is configured and is answered: the converter of a launch whose
  // configuration names none is the one the AMD graphs are made with.
  Silent("hm::factories::DefaultVideoConverter", [] {
    Expect(
        std::string(hm::factories::DefaultVideoConverter()) == "dsxvideoconvert" &&
            hm::factories::DefaultVideoConverter() == hm::deepstream::kDsxVideoConvertElement,
        "the default converter is AMD's");
  });
  // The detector's and the tracker's builders make their bins (unit 25). Handed nothing, each names
  // itself; handed a bin that is no part of a pipeline the application is building, each says so: what
  // either is made from is read from the context its bin belongs to.
  constexpr char kNothing[] = "INVALID_ARGUMENT: no configuration or no bin was handed to the builder";
  Stops("create_primary_gie_bin", "the detector's bin", kNothing, [] {
    return !create_primary_gie_bin(nullptr, nullptr);
  });
  Stops("create_tracking_bin", "the tracker's bin", kNothing, [] { return !create_tracking_bin(nullptr, nullptr); });
  {
    NvDsGieConfig detector{};
    NvDsPrimaryGieBin detector_bin{};
    Stops("create_primary_gie_bin", "the detector's bin", kNothing, [&] {
      return !create_primary_gie_bin(nullptr, &detector_bin);
    });
    Stops("create_primary_gie_bin", "the detector's bin", kNothing, [&] {
      return !create_primary_gie_bin(&detector, nullptr);
    });
    Stops(
        "create_primary_gie_bin",
        "the detector's bin",
        "INTERNAL: the detector's bin is no part of a pipeline of the stage the application is on",
        [&] { return !create_primary_gie_bin(&detector, &detector_bin) && !detector_bin.bin; });
    NvDsTrackerConfig tracker{};
    NvDsTrackerBin tracker_bin{};
    Stops("create_tracking_bin", "the tracker's bin", kNothing, [&] {
      return !create_tracking_bin(nullptr, &tracker_bin);
    });
    Stops(
        "create_tracking_bin", "the tracker's bin", kNothing, [&] { return !create_tracking_bin(&tracker, nullptr); });
    Stops(
        "create_tracking_bin",
        "the tracker's bin",
        "INTERNAL: the tracker's bin is no part of a pipeline of the stage the application is on",
        [&] { return !create_tracking_bin(&tracker, &tracker_bin) && !tracker_bin.bin; });
  }
  // The player scan's graph (unit 31f, ScanGraph.h): what the shared scan asks of a context whose pipeline
  // was built. No context has none, as on NVIDIA. A context with nothing built has one, which says by name
  // what it lacks where the scan asks for it: the detector where the scan asks for the detector's identity,
  // which is before a graph runs, and the elements where it asks for those. Nothing is printed for either:
  // the scan says its own status. amd_scan_graph_test holds the answers of a context that has its bins.
  Silent("hm::pipeline::DeepStreamPlayerFrameScanGraph", [] {
    Expect(hm::pipeline::DeepStreamPlayerFrameScanGraph(nullptr) == nullptr, "no context has no scan's graph");
    AppCtx* const unbuilt = static_cast<AppCtx*>(std::calloc(1, sizeof(AppCtx)));
    {
      const auto graph = hm::pipeline::DeepStreamPlayerFrameScanGraph(unbuilt);
      Expect(graph != nullptr, "a context has a scan's graph");
      if (graph) {
        const auto identity = graph->DetectorModelIdentity();
        Expect(
            identity.status().code() == absl::StatusCode::kFailedPrecondition &&
                identity.status().message() == "Player frame scan: requires the panorama's detector with interval zero",
            "a context without a detector: " + identity.status().ToString());
        const auto elements = graph->Describe();
        Expect(
            elements.status().code() == absl::StatusCode::kFailedPrecondition &&
                elements.status().message() ==
                    "Player frame scan: analysis graph is missing inference, rink mask or stitching",
            "a context with nothing built: " + elements.status().ToString());
      }
    }
    std::free(unbuilt);
  });
}

void Sources() {
  using namespace hm::sources;
  // The nine steps of a seek (unit 29), in the application's order, each asked once of a bin that holds no
  // source. A step that cannot do its work says one line of its own and hands back its failure value; a
  // step with nothing to do says nothing. What the steps do over a source is amd_seek_steps_test's, and
  // amd_seek_steps_graph_test's on the device.
  {
    using hm::application::amd::RunSeek;
    NvDsSrcParentBin bin{};
    NvDsStreammuxConfig mux{};
    SeekRecord record;
    Fails("hm::sources::SeekBegin", "Source seek found no cameras' source to replace", [&] {
      return !SeekBegin(&bin, nullptr, nullptr, &record) && record.links.empty();
    });
    Expect(!RunSeek::OfTheRun().UnderWay(), "a seek that could not begin is not under way for the run's outputs");
    // The flush cannot fail: it begins the seek for the run's outputs, which are none here.
    Silent("hm::sources::SeekFlush", [&] { SeekFlush(&bin, record); });
    Expect(RunSeek::OfTheRun().UnderWay(), "the flush begins the seek for the run's outputs");
    Fails("hm::sources::SeekStop", "Source seek could not stop the cameras' source", [&] { return !SeekStop(&bin); });
    Silent("hm::sources::SeekUnlink", [&] { SeekUnlink(&bin, record); });
    Fails("hm::sources::SeekRemove", "Source seek could not take the cameras' source out of its pipeline", [&] {
      return !SeekRemove(&bin, nullptr);
    });
    // What cannot be made is said by its maker, in the words of a start.
    Fails(
        "hm::sources::SeekCreate",
        "The cameras' source could not be made: The sources were asked for without their configuration or their bin "
        "(create_multi_source_bin)",
        [&] { return !SeekCreate(&bin, nullptr, 2, nullptr) && !bin.bin; });
    Silent("hm::sources::SeekConfigure", [&] {
      Expect(SeekConfigure(&bin, &mux), "a mux's settings that were not parsed are not given, and that is no failure");
    });
    Silent("hm::sources::SeekLink", [&] { Expect(SeekLink(&bin, record), "no link to restore is no failure"); });
    Fails("hm::sources::SeekStart", "Source seek could not start the new cameras' source", [&] {
      return !SeekStart(&bin);
    });
    // A seek's new source is held for the application's publication, and is pending until the application
    // asks for the start positions: of a bin that holds no source nothing is held and nothing is pending.
    // That question also ends the seek for the run's outputs.
    Silent("arm_uri_playlist_initial_seeks", [&] {
      Expect(arm_uri_playlist_initial_seeks(&bin, TRUE), "no source to hold is no failure");
      Expect(!InitialSeekPending(&bin), "no source: nothing is pending");
    });
    Expect(RunSeek::OfTheRun().UnderWay(), "the seek is under way until the start positions are asked for");
    Silent("seek_uri_playlist_initial_positions", [&] {
      Expect(seek_uri_playlist_initial_positions(&bin), "the start positions");
    });
    Expect(!RunSeek::OfTheRun().UnderWay(), "the seek is over for the run's outputs");
    // A seek that fails ends where the sources' state is released: over there as well.
    Silent("hm::sources::SeekFlush", [&] { SeekFlush(&bin, record); });
    Expect(RunSeek::OfTheRun().UnderWay(), "a second seek is under way");
    Silent("release_uri_playlist_generation_state", [&] { release_uri_playlist_generation_state(&bin); });
    Expect(!RunSeek::OfTheRun().UnderWay(), "the sources' release ends a seek that was under way");
  }
  Says("configure_uri_playlist_initial_position", "the playlists' first position", [] {
    return !configure_uri_playlist_initial_position(nullptr, 1);
  });
  Says("create_nvmultiurisrcbin_bin", "a bin of sources that are added while it runs", [] {
    return !create_nvmultiurisrcbin_bin(2, nullptr, nullptr);
  });
  Says("exercise_uri_playlist_schedule_suspend_race_for_test", "a test's race in the playlists' callbacks", [] {
    return !exercise_uri_playlist_schedule_suspend_race_for_test(nullptr, 0, 1);
  });
  Says("queue_uri_playlist_switch_callback_for_test", "a test's switch of a playlist", [] {
    return !queue_uri_playlist_switch_callback_for_test(nullptr, 0, 1);
  });
  // A pause of the process with no source made and no sinks: nobody is asked, and nothing is said.
  Silent("set_uri_playlist_process_paused", [] {
    set_uri_playlist_process_paused(TRUE);
    set_uri_playlist_process_paused(FALSE);
  });
}

void SinksAndAudio() {
  // What a launch sets before anything is made is taken, and nothing is said of it. Paced playback is kept.
  Silent("set_local_render_video", [] { set_local_render_video(LocalRenderVideo::kEmbedded); });
  Silent("set_render_playback_realtime", [] {
    Expect(!render_playback_realtime(), "playback is not paced until it is asked");
    set_render_playback_realtime(TRUE);
    Expect(render_playback_realtime(), "paced playback is kept");
    set_render_playback_realtime(TRUE, TRUE);
    Expect(!render_playback_realtime(), "a calibration's preparation is not paced");
    set_render_playback_realtime(TRUE);
    set_render_playback_realtime(FALSE);
    Expect(!render_playback_realtime(), "playback that is not asked for is not paced");
  });
  g_unsetenv("HM_RENDER_SINK");
  Silent("prefer_render_sink_for_window", [] {
    prefer_render_sink_for_window(0);
    prefer_render_sink_for_window(77);
  });
  Expect(g_getenv("HM_RENDER_SINK") == nullptr, "a window chooses no sink by NVIDIA's variable");
  Silent("destroy_sink_bin", [] { destroy_sink_bin(); });

  Says("create_demux_sink_bin", "a sink bin behind a demux", [] {
    return !create_demux_sink_bin(1, nullptr, nullptr, 0);
  });
  // Which sinks a seek may run under (unit 29): the sink that discards and the render sink, in a run that
  // writes nothing; no other, the four archives' and a sink that draws without a window system among them,
  // and nothing of a browser's session. Each answer without a word.
  Silent("sink_type_admits_seek", [&] {
    Expect(sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE), "a seek runs under the sink that discards");
    Expect(sink_type_admits_seek(NV_DS_SINK_RENDER_EGL, FALSE), "and under a render sink");
    // Every other type a sink can be given, and a type that is none.
    for (int type = 0; type <= hm::sink_schema::kEncodeProgramMobileFile + 1; ++type) {
      if (type != hm::sink_schema::kFake && type != hm::sink_schema::kRender)
        Expect(
            !sink_type_admits_seek(static_cast<NvDsSinkType>(type), FALSE),
            "no seek under sink type " + std::to_string(type));
    }
    Expect(
        !sink_type_admits_seek(NV_DS_SINK_FAKE, TRUE) && !sink_type_admits_seek(NV_DS_SINK_RENDER_EGL, TRUE),
        "no seek in a browser's session");
  });
  // While the process's pause stands no seek is taken: the cameras are held, and a seek's new source with
  // them. The question has one answer for every reason, so this one is said on its own line.
  {
    using hm::application::amd::RunPause;
    Expect(RunPause::OfTheRun().Process(true).ok() && RunPause::OfTheRun().Paused(), "the process is paused");
    Fails(
        "sink_type_admits_seek",
        "A seek is not taken while the process is paused: the cameras are held until it goes on",
        [] { return !sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE); });
    Fails(
        "sink_type_admits_seek",
        "A seek is not taken while the process is paused: the cameras are held until it goes on",
        [] { return !sink_type_admits_seek(NV_DS_SINK_RENDER_EGL, FALSE); });
    // A sink no seek runs under answers for itself, and says nothing of the pause.
    Silent("sink_type_admits_seek", [] {
      Expect(!sink_type_admits_seek(NV_DS_SINK_ENCODE_FILE, FALSE), "an archive's answer while the process is paused");
    });
    Expect(RunPause::OfTheRun().Process(false).ok() && !RunPause::OfTheRun().Paused(), "the process goes on");
    Silent("sink_type_admits_seek", [] {
      Expect(
          sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE) && sink_type_admits_seek(NV_DS_SINK_RENDER_EGL, FALSE),
          "a seek is taken once the process goes on");
    });
  }
  // Nor in a graph that prepares a stitching calibration (unit 30a): a pass and a graph that is made again
  // take none, whatever has come out of them; a graph that is kept takes none before its first picture, which
  // is its calibration's end, and one from then on. This reason has a line of its own too.
  {
    namespace calibration = hm::application::amd::calibration;
    namespace run = hm::application::amd::run;
    const char* const kCalibrates = "A seek is not taken in a graph that calibrates its stitching";
    // A run whose records are not said: its pictures are counted and nothing is printed.
    run::Begin({}, /*said=*/false);
    for (const calibration::Record record : {calibration::Record::kPrepares, calibration::Record::kKept}) {
      calibration::GraphBegan(record);
      Fails("sink_type_admits_seek", kCalibrates, [] { return !sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE); });
      Fails("sink_type_admits_seek", kCalibrates, [] { return !sink_type_admits_seek(NV_DS_SINK_RENDER_EGL, FALSE); });
      // A sink no seek runs under answers for itself, and says nothing of the calibration.
      Silent("sink_type_admits_seek", [] {
        Expect(!sink_type_admits_seek(NV_DS_SINK_ENCODE_FILE, FALSE), "an archive's answer in a graph that calibrates");
      });
    }
    run::PictureOut(0);
    Silent("sink_type_admits_seek", [] {
      Expect(
          sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE) && sink_type_admits_seek(NV_DS_SINK_RENDER_EGL, FALSE),
          "a graph that is kept takes a seek from its first picture on");
    });
    calibration::GraphBegan(calibration::Record::kPrepares);
    Fails("sink_type_admits_seek", kCalibrates, [] { return !sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE); });
    calibration::GraphBegan(calibration::Record::kPlays);
    run::Begin({});
    Silent("sink_type_admits_seek", [] {
      Expect(
          sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE) && sink_type_admits_seek(NV_DS_SINK_RENDER_EGL, FALSE),
          "a seek is taken in a graph that plays");
    });
  }
  // Nor in a player scan's graph (unit 31f), whatever has come out of it: a scan samples its recording in the
  // order of its frames and ends itself. This reason has a line of its own too.
  {
    namespace calibration = hm::application::amd::calibration;
    namespace run = hm::application::amd::run;
    const char* const kScans = "A seek is not taken in a player scan's graph";
    // A run whose records are not said: its pictures are counted and nothing is printed.
    run::Begin({}, /*said=*/false);
    calibration::GraphBegan(calibration::Record::kScans);
    for (int pictures = 0; pictures < 2; ++pictures) {
      Fails("sink_type_admits_seek", kScans, [] { return !sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE); });
      Fails("sink_type_admits_seek", kScans, [] { return !sink_type_admits_seek(NV_DS_SINK_RENDER_EGL, FALSE); });
      // A sink no seek runs under answers for itself, and says nothing of the scan.
      Silent("sink_type_admits_seek", [] {
        Expect(!sink_type_admits_seek(NV_DS_SINK_ENCODE_FILE, FALSE), "an archive's answer in a player scan's graph");
      });
      // And the same once a picture has come out of it.
      Silent("hm::application::amd::run::PictureOut", [&] { run::PictureOut(pictures); });
    }
    calibration::GraphBegan(calibration::Record::kPlays);
    run::Begin({});
    Silent("sink_type_admits_seek", [] {
      Expect(
          sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE) && sink_type_admits_seek(NV_DS_SINK_RENDER_EGL, FALSE),
          "a seek is taken again in a graph that plays");
    });
  }
  // Nor while the scoreboard's selection is pending (unit 30d, SelectionWatch.h): the first picture of a
  // launch that asks for its corners there is still owed, or the selector's page is open, which the
  // application says at the sources' seam. Each has a line of its own.
  {
    using hm::application::amd::SelectionWatch;
    namespace run = hm::application::amd::run;
    const char* const kOwed =
        "A seek is not taken before the first picture of a launch that asks for the scoreboard's corners there";
    const char* const kOpen =
        "A seek is not taken while the scoreboard's corners are being chosen: the selector is open";
    NvDsSrcParentBin sources{};
    // A run whose records are not said: its pictures are counted and nothing is printed.
    run::Begin({}, /*said=*/false);
    SelectionWatch::OfTheRun().Begin(true);
    Fails("sink_type_admits_seek", kOwed, [] { return !sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE); });
    Fails("sink_type_admits_seek", kOwed, [] { return !sink_type_admits_seek(NV_DS_SINK_RENDER_EGL, FALSE); });
    // A sink no seek runs under answers for itself, and says nothing of the selection.
    Silent("sink_type_admits_seek", [] {
      Expect(!sink_type_admits_seek(NV_DS_SINK_ENCODE_FILE, FALSE), "an archive's answer before the first picture");
    });
    // The page of that picture: the application says the operator's selection phase of the sources' bin.
    update_uri_playlist_operator_selection_phase(&sources, TRUE);
    Fails("sink_type_admits_seek", kOpen, [] { return !sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE); });
    Fails("sink_type_admits_seek", kOpen, [] { return !sink_type_admits_seek(NV_DS_SINK_RENDER_EGL, FALSE); });
    update_uri_playlist_operator_selection_phase(&sources, FALSE);
    Fails("sink_type_admits_seek", kOwed, [] { return !sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE); });
    run::PictureOut(0);
    Silent("sink_type_admits_seek", [] {
      Expect(
          sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE) && sink_type_admits_seek(NV_DS_SINK_RENDER_EGL, FALSE),
          "a seek is taken once the first picture is out");
    });
    // A page on request, in a run whose first picture is long out.
    update_uri_playlist_operator_selection_phase(&sources, TRUE);
    Fails("sink_type_admits_seek", kOpen, [] { return !sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE); });
    update_uri_playlist_operator_selection_phase(&sources, FALSE);
    // A seek's new run of pairs counts from nought: the first picture is not owed again.
    run::Sought({});
    Silent("sink_type_admits_seek", [] {
      Expect(sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE), "a seek behind a seek, before its picture is out");
    });
    // A launch that does not ask owes nothing, and neither does a pipeline that is gone.
    SelectionWatch::OfTheRun().Begin(true);
    SelectionWatch::OfTheRun().Forget();
    run::Begin({});
    Silent("sink_type_admits_seek", [] {
      Expect(
          sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE) && sink_type_admits_seek(NV_DS_SINK_RENDER_EGL, FALSE),
          "a seek is taken where no selection is pending");
    });
  }
  // Nor once the stream's end has reached an output of the run, which shows its run once: the application
  // takes a seek for as long as its pipeline plays, and the source ends its stream by itself. The run's seek
  // knows it by its parties (RunSeek.h), and this reason has a line of its own too.
  {
    using hm::application::amd::RunSeek;
    bool reached = true;
    RunSeek::Party output;
    output.ended = [&reached] { return reached; };
    const uint64_t joined = RunSeek::OfTheRun().Join(std::move(output));
    Fails(
        "sink_type_admits_seek",
        "A seek is not taken once the stream's end has reached an output: the run is ending",
        [] { return !sink_type_admits_seek(NV_DS_SINK_RENDER_EGL, FALSE); });
    Fails(
        "sink_type_admits_seek",
        "A seek is not taken once the stream's end has reached an output: the run is ending",
        [] { return !sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE); });
    Silent("sink_type_admits_seek", [] {
      Expect(!sink_type_admits_seek(NV_DS_SINK_ENCODE_FILE, FALSE), "an archive's answer behind the stream's end");
    });
    reached = false;
    Silent("sink_type_admits_seek", [] {
      Expect(
          sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE) && sink_type_admits_seek(NV_DS_SINK_RENDER_EGL, FALSE),
          "a seek is taken while the end has reached no output");
    });
    reached = true;
    RunSeek::OfTheRun().Leave(joined);
    Silent("sink_type_admits_seek", [] {
      Expect(
          sink_type_admits_seek(NV_DS_SINK_FAKE, FALSE) && sink_type_admits_seek(NV_DS_SINK_RENDER_EGL, FALSE),
          "and once the output that had it has left the run's seek");
    });
  }
  Says("start_webrtc_signaling_for_sink", "signaling for a browser's sink", [] {
    return !start_webrtc_signaling_for_sink(nullptr, nullptr);
  });
  // The encoder of an archive the configurator would write as H.264 (unit 26): the VA encoder of the
  // launch's device by its factory's name, and the sizes its element names. Asked with no stage's context
  // there is no launch to name a device, and asked of no element there are no sizes: nothing, and no word.
  Silent("hm::factories::H264ArchiveEncoder", [] {
    const char* name = hm::factories::H264ArchiveEncoder();
    Expect(name != nullptr && *name == '\0', "no stage's context: no encoder is named");
  });
  Silent("hm::query_encoder_dimensions", [] {
    Expect(
        !hm::query_encoder_dimensions(nullptr, true, 0) && !hm::query_encoder_dimensions(nullptr, false, 0),
        "no element: no sizes");
  });

  // The mask's bin is made from the configuration it is handed (unit 25): handed nothing it names itself,
  // and a configuration without the two ratios is refused by the first it lacks.
  Stops(
      "create_dsfieldmask_bin",
      "the field mask's bin",
      "INVALID_ARGUMENT: no configuration or no bin was handed to the builder",
      [] { return !create_dsfieldmask_bin(nullptr, nullptr); });
  {
    const auto mask = std::make_unique<NvDsDsFieldMaskConfig>();
    NvDsDsFieldMaskBin mask_bin;
    Stops(
        "create_dsfieldmask_bin",
        "the field mask's bin",
        "INVALID_ARGUMENT: pipeline.ds-fieldmask.properties.raise-bbox-center-by-height-ratio is not set",
        [&] { return !create_dsfieldmask_bin(mask.get(), &mask_bin) && !mask_bin.bin; });
  }
  Says("create_hmaudio_bin", "the audio's branches", [] {
    return !create_hmaudio_bin(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
  });
  // What the application asks of an instance's audio bin (unit 26). No AMD instance has one, and each
  // answers as the seam says for an instance without: nothing paces playback and nothing is appended,
  // there is nothing to reset and nothing to seek, and no branch takes a mute.
  Silent("hmaudio_bin_paced_outputs", [] {
    std::vector<GstElement*> devices, transports;
    NvDsHmAudioBin audio{};
    Expect(
        !hmaudio_bin_paced_outputs(nullptr, FALSE, &devices, &transports) &&
            !hmaudio_bin_paced_outputs(&audio, TRUE, &devices, &transports) && devices.empty() && transports.empty(),
        "nothing paces playback");
  });
  Silent("hmaudio_bin_reset_for_seek", [] {
    NvDsHmAudioBin audio{};
    Expect(hmaudio_bin_reset_for_seek(nullptr) && hmaudio_bin_reset_for_seek(&audio), "nothing to reset");
  });
  Silent("hmaudio_bin_seek_to_start", [] {
    NvDsHmAudioBin audio{};
    Expect(
        hmaudio_bin_seek_to_start(nullptr, 0) && hmaudio_bin_seek_to_start(&audio, 60'000'000'000), "nothing to seek");
  });
  Silent("hmaudio_bin_set_render_muted", [] {
    NvDsHmAudioBin audio{};
    Expect(
        hmaudio_bin_set_render_muted(nullptr, TRUE) == 0 && hmaudio_bin_set_render_muted(&audio, FALSE) == 0,
        "no branch takes a mute");
  });
}
} // namespace

int main() {
  StartupAndIdentity();
  ModelsPreviewAndGraph();
  Sources();
  SinksAndAudio();
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
