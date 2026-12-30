// What the start-up reads of a Program launch that has to do with a recording (RecordingLaunch.h): the
// structural file a line names, a replay and a camera planned over it, what the AMD launcher's resolver
// says a launch records for each kind of launch, a managed run's manifest, each refusal by its words, the
// one answer that is kept, model preparation's step for it, and what a line with the render sink is not
// played for.
//
// The game is this test's own, of files that hold nothing: no media is read, no recording is opened and no
// GPU is asked. Every reading is held to writing nothing below the test's tree.
// docs/gpu-backend-one-application-plan.md, units 31a and 31e.
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/program/AmdProgramAdmission.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"
#include "src/apps/hstream-cli/amd_sides/RecordingLaunch.h"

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

void Write(const fs::path& path, const YAML::Node& value) {
  std::ofstream output(path);
  output << value << '\n';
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

// What `call` writes to stderr while it runs.
std::string Said(const std::function<void()>& call) {
  std::fflush(stderr);
  FILE* file = std::tmpfile();
  const int saved = dup(fileno(stderr));
  dup2(fileno(file), fileno(stderr));
  call();
  std::fflush(stderr);
  dup2(saved, fileno(stderr));
  close(saved);
  std::string text;
  std::rewind(file);
  char buffer[4096];
  for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, file)) > 0;)
    text.append(buffer, count);
  std::fclose(file);
  return text;
}

hm::program::AmdPipelineOptions Launch(
    const std::vector<std::string>& options = {},
    const fs::path& overlay = {},
    bool required = false) {
  hm::program::AmdPipelineOptions launch{};
  launch.game = "game";
  launch.options = options;
  launch.settings_overlay = overlay.string();
  launch.require_telemetry_replay = required;
  return launch;
}

std::string Text(const std::optional<std::string>& refused) {
  return refused ? *refused : std::string("it is opened");
}

// The words of a line, as a program's arguments.
struct Line {
  std::vector<std::string> words;
  std::vector<char*> pointers;
  explicit Line(std::vector<std::string> given) : words(std::move(given)) {
    words.insert(words.begin(), "hstream-cli");
    for (std::string& word : words)
      pointers.push_back(word.data());
    pointers.push_back(nullptr);
  }
  int argc() {
    return static_cast<int>(words.size());
  }
  char** argv() {
    return pointers.data();
  }
};

std::string Joined(const std::vector<std::string>& words) {
  std::string text;
  for (const std::string& word : words)
    text += (text.empty() ? "" : "|") + word;
  return text;
}

constexpr char kLaunchers[] = "a Program launch the AMD launcher refuses: ";
constexpr char kManaged[] = "a managed run the AMD launcher refuses: ";
constexpr char kPlanned[] = "a camera planned over a recording: ";

void TestTheStructuralFile(const fs::path& root, const fs::path& configs) {
  const auto named = [](std::vector<std::string> words) {
    Line line(std::move(words));
    return Joined(amd::StructuralFilesNamed(line.argc(), line.argv()));
  };
  Expect(named({"-g", "game", "--enable-sinks=FAKE"}).empty(), "a line that names no structural file names none");
  Expect(named({"-g", "game", "-c", "a.yaml"}) == "a.yaml", "the letter before its value");
  Expect(named({"--cfg-file", "b.yaml", "-g", "game"}) == "b.yaml", "the long name before its value");
  Expect(named({"-g", "game", "--cfg-file=c.yaml"}) == "c.yaml", "the long name with its value");
  Expect(named({"--cfg-file="}) == "", "an empty value is a file named by nothing");
  {
    Line line({"--cfg-file="});
    Expect(amd::StructuralFilesNamed(line.argc(), line.argv()).size() == 1, "and it is one file all the same");
  }
  Expect(
      named({"-c", "a.yaml", "--cfg-file", "b.yaml", "--cfg-file=c.yaml"}) == "a.yaml|b.yaml|c.yaml",
      "every form counts, in the line's order");
  Expect(named({"-g", "game", "-c"}).empty(), "a letter with nothing after it names no file");
  Expect(named({"--cfg-files=x", "-cx", "--cfg", "x"}).empty(), "another word is not the option");
  {
    // The program's own name is no word of the line, whatever it is.
    Line line({"a.yaml"});
    line.words.front() = "-c";
    line.pointers.front() = line.words.front().data();
    Expect(amd::StructuralFilesNamed(line.argc(), line.argv()).empty(), "a program named as the letter names no file");
  }

  const fs::path application = configs / "ds_hockey_app_config.yaml";
  const auto read = [](const std::vector<std::string>& files) { return amd::StructuralFileNotRead(files); };
  const auto another = [](const std::string& file) {
    return "a structural file of the launch's own (--cfg-file " + file +
        "): the one application for AMD reads the bundled ds_hockey_app_config.yaml alone";
  };
  Expect(!read({}), "a line that names none is opened for it");
  Expect(!read({application.string()}), "the one file, by its whole name: " + Text(read({application.string()})));
  // The same file by a name that starts where the process stands.
  const fs::path before = fs::current_path();
  fs::current_path(root);
  const std::string relative = "configs/ds_hockey_app_config.yaml";
  Expect(!read({relative}), "the one file, named from where the process stands: " + Text(read({relative})));
  fs::current_path(configs);
  Expect(!read({"ds_hockey_app_config.yaml"}), "and from its own directory");
  fs::current_path(before);
  // Through a directory that is a link to the configuration's: the same file in the same directory.
  const fs::path linked = root / "configs-link";
  fs::create_directory_symlink(configs, linked);
  Expect(!read({(linked / "ds_hockey_app_config.yaml").string()}), "the one file through a link to its directory");
  // The same file from another directory is another launch: its references are read from beside it.
  const fs::path elsewhere = root / "elsewhere";
  fs::create_directories(elsewhere);
  const fs::path link = elsewhere / "ds_hockey_app_config.yaml";
  fs::create_symlink(application, link);
  Expect(
      read({link.string()}) == another(link.string()),
      "a link to the file from elsewhere: " + Text(read({link.string()})));
  const fs::path hard = elsewhere / "hard.yaml";
  fs::create_hard_link(application, hard);
  Expect(read({hard.string()}) == another(hard.string()), "a second name of the file elsewhere");
  const fs::path copy = configs / "copy.yaml";
  fs::copy_file(application, copy);
  Expect(read({copy.string()}) == another(copy.string()), "a copy of the file beside it is another file");
  Expect(read({(configs / "baseline.yaml").string()}) == another((configs / "baseline.yaml").string()), "another file");
  Expect(read({(root / "none.yaml").string()}) == another((root / "none.yaml").string()), "a file that is not there");
  Expect(read({""}) == another(""), "a file named by nothing");
  Expect(
      read({application.string(), application.string()}) ==
          "a launch of 2 structural files (--cfg-file): the one application for AMD reads one, the bundled "
          "ds_hockey_app_config.yaml",
      "two files, the one file twice among them: " + Text(read({application.string(), application.string()})));
  Expect(Text(read({"a", "b", "c"})).rfind("a launch of 3 structural files", 0) == 0, "and three");
  // Where the configuration's directory is not there, no file is the one.
  const fs::path nowhere = root / "no-configs";
  fs::create_directories(nowhere);
  setenv("HM_CONFIG_ROOT", nowhere.c_str(), 1);
  Expect(read({application.string()}) == another(application.string()), "no configuration, no such file");
  setenv("HM_CONFIG_ROOT", configs.c_str(), 1);
  for (const fs::path& made : {link, hard, copy})
    fs::remove(made);
  fs::remove(linked);
  fs::remove_all(elsewhere);
  fs::remove_all(nowhere);
}

