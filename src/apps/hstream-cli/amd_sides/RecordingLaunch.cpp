// What the AMD start-up reads of a Program launch that has to do with a recording (RecordingLaunch.h): a
// replay, a camera planned over it, what the launch records itself, a managed run for the telemetry alone,
// the structural file a line may name, and what of these a line with the render sink is not played for.
// docs/gpu-backend-one-application-plan.md, units 31a and 31e.
#include "src/apps/hstream-cli/amd_sides/RecordingLaunch.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <system_error>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/publication/Publication.h"
#include "hstream/src/libs/recording/TelemetryReplay.h"
#include "hstream/src/libs/stitching/TransactionState.h"
#include "hstream/src/libs/tracking/LookAheadCamera.h"

namespace hm::application::amd {
namespace {
namespace fs = std::filesystem;

// The most a run's manifest may hold as it is read here: it lists a run's outputs, a few lines each.
constexpr size_t kMostManifest = 4 * 1024 * 1024;

constexpr char kLaunchersWords[] = "a Program launch the AMD launcher refuses: ";
constexpr char kManagedWords[] = "a managed run the AMD launcher refuses: ";
// The publication's words for a manifest whose run is not under way (publication/Publication.cpp).
constexpr char kNotRunning[] = "Managed pipeline requires a running manifest";
// A managed run the launcher's resolver is not asked about: it would make the game's state directory.
constexpr char kNoStateDirectory[] = "a managed run of a game that has no state directory";

// What the start-up keeps of the launch it opened, for model preparation: whether the launcher records
// nothing of it, and whether the launch's own layer is why.
bool switched_off = false;
bool by_its_layer = false;

// The kind of launch the environment makes this one, as the launcher's main decides it.
hm::program::TelemetryLaunch KindOfLaunch() {
  using hm::program::TelemetryLaunch;
  if (!hm::publication::EnvironmentManifest().empty())
    return TelemetryLaunch::Managed;
  // Other supervisors set the parent's number too: a desktop's Play also sends its overlay selection.
  const bool desktop = std::getenv("HSTREAM_UI_PARENT_PID") && std::getenv("HSTREAM_UI_PREVIEW_OVERLAYS");
  return desktop ? TelemetryLaunch::Desktop : TelemetryLaunch::Standalone;
}

// What the launcher's resolver says a launch of this kind records.
absl::StatusOr<hm::program::ProgramTelemetryConfig> RecordingAs(
    const ProgramLaunch& launch,
    const std::string& game_id,
    hm::program::TelemetryLaunch kind) {
  return hm::program::ResolveProgramTelemetryConfig(
      launch.configuration, launch.game, game_id, kind, hm::publication::EnvironmentWorkingDirectory());
}

// A setting's name as the play tracker reads it: `_` for `-`.
std::string Dashed(std::string name) {
  std::replace(name.begin(), name.end(), '_', '-');
  return name;
}

bool NamesTheTelemetryDirectory(const std::string& key) {
  const std::string name = Dashed(key);
  return name == "telemetry-db-dir" || name == "telemetry-csv-dir";
}

// The play tracker's private settings of a document or of its pipeline, where they are a map.
std::optional<YAML::Node> PrivateSettings(const YAML::Node& pipeline) {
  if (!pipeline.IsDefined() || !pipeline.IsMap())
    return std::nullopt;
  const YAML::Node tracker = pipeline["ds-playtracker"];
  if (!tracker.IsDefined() || !tracker.IsMap())
    return std::nullopt;
  const YAML::Node settings = tracker["private-properties"];
  if (!settings.IsDefined() || !settings.IsMap())
    return std::nullopt;
  return settings;
}

// Whether the play tracker's private settings of a document name a telemetry directory: a key of either
// spelling that holds a text of some length.
bool NamesATelemetryDirectory(const YAML::Node& document) {
  const auto settings = PrivateSettings(document["pipeline"]);
  if (!settings)
    return false;
  for (const auto& entry : *settings)
    if (entry.first.IsScalar() && NamesTheTelemetryDirectory(entry.first.Scalar()) && entry.second.IsScalar() &&
        !entry.second.Scalar().empty())
      return true;
  return false;
}

// The first key of the play tracker's private settings that names the telemetry directory and holds a null.
std::optional<std::string> NullTelemetryDirectory(const YAML::Node& document) {
  const auto settings = PrivateSettings(document["pipeline"]);
  if (!settings)
    return std::nullopt;
  for (const auto& entry : *settings)
    if (entry.first.IsScalar() && NamesTheTelemetryDirectory(entry.first.Scalar()) && entry.second.IsNull())
      return entry.first.Scalar();
  return std::nullopt;
}
} // namespace

std::vector<std::string> StructuralFilesNamed(int argc, char* argv[]) {
  std::vector<std::string> files;
  for (int index = 1; index < argc; ++index) {
    const std::string_view word = argv[index];
    if (word == "-c" || word == "--cfg-file") {
      if (index + 1 < argc)
        files.emplace_back(argv[++index]);
    } else if (word.substr(0, 11) == "--cfg-file=") {
      files.emplace_back(word.substr(11));
    }
  }
  return files;
}

std::optional<std::string> StructuralFileNotRead(const std::vector<std::string>& named) {
  if (named.empty())
    return std::nullopt;
  if (named.size() > 1)
    return "a launch of " + std::to_string(named.size()) +
        " structural files (--cfg-file): the one application for AMD reads one, the bundled ds_hockey_app_config.yaml";
  const std::string refused = "a structural file of the launch's own (--cfg-file " + named.front() +
      "): the one application for AMD reads the bundled ds_hockey_app_config.yaml alone";
  const auto configs = hm::baseline_config::resolve_root();
  if (!configs.ok())
    return refused;
  std::error_code failed;
  const fs::path file = fs::absolute(named.front(), failed);
  if (failed)
    return refused;
  const bool same_file = fs::equivalent(file, *configs / "ds_hockey_app_config.yaml", failed);
  if (failed || !same_file)
    return refused;
  const bool same_directory = fs::equivalent(file.parent_path(), *configs, failed);
  if (failed || !same_directory)
    return refused;
  return std::nullopt;
}

RecordedLaunch AsRecordingsArePlayed(const ProgramLaunch& launch) {
  RecordedLaunch result{std::nullopt, launch.configuration};
  try {
    const auto replay = hm::recording::ReadReplaySelection(launch.configuration.values);
    if (!replay.ok()) {
      result.refused = kLaunchersWords + std::string(replay.status().message());
      return result;
    }
    // The shared launch check, as the application asks it once it has opened the recording: the graph is
    // Program's, and it replays tracks where the selection says so.
    const auto plans = hm::tracking::ResolveLookAheadLaunch(
        launch.configuration.values, /*program_graph=*/true, replay->mode == hm::recording::ReplayMode::kTracks);
    if (!plans.ok()) {
      result.refused = "a camera planned over a recording: " + std::string(plans.status().message());
      return result;
    }
    if (*plans) {
      // The launcher's admission refuses the key by its name and nothing else of such a launch: it is asked
      // about the launch with the key off. The document is copied first, and the copy is put in the
      // handle's place: a node is a handle, and assigning to one writes through it.
      result.admitted.values.reset(YAML::Clone(launch.configuration.values));
      result.admitted.values["rink"]["camera"]["look_ahead"]["enabled"] = false;
    }
  } catch (const std::exception& error) {
    result.refused = kLaunchersWords + std::string("Program startup configuration: ") + error.what();
  }
  return result;
}

absl::StatusOr<hm::program::ProgramTelemetryConfig> LaunchersRecording(
    const ProgramLaunch& launch,
    const std::string& game_id) {
  const hm::program::TelemetryLaunch kind = KindOfLaunch();
  // Nothing is made before the claim. For a managed run the launcher's resolver confines the run's directory
  // to the game, and for a directory inside the game that makes the game's state directory where it is not
  // there (game_storage::ConfineWorkDirectory): a managed run of a game without one is not asked about.
  if (kind == hm::program::TelemetryLaunch::Managed) {
    std::error_code failed;
    if (!fs::is_directory(hm::game_storage::StateDirectory(launch.game), failed))
      return absl::FailedPreconditionError(kNoStateDirectory);
  }
  return RecordingAs(launch, game_id, kind);
}

absl::StatusOr<bool> ManifestIsForTelemetryAlone(const fs::path& manifest) {
  const auto text = hm::stitching::read_bounded_regular_file_no_follow(manifest, kMostManifest, "run manifest");
  if (!text.ok())
    return text.status();
  try {
    const YAML::Node run = YAML::Load(*text);
    if (!run.IsMap())
      return absl::InvalidArgumentError("The run's manifest is no map: " + manifest.string());
    const YAML::Node state = run["state"];
    if (!state.IsDefined() || !state.IsScalar() || state.Scalar() != "running")
      return absl::FailedPreconditionError(kNotRunning);
    return run["telemetry_only"].as<bool>(false);
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("The run's manifest does not read: " + std::string(error.what()));
  }
}

std::optional<std::string> RecordingLaunchNotPlayed(
    const ProgramLaunch& launch,
    const hm::program::AmdPipelineOptions& options,
    bool into_archives) {
  switched_off = false;
  by_its_layer = false;
  try {
    // A replay the line requires: both programs end a launch whose settings select none.
    const auto replay = hm::recording::ReadReplaySelection(launch.configuration.values);
    if (!replay.ok())
      return kLaunchersWords + std::string(replay.status().message());
    if (options.require_telemetry_replay && replay->mode == hm::recording::ReplayMode::kOff)
      return kLaunchersWords + std::string("Historical telemetry was required but no reuse mode was selected");
    // A directory that is set to null: the launcher takes it for unset, and the application's configurator
    // for a directory of the null's name.
    if (const auto key = NullTelemetryDirectory(launch.configuration.values))
      return "a telemetry directory set to null (pipeline.ds-playtracker.private-properties." + *key +
          "): the AMD launcher takes it for unset, and the application for a directory of the null's name";
    const auto recording = LaunchersRecording(launch, options.game);
    if (!recording.ok()) {
      // The one answer here that is no refusal of the launcher's, which makes the directory.
      if (recording.status().message() == kNoStateDirectory)
        return std::string(kNoStateDirectory) + " (" + hm::game_storage::StateDirectory(launch.game).string() + ")";
      return kLaunchersWords + std::string(recording.status().message());
    }
    const fs::path manifest = hm::publication::EnvironmentManifest();
    if (manifest.empty()) {
      // No managed run: what the launcher records nothing of, the application does not record either. The
      // launch's own layer is why where a launch of neither kind with these settings would not record
      // nothing: only a desktop's choice stands between the two answers of the launcher's resolver.
      switched_off = recording->directory.empty();
      if (switched_off && KindOfLaunch() == hm::program::TelemetryLaunch::Desktop) {
        const auto otherwise = RecordingAs(launch, options.game, hm::program::TelemetryLaunch::Standalone);
        by_its_layer = !otherwise.ok() || !otherwise->directory.empty();
      }
      return std::nullopt;
    }
    const auto alone = ManifestIsForTelemetryAlone(manifest);
    if (!alone.ok()) {
      if (alone.status().message() == kNotRunning)
        return kManagedWords + std::string(alone.status().message());
      return "a managed run whose manifest does not read (HSTREAM_JOB_MANIFEST): " +
          std::string(alone.status().message());
    }
    // The publication's own admission, in its words (publication/Publication.cpp, AdmitPipelineOutputs).
    if (*alone && into_archives)
      return kManagedWords + std::string("Telemetry-only publication cannot start a video archive");
    if (!*alone && !into_archives)
      return kManagedWords + std::string("Archive publication requires a video sink");
    if (*alone && recording->directory.empty())
      return kManagedWords + std::string("Publication requires telemetry capture");
  } catch (const std::exception& error) {
    return kLaunchersWords + std::string("Program startup configuration: ") + error.what();
  }
  return std::nullopt;
}

std::optional<std::string> RecordingNotPlayedBesideAPreview(const ProgramLaunch& launch, bool beside_the_discard_sink) {
  // A preview alone or beside archives plays what a line without it plays of a recording.
  if (!beside_the_discard_sink)
    return std::nullopt;
  const std::string beside = "a preview and the sink that discards ";
  try {
    const auto replay = hm::recording::ReadReplaySelection(launch.configuration.values);
    if (!replay.ok())
      return kLaunchersWords + std::string(replay.status().message());
    if (replay->mode != hm::recording::ReplayMode::kOff)
      return beside + "beside a recording's replay (telemetry.reuse.mode with RENDER and FAKE)";
    // A managed run, as the publication reads its name: one that is empty is none.
    if (!hm::publication::EnvironmentManifest().empty())
      return beside + "in a managed run (HSTREAM_JOB_MANIFEST with RENDER and FAKE)";
    // A telemetry directory the launch's settings name: the AMD launcher records into it, but for a desktop's
    // launch whose own layer switches the recording off, which no launch has played there either.
    if (NamesATelemetryDirectory(launch.configuration.values))
      return beside + "beside a recording the launch names (a telemetry directory with RENDER and FAKE)";
  } catch (const std::exception& error) {
    return kLaunchersWords + std::string("Program startup configuration: ") + error.what();
  }
  return std::nullopt;
}

bool RecordingSwitchedOff() {
  return switched_off;
}

void KeepRecordingSwitchedOff(bool off, bool by_layer) {
  switched_off = off;
  by_its_layer = off && by_layer;
}

std::optional<std::string> DropSwitchedOffRecording(YAML::Node pipeline) {
  if (!switched_off)
    return std::nullopt;
  auto settings = PrivateSettings(pipeline);
  if (!settings)
    return std::nullopt;
  // Both spellings name one directory, and the later entry of the map wins.
  std::optional<std::string> directory;
  std::vector<std::string> keys;
  for (const auto& entry : *settings) {
    if (!entry.first.IsScalar() || !NamesTheTelemetryDirectory(entry.first.Scalar()))
      continue;
    keys.push_back(entry.first.Scalar());
    directory = entry.second.IsScalar() ? entry.second.Scalar() : std::string();
  }
  for (const std::string& key : keys)
    settings->remove(key);
  if (!directory || directory->empty())
    return std::nullopt;
  // Said once, in one call: a launch that names a directory and writes none is asked why. The key is named
  // where it is the reason, and the directory without whose it is: the game's saved one or the line's own.
  const std::string line = "AMD session: this launch records no telemetry" +
      std::string(by_its_layer ? ", as its own settings say (hstream_ui.job.capture_telemetry)" : "") +
      ": the directory " + *directory + " is not written.\n";
  std::fputs(line.c_str(), stderr);
  return directory;
}

} // namespace hm::application::amd