// A resolved launch of the test's game with these options and this overlay; the test stops where the
// game does not resolve.
amd::ProgramLaunch Resolved(const std::vector<std::string>& options = {}, const fs::path& overlay = {}) {
  const auto launch = amd::ResolveProgramLaunch(Launch(options, overlay));
  if (!launch.ok()) {
    std::cout << "FAILED: the test's game resolves: " << launch.status().ToString() << std::endl;
    std::exit(1);
  }
  return *launch;
}

const std::vector<std::string> kTracks = {
    "telemetry.reuse.mode=tracks",
    "telemetry.reuse.database=game_telemetry-1.db",
    "telemetry.reuse.run_id=run"};
const std::vector<std::string> kDetections = {
    "telemetry.reuse.mode=detections",
    "telemetry.reuse.database=game_telemetry-1.db",
    "telemetry.reuse.run_id=run"};
const char kPlan[] = "rink.camera.look_ahead.enabled=true";

std::vector<std::string> With(std::vector<std::string> options, const std::vector<std::string>& more) {
  options.insert(options.end(), more.begin(), more.end());
  return options;
}

void TestAReplayAndAPlan(const fs::path& root) {
  const auto same = [](const amd::ProgramLaunch& launch, const amd::RecordedLaunch& recorded) {
    return YAML::Dump(recorded.admitted.values) == YAML::Dump(launch.configuration.values) &&
        recorded.admitted.ranks == launch.configuration.ranks &&
        recorded.admitted.layers.size() == launch.configuration.layers.size();
  };
  const std::string before = Listing(root);
  {
    const auto launch = Resolved();
    const auto recorded = amd::AsRecordingsArePlayed(launch);
    Expect(!recorded.refused, "a launch that replays nothing is played: " + Text(recorded.refused));
    Expect(same(launch, recorded), "and the admission is asked about the launch itself");
  }
  for (const auto& replay : {kTracks, kDetections}) {
    const auto launch = Resolved(replay);
    const auto recorded = amd::AsRecordingsArePlayed(launch);
    Expect(!recorded.refused, replay.front() + ": a replay is played: " + Text(recorded.refused));
    Expect(same(launch, recorded), replay.front() + ": and the admission is asked about the launch itself");
    Expect(!amd::ProgramLaunchNotPlayed(launch), replay.front() + ": Program's reading plays it");
    Expect(!amd::ProgramLaunchNotPlayed(launch, true), replay.front() + ": into archives too");
  }
  // A selection that does not read, in the reader's words.
  {
    const auto recorded = amd::AsRecordingsArePlayed(Resolved({"telemetry.reuse.mode=sometimes"}));
    Expect(
        recorded.refused == std::string(kLaunchers) + "Telemetry replay: unknown reuse mode: sometimes",
        "a mode that is none: " + Text(recorded.refused));
    const auto unnamed =
        amd::AsRecordingsArePlayed(Resolved({"telemetry.reuse.mode=tracks", "telemetry.reuse.run_id=run"}));
    Expect(
        unnamed.refused == std::string(kLaunchers) + "Telemetry replay: select a historical database",
        "a run of no database: " + Text(unnamed.refused));
    const auto latest = amd::AsRecordingsArePlayed(Resolved({"telemetry.reuse.mode=tracks"}));
    Expect(!latest.refused, "the latest recording, which the application finds behind the claim, is played");
  }
  // A planned camera: the one thing the application plays that the launcher's admission refuses.
  {
    const auto launch = Resolved(With(kTracks, {kPlan}));
    const auto recorded = amd::AsRecordingsArePlayed(launch);
    Expect(!recorded.refused, "a camera planned over replayed tracks is played: " + Text(recorded.refused));
    const auto asked = hm::get_node(recorded.admitted.values, "rink.camera.look_ahead.enabled");
    const auto own = hm::get_node(launch.configuration.values, "rink.camera.look_ahead.enabled");
    Expect(asked && asked->as<bool>() == false, "the admission is asked about the launch without the key");
    Expect(own && own->as<bool>() == true, "and the launch itself keeps it");
    const absl::Status launchers =
        hm::program::ValidateAmdProgramAdmission(launch.configuration, true, true, true, true, true);
    Expect(
        launchers.message() ==
            "AMD Program does not yet support the look-ahead camera; disable rink.camera.look_ahead.enabled",
        "the launcher's admission refuses the launch as it is: " + launchers.ToString());
    Expect(
        hm::program::ValidateAmdProgramAdmission(recorded.admitted, true, true, true, true, true).ok(),
        "and admits it without the key");
    Expect(
        !amd::ProgramLaunchNotPlayed(launch),
        "Program's reading plays it: " + Text(amd::ProgramLaunchNotPlayed(launch)));
    // Everything else of the launch is asked as it is: a second thing the admission refuses still refuses it.
    const auto drawn = amd::ProgramLaunchNotPlayed(Resolved(With(kTracks, {kPlan, "pipeline.osd.enable=1"})));
    Expect(
        Text(drawn).rfind(
            "what the AMD launcher's admission refuses: AMD Program does not yet support DeepStream OSD", 0) == 0,
        "a planned launch the admission refuses for something else: " + Text(drawn));
  }
  const std::string needs_tracks = std::string(kPlanned) +
      "rink.camera.look_ahead.enabled plans the camera over a recorded run: record the game's telemetry, "
      "then set telemetry.reuse.mode to tracks and select that recording";
  for (const auto& replay : {std::vector<std::string>{}, kDetections}) {
    const auto launch = Resolved(With(replay, {kPlan}));
    const auto recorded = amd::AsRecordingsArePlayed(launch);
    const std::string told = replay.empty() ? "no replay" : "a replay of detections";
    Expect(
        recorded.refused == needs_tracks,
        "a plan over " + told + " is refused in the shared words: " + Text(recorded.refused));
    Expect(
        amd::ProgramLaunchNotPlayed(launch) == needs_tracks,
        "and by Program's reading, before the admission's refusal");
  }
  {
    const auto framed = amd::AsRecordingsArePlayed(
        Resolved(With(kTracks, {kPlan, "pipeline.ds-playtracker.private-properties.rink-camera-enable=1"})));
    Expect(
        framed.refused ==
            std::string(kPlanned) +
                "The look-ahead camera and rink-aware framing both decide the Program frame: turn one of them off",
        "a plan beside rink framing: " + Text(framed.refused));
    // The typed string holds a `=`, which an option's value cannot: an overlay names it.
    const fs::path typed_settings = root / "typed.yaml";
    Write(typed_settings, YAML::Load("pipeline: {ds-playtracker: {properties: {plugin-private-config: \"draw=1\"}}}"));
    const auto typed = amd::AsRecordingsArePlayed(Resolved(With(kTracks, {kPlan}), typed_settings));
    fs::remove(typed_settings);
    Expect(
        Text(typed.refused)
                .rfind(std::string(kPlanned) + "pipeline.ds-playtracker.properties.plugin-private-config", 0) == 0,
        "a plan beside the play tracker's typed settings: " + Text(typed.refused));
    const auto no_switch =
        amd::AsRecordingsArePlayed(Resolved(With(kTracks, {"rink.camera.look_ahead.enabled=perhaps"})));
    Expect(
        Text(no_switch.refused).rfind(kPlanned, 0) == 0 &&
            Text(no_switch.refused).find("rink.camera.look_ahead.enabled") != std::string::npos,
        "a key that is no switch is named: " + Text(no_switch.refused));
    const auto off = amd::AsRecordingsArePlayed(Resolved(With(kTracks, {"rink.camera.look_ahead.enabled=false"})));
    Expect(!off.refused, "the key switched off asks for nothing");
  }
  Expect(Listing(root) == before, "none of those readings wrote anything");
}

void TestWhatALaunchRecords(const fs::path& root) {
  const std::string directory = (root / "recordings").string();
  const std::string named = "pipeline.ds-playtracker.private-properties.telemetry-db-dir=" + directory;
  const std::string off = "hstream_ui.job.capture_telemetry=false";
  const std::string on = "hstream_ui.job.capture_telemetry=true";
  const auto recorded = [&](const std::vector<std::string>& options) {
    const auto recording = amd::LaunchersRecording(Resolved(options), "game");
    return recording.ok() ? recording->directory.string() : "refused: " + std::string(recording.status().message());
  };
  for (const char* name : {"HSTREAM_JOB_MANIFEST", "HSTREAM_UI_PARENT_PID", "HSTREAM_UI_PREVIEW_OVERLAYS"})
    unsetenv(name);
  const std::string before = Listing(root);
  // A launch of neither kind records where its line names a directory, whatever the job's choice.
  Expect(recorded({}).empty(), "a launch that names no directory records nothing");
  Expect(recorded({named}) == directory, "a launch records into the directory it names");
  Expect(recorded({named, off}) == directory, "and reads no switch");
  // Another supervisor sets the parent's number alone.
  setenv("HSTREAM_UI_PARENT_PID", "1", 1);
  Expect(recorded({named, off}) == directory, "under a supervisor that is no desktop too");
  // A desktop's launch: its own layer's choice switches a named directory off.
  setenv("HSTREAM_UI_PREVIEW_OVERLAYS", "", 1);
  Expect(recorded({named, off}).empty(), "a desktop's launch that switches its recording off records nothing");
  Expect(recorded({named, on}) == directory, "one that switches it on records");
  Expect(recorded({named}) == directory, "and one that says nothing of it records");
  Expect(
      recorded({named, "hstream_ui.job.capture_telemetry=later"}).rfind("refused: Invalid boolean config value", 0) ==
          0,
      "a choice that is no switch is the resolver's to refuse: " +
          recorded({named, "hstream_ui.job.capture_telemetry=later"}));
  unsetenv("HSTREAM_UI_PARENT_PID");
  Expect(recorded({named, off}) == directory, "the overlay selection alone makes no desktop's launch");
  unsetenv("HSTREAM_UI_PREVIEW_OVERLAYS");
  Expect(Listing(root) == before, "none of those readings wrote anything");
}

void TestAManifest(const fs::path& root) {
  const fs::path manifest = root / "run.yaml";
  const auto alone = [&](const std::string& text) {
    std::ofstream(manifest) << text;
    const auto read = amd::ManifestIsForTelemetryAlone(manifest);
    return read.ok() ? std::string(*read ? "alone" : "not alone") : "refused: " + std::string(read.status().message());
  };
  Expect(alone("state: running\ntelemetry_only: true\n") == "alone", "a manifest for the telemetry alone");
  Expect(alone("state: running\ntelemetry_only: false\n") == "not alone", "one that is not");
  Expect(alone("state: running\ntelemetry_required: true\n") == "not alone", "one that does not say");
  Expect(
      alone("state: created\ntelemetry_only: true\n") == "refused: Managed pipeline requires a running manifest",
      "a manifest that is not running, in the publication's words");
  Expect(alone("telemetry_only: true\n").rfind("refused: Managed pipeline requires", 0) == 0, "one without a state");
  Expect(alone("state: [running]\n").rfind("refused: Managed pipeline requires", 0) == 0, "one whose state is no text");
  Expect(alone("- running\n").rfind("refused: The run's manifest is no map", 0) == 0, "one that is no map");
  Expect(
      alone("state: running\ntelemetry_only: [a\n").rfind("refused: The run's manifest does not read", 0) == 0,
      "one that is no YAML");
  Expect(
      alone("state: running\ntelemetry_only: sometimes\n") == "not alone",
      "one whose mark is no switch is read as the publication reads it");
  // The most that is read of a manifest: 4 MiB. One of that size reads; one byte more does not.
  const std::string running = "state: running\ntelemetry_only: true\n#";
  const size_t most = 4u * 1024u * 1024u;
  Expect(
      alone(running + std::string(most - running.size() - 1, 'x') + "\n") == "alone",
      "a manifest of the most that is read");
  Expect(
      alone(running + std::string(most - running.size(), 'x') + "\n").rfind("refused: ", 0) == 0,
      "a manifest of one byte more is not read");
  fs::remove(manifest);
  Expect(!amd::ManifestIsForTelemetryAlone(manifest).ok(), "a manifest that is not there does not read");
  std::ofstream(root / "real.yaml") << "state: running\ntelemetry_only: true\n";
  fs::create_symlink(root / "real.yaml", manifest);
  Expect(!amd::ManifestIsForTelemetryAlone(manifest).ok(), "nor one that is a link");
  fs::remove(manifest);
  fs::remove(root / "real.yaml");
}

void TestALaunch(const fs::path& root) {
  const std::string directory = (root / "recordings").string();
  const std::string named = "pipeline.ds-playtracker.private-properties.telemetry-db-dir=" + directory;
  const std::string off = "hstream_ui.job.capture_telemetry=false";
  const fs::path manifest = root / "work" / "run.yaml";
  const auto say = [&](const std::vector<std::string>& options, bool archives = false, bool required = false) {
    return amd::RecordingLaunchNotPlayed(Resolved(options), Launch(options, {}, required), archives);
  };
  for (const char* name : {"HSTREAM_JOB_MANIFEST", "HSTREAM_UI_PARENT_PID", "HSTREAM_UI_PREVIEW_OVERLAYS"})
    unsetenv(name);
  const std::string before = Listing(root);

  // A replay the line requires.
  Expect(
      say({}, false, true) ==
          std::string(kLaunchers) + "Historical telemetry was required but no reuse mode was selected",
      "a required replay that no setting selects, in the launcher's words: " + Text(say({}, false, true)));
  Expect(!say(kTracks, false, true), "a required replay of tracks is opened");
  Expect(!say(kDetections, true, true), "and one of detections, into archives too");
  Expect(!say(kTracks), "a replay nobody requires is opened as well");
  Expect(
      say({"telemetry.reuse.mode=sometimes"}) ==
          std::string(kLaunchers) + "Telemetry replay: unknown reuse mode: sometimes",
      "a selection that does not read");

  // What the launch records, with no managed run: opened, and what the launcher records nothing of is kept.
  Expect(!say({named}) && !amd::RecordingSwitchedOff(), "a launch that records into a directory is opened as it is");
  Expect(!say({}) && amd::RecordingSwitchedOff(), "a launch that names none records nothing");
  Expect(!say({named}) && !amd::RecordingSwitchedOff(), "and the answer is the last launch's");
  setenv("HSTREAM_UI_PARENT_PID", "1", 1);
  setenv("HSTREAM_UI_PREVIEW_OVERLAYS", "", 1);
  Expect(
      !say({named, off}) && amd::RecordingSwitchedOff(),
      "a desktop's launch that switches its recording off is kept as one");
  // Why the launcher records nothing is kept with it: the step names the key where the launch's own layer
  // is the reason, and only there.
  const auto step_says = [] {
    YAML::Node document = YAML::Load("ds-playtracker: {private-properties: {telemetry-db-dir: /named}}");
    return Said([&] { amd::DropSwitchedOffRecording(document); });
  };
  const std::string by_the_key =
      "AMD session: this launch records no telemetry, as its own settings say "
      "(hstream_ui.job.capture_telemetry): the directory /named is not written.\n";
  const std::string by_no_key = "AMD session: this launch records no telemetry: the directory /named is not written.\n";
  Expect(step_says() == by_the_key, "and its own layer is kept as the reason: " + step_says());
  Expect(!say({}) && amd::RecordingSwitchedOff(), "a desktop's launch that names no directory records nothing");
  Expect(step_says() == by_no_key, "and no key is the reason for that: " + step_says());
  Expect(
      !say({off}) && amd::RecordingSwitchedOff() && step_says() == by_no_key,
      "nor for one that switches off what it would not record anyway: " + step_says());
  // A directory the resolver would refuse of a launch of neither kind is switched off by the layer all the same.
  Expect(
      !say({"pipeline.ds-playtracker.private-properties.telemetry-db-dir=a;b", off}) && amd::RecordingSwitchedOff() &&
          step_says() == by_the_key,
      "a desktop's launch that switches off a directory its settings cannot hold: " + step_says());
  // A launch that is refused keeps nothing, of itself or of the launch read before it.
  Expect(
      Text(say({named, "hstream_ui.job.capture_telemetry=later"}))
                  .rfind(std::string(kLaunchers) + "Invalid boolean config value", 0) == 0 &&
          !amd::RecordingSwitchedOff(),
      "what the launcher's resolver refuses is refused in its words, and nothing is kept");
  Expect(!say({named, off}) && amd::RecordingSwitchedOff(), "switched off once more");
  Expect(
      say({named, off}, false, true).has_value() && !amd::RecordingSwitchedOff(),
      "nor is anything kept of a launch whose required replay nobody selects");
  Expect(!say({named, off}) && amd::RecordingSwitchedOff(), "and once more");
  Expect(!say({named}) && !amd::RecordingSwitchedOff(), "a desktop's launch that records is not");
  unsetenv("HSTREAM_UI_PARENT_PID");
  unsetenv("HSTREAM_UI_PREVIEW_OVERLAYS");
  Expect(!say({named, off}) && !amd::RecordingSwitchedOff(), "outside a desktop the switch is not read");
  Expect(
      !say({}) && amd::RecordingSwitchedOff() && step_says() == by_no_key,
      "and a launch of neither kind that names no directory has no key for its reason: " + step_says());
  // A null is a layer's to give: an option's value is a text. An overlay names it here.
  const fs::path nulled = root / "nulled.yaml";
  const auto with_overlay = [&](const std::string& text, bool archives = false) {
    Write(nulled, YAML::Load(text));
    const auto said = amd::RecordingLaunchNotPlayed(Resolved({}, nulled), Launch({}, nulled), archives);
    fs::remove(nulled);
    return said;
  };
  for (const char* key : {"telemetry-db-dir", "telemetry_db_dir", "telemetry-csv-dir", "telemetry_csv_dir"}) {
    const auto null = with_overlay(std::string("pipeline: {ds-playtracker: {private-properties: {") + key + ": ~}}}");
    Expect(
        null ==
            std::string("a telemetry directory set to null (pipeline.ds-playtracker.private-properties.") + key +
                "): the AMD launcher takes it for unset, and the application for a directory of the null's name",
        std::string(key) + " set to null is refused by its name: " + Text(null));
  }
  Expect(
      !with_overlay("pipeline: {ds-playtracker: {private-properties: {telemetry-game-id: ~}}}"),
      "another setting of the play tracker's that is null is no directory");
  {
    // A document that has no pipeline has no directory either.
    amd::ProgramLaunch bare = Resolved();
    Expect(bare.configuration.values.remove("pipeline"), "the launch's document, without its pipeline");
    const auto said = amd::RecordingLaunchNotPlayed(bare, Launch({}), false);
    Expect(!said, "a document without a pipeline names none: " + Text(said));
  }
  Expect(
      !say({"pipeline.ds-playtracker.private-properties.telemetry-db-dir=null"}),
      "an option's `null` is a directory of that name, which both programs write");
  Expect(
      Text(say({"pipeline.ds-playtracker.private-properties.telemetry-db-dir=a;b"}))
              .rfind(std::string(kLaunchers) + "The telemetry directory cannot contain", 0) == 0,
      "a directory the play tracker's settings cannot hold");

  // A managed run: the manifest's kind against the line's sinks, and whether the run records.
  Expect(Listing(root) == before, "none of the readings so far wrote anything");
  fs::create_directories(manifest.parent_path());
  setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
  const std::string unread = "a managed run whose manifest does not read (HSTREAM_JOB_MANIFEST): ";
  Expect(Text(say({})).rfind(unread, 0) == 0, "a manifest that is not there: " + Text(say({})));
  std::ofstream(manifest) << "state: running\ntelemetry_only: true\ngame_dir: " << (root / "games" / "game").string()
                          << "\n";
  Expect(
      !say({}) && !amd::RecordingSwitchedOff(),
      "a run for the telemetry alone that records is opened: " + Text(say({})));
  Expect(!say({named}), "into a directory its line names, too");
  // A managed run that replays a recording is opened as one that replays none is: by its manifest's kind.
  Expect(!say(kTracks), "a run for the telemetry alone that replays a recording's tracks: " + Text(say(kTracks)));
  Expect(!say(kDetections, false, true), "or its detections, required or not");
  Expect(
      say({}, true) == std::string(kManaged) + "Telemetry-only publication cannot start a video archive",
      "the same run with an archive on its line: " + Text(say({}, true)));
  Expect(
      say({off}) == std::string(kManaged) + "Publication requires telemetry capture",
      "a run for the telemetry alone whose job records none: " + Text(say({off})));
  Expect(
      say({"telemetry.enabled=false"}) == std::string(kManaged) + "Publication requires telemetry capture",
      "or whose telemetry is switched off");
  Expect(
      with_overlay("telemetry: {enabled: ~}") ==
          std::string(kLaunchers) + "Effective baseline requires telemetry.enabled",
      "a managed run without the switch is the launcher's to refuse: " + Text(with_overlay("telemetry: {enabled: ~}")));
  std::ofstream(manifest) << "state: running\ntelemetry_only: false\n";
  Expect(
      say({}) == std::string(kManaged) + "Archive publication requires a video sink",
      "a run that is not for the telemetry alone, with no archive on its line: " + Text(say({})));
  Expect(!say({}, true), "with archives it is the run unit 26 opened");
  Expect(!say(kTracks, true), "and with a replay into its archives: " + Text(say(kTracks, true)));
  Expect(!say(With(kTracks, {kPlan}), true), "with a camera planned over the replayed tracks, too");
  Expect(
      say(kTracks) == std::string(kManaged) + "Archive publication requires a video sink",
      "a replay changes nothing of what the publication refuses");
  Expect(!say({off}, true), "whether or not it records");
  std::ofstream(manifest) << "state: encoded\ntelemetry_only: true\n";
  Expect(
      say({}) == std::string(kManaged) + "Managed pipeline requires a running manifest",
      "a manifest that is not running: " + Text(say({})));
  std::ofstream(manifest) << "state: running\ntelemetry_only: true\n";
  Expect(
      say({}, false, true) ==
          std::string(kLaunchers) + "Historical telemetry was required but no reuse mode was selected",
      "a required replay is asked before the manifest");
  const std::string first = "state: running\ntelemetry_only: true\n";
  std::ofstream(manifest) << first;
  const std::string with_manifest = Listing(root);
  Expect(!say({}) && !say({named}), "the first manifest again");
  Expect(Listing(root) == with_manifest, "and no reading of a managed run wrote anything");
  {
    // Nothing is made before the claim. The launcher's resolver makes a game's state directory for a managed
    // run that captures into a directory inside the game: a game without one is not asked about.
    const fs::path stateless = root / "stateless";
    amd::ProgramLaunch launch = Resolved(
        {"pipeline.ds-playtracker.private-properties.telemetry-db-dir=" + (stateless / "recordings").string()});
    launch.game = stateless;
    fs::create_directories(stateless);
    const std::string held = Listing(root);
    const std::string none = "a managed run of a game that has no state directory";
    const auto recording = amd::LaunchersRecording(launch, "game");
    Expect(
        absl::IsFailedPrecondition(recording.status()) && recording.status().message() == none,
        "a managed run of a game without its state directory is not asked about: " + recording.status().ToString());
    const auto said = amd::RecordingLaunchNotPlayed(launch, Launch({}), false);
    Expect(
        said == none + " (" + (stateless / "_hockeymon").string() + ")",
        "and is refused by name, with the directory: " + Text(said));
    Expect(Listing(root) == held, "no state directory is made for it");
    // A launch that is no managed run is asked about whatever stands in its game: nothing is confined for it.
    unsetenv("HSTREAM_JOB_MANIFEST");
    const auto unmanaged = amd::LaunchersRecording(launch, "game");
    Expect(
        unmanaged.ok() && unmanaged->directory == stateless / "recordings",
        "the same launch with no manifest is asked about, state directory or none: " + unmanaged.status().ToString());
    Expect(Listing(root) == held, "and nothing is made for that either");
    setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
    // With its state directory the same run is asked about, and the launcher's confinement makes nothing.
    fs::create_directories(stateless / "_hockeymon");
    const std::string stands = Listing(root);
    const auto asked = amd::LaunchersRecording(launch, "game");
    Expect(
        asked.ok() && asked->directory == stateless / "_hockeymon" / "work" / "recordings",
        "with its state directory the run is asked about, and its directory confined: " + asked.status().ToString());
    Expect(!amd::RecordingLaunchNotPlayed(launch, Launch({}), false), "and opened");
    Expect(Listing(root) == stands, "with nothing made");
    fs::remove_all(stateless);
  }
  // A manifest's name that is empty names no managed run, as the launcher and the publication read it.
  setenv("HSTREAM_JOB_MANIFEST", "", 1);
  Expect(
      !say({named}) && !amd::RecordingSwitchedOff(),
      "an empty name of a manifest: the launch records as its line says");
  Expect(
      !say({}) && amd::RecordingSwitchedOff(), "and one that names no directory records nothing, as with no manifest");
  Expect(!say({}, true), "nor is anything asked of its sinks");
  Expect(Listing(root) == with_manifest, "and nothing is written for it");
  unsetenv("HSTREAM_JOB_MANIFEST");
  fs::remove_all(manifest.parent_path());
  amd::KeepRecordingSwitchedOff(false);
}

// What a line with the render sink is not played for of a recording (unit 31e): nothing where the preview
// stands alone or beside archives, and each kind by its name where the sink that discards stands beside it.
void TestBesideAPreview(const fs::path& root) {
  const std::string directory = (root / "recordings").string();
  const std::string named = "pipeline.ds-playtracker.private-properties.telemetry-db-dir=" + directory;
  const std::string off = "hstream_ui.job.capture_telemetry=false";
  const fs::path manifest = root / "work" / "run.yaml";
  const std::string beside = "a preview and the sink that discards ";
  const std::string replayed = beside + "beside a recording's replay (telemetry.reuse.mode with RENDER and FAKE)";
  const std::string managed = beside + "in a managed run (HSTREAM_JOB_MANIFEST with RENDER and FAKE)";
  const std::string recorded =
      beside + "beside a recording the launch names (a telemetry directory with RENDER and FAKE)";
  const auto say = [&](const std::vector<std::string>& options, bool discards, const fs::path& overlay = {}) {
    return amd::RecordingNotPlayedBesideAPreview(Resolved(options, overlay), discards);
  };
  for (const char* name : {"HSTREAM_JOB_MANIFEST", "HSTREAM_UI_PARENT_PID", "HSTREAM_UI_PREVIEW_OVERLAYS"})
    unsetenv(name);
  const std::string before = Listing(root);

  // A preview alone or beside archives: what a line without it plays of a recording is played.
  const std::vector<std::pair<std::vector<std::string>, std::string>> kinds{
      {kTracks, "a replay of a recording's tracks"},
      {kDetections, "a replay of its detections"},
      {With(kTracks, {kPlan}), "a camera planned over replayed tracks"},
      {{named}, "a recording the launch makes"},
      {{named, off}, "a recording of a launch of neither kind, whatever its job's choice"}};
  Expect(!say({}, false), "a preview of a launch that asks nothing of a recording: " + Text(say({}, false)));
  for (const auto& [options, what] : kinds)
    Expect(
        !say(options, false), "beside a preview alone or beside archives, " + what + ": " + Text(say(options, false)));

  // A preview and the sink that discards: nothing where the launch asks nothing of a recording, and each
  // kind by its name.
  Expect(!say({}, true), "a preview and the sink that discards, with nothing of a recording: " + Text(say({}, true)));
  Expect(say(kTracks, true) == replayed, "a replay of tracks there: " + Text(say(kTracks, true)));
  Expect(say(kDetections, true) == replayed, "a replay of detections there: " + Text(say(kDetections, true)));
  Expect(
      say(With(kTracks, {kPlan}), true) == replayed,
      "a planned camera there, by its replay: " + Text(say(With(kTracks, {kPlan}), true)));
  Expect(say({named}, true) == recorded, "a recording the launch makes there: " + Text(say({named}, true)));
  Expect(say({named, off}, true) == recorded, "whatever its job's choice says: " + Text(say({named, off}, true)));
  // A replay comes before a directory: the first of the two is the one named.
  Expect(say(With(kTracks, {named}), true) == replayed, "a replay that also records, by its replay");
  // A selection that does not read is the reader's to refuse, where anything is read at all.
  Expect(
      say({"telemetry.reuse.mode=sometimes"}, true) ==
          std::string(kLaunchers) + "Telemetry replay: unknown reuse mode: sometimes",
      "a selection that does not read, beside the sink that discards: " +
          Text(say({"telemetry.reuse.mode=sometimes"}, true)));
  Expect(!say({"telemetry.reuse.mode=sometimes"}, false), "and nothing is read for a preview alone");
  // A directory of no name is none.
  Expect(
      !say({"pipeline.ds-playtracker.private-properties.telemetry-db-dir="}, true),
      "a directory of no name is no recording");
  // Nor is another of the play tracker's private settings, whatever text it holds.
  Expect(
      !say({"pipeline.ds-playtracker.private-properties.telemetry-game-id=game"}, true),
      "a private setting that names no directory is no recording");
  // Private settings that are no map, in a section or a pipeline that is none, name no directory.
  for (const char* path : {"private-properties", "ds-playtracker", "pipeline"}) {
    amd::ProgramLaunch launch = Resolved();
    YAML::Node pipeline = launch.configuration.values["pipeline"];
    if (std::string(path) == "pipeline")
      launch.configuration.values["pipeline"] = "a text";
    else if (std::string(path) == "ds-playtracker")
      pipeline["ds-playtracker"] = "a text";
    else
      pipeline["ds-playtracker"]["private-properties"] = "a text";
    Expect(
        !amd::RecordingNotPlayedBesideAPreview(launch, true),
        std::string(path) +
            " that is no map names no directory: " + Text(amd::RecordingNotPlayedBesideAPreview(launch, true)));
  }

  // A desktop's launch whose own layer switches its recording off records nothing: played beside a preview
  // alone, and refused beside the sink that discards for the directory its settings name, which the
  // launcher's answer no longer holds. A directory the game's settings hold is such a one.
  setenv("HSTREAM_UI_PARENT_PID", "1", 1);
  setenv("HSTREAM_UI_PREVIEW_OVERLAYS", "", 1);
  {
    const auto launchers = amd::LaunchersRecording(Resolved({named, off}), "game");
    Expect(launchers.ok() && launchers->directory.empty(), "a desktop's launch that switches its recording off");
  }
  Expect(!say({named, off}, false), "is played beside a preview alone: " + Text(say({named, off}, false)));
  Expect(
      say({named, off}, true) == recorded,
      "and refused beside the sink that discards: " + Text(say({named, off}, true)));
  for (const char* key : {"telemetry-db-dir", "telemetry_db_dir", "telemetry-csv-dir", "telemetry_csv_dir"}) {
    const fs::path saved = root / "saved-directory.yaml";
    Write(saved, YAML::Load(std::string("pipeline: {ds-playtracker: {private-properties: {") + key + ": /saved}}}"));
    Expect(
        say({off}, true, saved) == recorded,
        std::string(key) + ": a directory a layer of settings holds, switched off: " + Text(say({off}, true, saved)));
    Expect(!say({off}, false, saved), std::string(key) + ": and played beside a preview alone");
    fs::remove(saved);
  }
  Expect(!say({off}, true), "a desktop's launch that names no directory is played there: " + Text(say({off}, true)));
  Expect(say({named}, true) == recorded, "one that records is refused there");
  // What the launcher's resolver refuses of a launch is RecordingLaunchNotPlayed's to say, which is asked
  // first: this names the directory.
  Expect(
      say({named, "hstream_ui.job.capture_telemetry=later"}, true) == recorded,
      "a job's choice that is no switch: " + Text(say({named, "hstream_ui.job.capture_telemetry=later"}, true)));
  // Two keys name one directory, and the launcher records into the later one's: where that is of no name it
  // records nothing, and the launch still names a directory.
  {
    const fs::path two = root / "two-directories.yaml";
    std::ofstream(two) << "pipeline: {ds-playtracker: {private-properties: {telemetry-db-dir: /first, "
                          "telemetry_csv_dir: \"\"}}}\n";
    const auto launchers = amd::LaunchersRecording(Resolved({}, two), "game");
    Expect(
        launchers.ok() && launchers->directory.empty(), "two keys, the later of no name: the launcher records nothing");
    Expect(say({}, true, two) == recorded, "and the line is refused for the directory the first names");
    fs::remove(two);
  }
  unsetenv("HSTREAM_UI_PARENT_PID");
  unsetenv("HSTREAM_UI_PREVIEW_OVERLAYS");
  Expect(Listing(root) == before, "none of the readings so far wrote anything");

  // A managed run, where the variable names a manifest: played beside a preview alone, whatever its kind
  // (the kind against the line's sinks is RecordingLaunchNotPlayed's), and refused beside the sink that
  // discards before anything of its recording is asked.
  fs::create_directories(manifest.parent_path());
  std::ofstream(manifest) << "state: running\ntelemetry_only: true\n";
  setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
  const std::string with_manifest = Listing(root);
  Expect(!say({}, false), "a managed run beside a preview alone: " + Text(say({}, false)));
  Expect(!say(kTracks, false), "one that replays, too");
  Expect(say({}, true) == managed, "a managed run beside a preview and the sink that discards: " + Text(say({}, true)));
  Expect(say({named}, true) == managed, "by its manifest, before its directory: " + Text(say({named}, true)));
  Expect(say(kDetections, true) == replayed, "and by its replay before its manifest");
  // A manifest's name that is empty is no managed run.
  setenv("HSTREAM_JOB_MANIFEST", "", 1);
  Expect(!say({}, true), "an empty name of a manifest is no managed run: " + Text(say({}, true)));
  Expect(say({named}, true) == recorded, "and such a launch that records is refused by its directory");
  unsetenv("HSTREAM_JOB_MANIFEST");
  Expect(Listing(root) == with_manifest, "none of those readings wrote anything");
  fs::remove_all(manifest.parent_path());

  // A directory that a layer below the launch's own holds: the game's own settings, and the account's. The
  // launch's line and its overlay name none, and the launch names a telemetry directory all the same: refused
  // beside the sink that discards, with the desktop's switch off too, and played beside a preview alone.
  const fs::path settings = root / "games" / "game" / "_hockeymon" / "config.yaml";
  const fs::path account = root / "home" / ".hstream" / "hstream.yaml";
  for (const fs::path& layer : {settings, account}) {
    const std::string of = layer == settings ? "the game's own settings hold" : "the account's settings hold";
    const YAML::Node kept = YAML::LoadFile(layer.string());
    YAML::Node holds = YAML::Clone(kept);
    holds["pipeline"]["ds-playtracker"]["private-properties"]["telemetry-db-dir"] = directory;
    Write(layer, holds);
    const std::string written = Listing(root);
    {
      const auto launchers = amd::LaunchersRecording(Resolved(), "game");
      Expect(
          launchers.ok() && launchers->directory == directory,
          "the launcher records into a directory " + of + ": " +
              (launchers.ok() ? launchers->directory.string() : launchers.status().ToString()));
    }
    Expect(say({}, true) == recorded, "a directory " + of + ", beside the sink that discards: " + Text(say({}, true)));
    Expect(!say({}, false), "a directory " + of + ", beside a preview alone: " + Text(say({}, false)));
    setenv("HSTREAM_UI_PARENT_PID", "1", 1);
    setenv("HSTREAM_UI_PREVIEW_OVERLAYS", "", 1);
    Expect(
        say({off}, true) == recorded,
        "a directory " + of + ", in a desktop's launch that switches its recording off: " + Text(say({off}, true)));
    Expect(!say({off}, false), "which a preview alone plays, with a directory " + of);
    unsetenv("HSTREAM_UI_PARENT_PID");
    unsetenv("HSTREAM_UI_PREVIEW_OVERLAYS");
    Expect(Listing(root) == written, "the readings wrote nothing, with a directory " + of);
    Write(layer, kept);
  }
}

void TestTheStep() {
  const auto pipeline = [](const std::string& settings) {
    return YAML::Load("ds-playtracker:\n  enable: 1\n  private-properties:\n" + settings + "    show: 0\n");
  };
  const auto keys = [](const YAML::Node& document) {
    std::string names;
    for (const auto& entry : document["ds-playtracker"]["private-properties"])
      names += (names.empty() ? "" : ",") + entry.first.Scalar();
    return names;
  };
  amd::KeepRecordingSwitchedOff(false);
  {
    YAML::Node document = pipeline("    telemetry-db-dir: /saved\n    telemetry-game-id: game\n");
    std::optional<std::string> dropped;
    const std::string said = Said([&] { dropped = amd::DropSwitchedOffRecording(document); });
    Expect(!dropped && said.empty(), "a launch that records keeps its directory, and nothing is said");
    Expect(
        keys(document) == "telemetry-db-dir,telemetry-game-id,show",
        "its settings are as they were: " + keys(document));
  }
  amd::KeepRecordingSwitchedOff(true);
  Expect(amd::RecordingSwitchedOff(), "the kept answer is read back");
  for (const char* key : {"telemetry-db-dir", "telemetry_db_dir", "telemetry-csv-dir", "telemetry_csv_dir"}) {
    YAML::Node document = pipeline(std::string("    ") + key + ": /saved\n    telemetry-game-id: game\n");
    std::optional<std::string> dropped;
    const std::string said = Said([&] { dropped = amd::DropSwitchedOffRecording(document); });
    Expect(dropped == std::string("/saved"), std::string(key) + ": the directory is taken out");
    Expect(keys(document) == "telemetry-game-id,show", std::string(key) + ": and nothing else: " + keys(document));
    Expect(
        said ==
            "AMD session: this launch records no telemetry, as its own settings say "
            "(hstream_ui.job.capture_telemetry): the directory /saved is not written.\n",
        std::string(key) + ": the launch says so in one line: " + said);
  }
  {
    // The key is named where it is the reason: a launch the launcher records nothing of for another one says
    // the directory alone.
    amd::KeepRecordingSwitchedOff(true, false);
    YAML::Node document = pipeline("    telemetry-db-dir: /saved\n");
    std::optional<std::string> dropped;
    const std::string said = Said([&] { dropped = amd::DropSwitchedOffRecording(document); });
    Expect(
        dropped == std::string("/saved") &&
            said == "AMD session: this launch records no telemetry: the directory /saved is not written.\n",
        "a launch whose own layer is not why names no key: " + said);
    amd::KeepRecordingSwitchedOff(true);
  }
  {
    // Both spellings name one directory: the later entry is the one that would have been written.
    YAML::Node document = pipeline("    telemetry-csv-dir: /first\n    telemetry_db_dir: /second\n");
    const auto dropped = amd::DropSwitchedOffRecording(document);
    Expect(dropped == std::string("/second") && keys(document) == "show", "two spellings: both go, the later is named");
    YAML::Node empty = pipeline("    telemetry-db-dir: \"\"\n");
    std::optional<std::string> none;
    const std::string said = Said([&] { none = amd::DropSwitchedOffRecording(empty); });
    Expect(!none && said.empty() && keys(empty) == "show", "a directory of no name goes without a word");
    YAML::Node unnamed = pipeline("");
    Expect(!amd::DropSwitchedOffRecording(unnamed) && keys(unnamed) == "show", "settings that name none are left");
  }
  for (const char* text :
       {"ds-playtracker: {enable: 1}",
        "ds-playtracker: {private-properties: draw=1}",
        "ds-playtracker: {private-properties: [telemetry-db-dir, /saved]}",
        "ds-playtracker: off",
        "ds-playtracker: [private-properties]",
        "hmstitcher: {enable: 1}",
        "[]",
        "off",
        "~"}) {
    YAML::Node document = YAML::Load(text);
    const std::string before = YAML::Dump(document);
    Expect(
        !amd::DropSwitchedOffRecording(document) && YAML::Dump(document) == before,
        std::string("a pipeline whose play tracker has no settings map is left as it is: ") + text);
  }
  amd::KeepRecordingSwitchedOff(false);
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 5) {
    std::cout << "expected the baseline, the application's file, the camera's and an inference file" << std::endl;
    return 2;
  }
  const char* const scratch = std::getenv("TEST_TMPDIR");
  const fs::path root =
      fs::path(scratch && *scratch ? scratch : "/tmp") / ("amd-recording-launch-" + std::to_string(getpid()));
  std::error_code ignored;
  fs::remove_all(root, ignored);
  const fs::path configs = root / "configs", games = root / "games", home = root / "home";
  const fs::path game = games / "game", state = game / "_hockeymon", settings = state / "config.yaml";
  for (const fs::path& directory : {configs, state, home / ".hstream"})
    fs::create_directories(directory);
  fs::copy_file(argv[1], configs / "baseline.yaml");
  fs::copy_file(argv[2], configs / "ds_hockey_app_config.yaml");
  fs::copy_file(argv[3], configs / fs::path(argv[3]).filename());
  fs::copy_file(argv[4], configs / fs::path(argv[4]).filename());
  setenv("HOME", home.c_str(), 1);
  setenv("HM_CONFIG_ROOT", configs.c_str(), 1);
  setenv("HM_GAME_DIR", games.c_str(), 1);
  for (const char* name :
       {"XDG_CONFIG_HOME",
        "XDG_STATE_HOME",
        "XDG_CACHE_HOME",
        "HSTREAM_JOB_MANAGED_RUNTIME",
        "HM_OUTPUT_WORK_DIR",
        "HSTREAM_JOB_MANIFEST",
        "HSTREAM_UI_PARENT_PID",
        "HSTREAM_UI_PREVIEW_OVERLAYS"})
    unsetenv(name);
  // A calibrated game as the launch reading's own test makes one, and an account that has preferences.
  const YAML::Node saved = YAML::Load(
      "game: {videos: {left: [left.mp4], right: [right.mp4]}, stitching: {frame_offsets: {left: 1.25, right: 0}}}\n"
      "rink: {mask_frame: {selection: '-00:00:01'},"
      " scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}}\n"
      "hstream_ui: {stitching_calibration: {status: complete, rink_mask_status: complete, invalidation_id: solve}}\n");
  for (const auto& name : hm::stitching::required_stitch_artifact_names())
    std::ofstream(state / name) << "metadata-only fixture";
  std::ofstream(state / "seam_file.png") << "seam";
  std::ofstream(state / hm::stitching::kStitchCanvasProvenanceArtifact)
      << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=2048\nsource-canvas-height=1024\n"
         "canvas-width=2048\ncanvas-height=1024\nmax-output-width-applied=0\nmax-canvas-dimension-applied=0\n";
  std::ofstream(state / "rink_mask_0.png") << "a mask";
  Write(settings, saved);
  Write(home / ".hstream" / "hstream.yaml", YAML::Load("rink: {camera: {zoom_in_aggressiveness: 37}}"));
  const auto plain = amd::ProgramLaunchNotPlayed(Resolved());
  Expect(!plain, "the one application plays Program of the test's game: " + Text(plain));

  TestTheStructuralFile(root, configs);
  TestAReplayAndAPlan(root);
  TestWhatALaunchRecords(root);
  TestAManifest(root);
  TestALaunch(root);
  TestBesideAPreview(root);
  TestTheStep();

  fs::remove_all(root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
