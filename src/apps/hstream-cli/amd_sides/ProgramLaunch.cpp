#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"

#include <fstream>
#include <iterator>
#include <system_error>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/program/AmdProgramAdmission.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/program/ProgramOutputRotation.h"
#include "hstream/src/libs/program/ProgramScoreboardConfig.h"
#include "hstream/src/libs/program/RuntimeSettingsOverlay.h"
#include "hstream/src/libs/recording/TelemetryReplay.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/TransactionState.h"

namespace hm::application::amd {
namespace {
namespace fs = std::filesystem;

// The most a game's settings file may hold, as the desktop's reader of it takes it.
constexpr size_t kMostSettings = 4 * 1024 * 1024;

// The saved settings' text under a dotted key; empty where it is not there or no text.
std::string Saved(const YAML::Node& saved, const std::string& key) {
  const auto value = get_node(saved, key);
  return value && value->IsScalar() ? value->Scalar() : std::string();
}

// Whether the saved rink mask is the one the launch asks for: of the frame time the launch's settings name.
// The launcher's loader decides this before it chooses the launch's stages (ProgramLaunchConfig.cpp,
// CachedMaskMatchesLaunch), and this is that decision.
absl::StatusOr<bool> SavedMaskIsTheLaunchs(const ProgramLaunch& launch, const YAML::Node& lower) {
  YAML::Node requested = launch.configuration.values;
  if (get_node(launch.saved, "hstream_ui.generated_stitching_rink_context") ||
      get_node(launch.saved, "hstream_ui.generated_rink_mask_frame_time")) {
    // A venue or a time a worker wrote into the game from the account's defaults or its launch is taken
    // back to the game's own preference before this launch's is applied.
    YAML::Node game = YAML::Clone(launch.saved);
    hm::stitching::restore_generated_stitch_rink_context(game);
    hm::stitching::restore_generated_rink_mask_frame_time(game);
    YAML::Node preferences = hm::config::MergeNodes(YAML::Clone(lower), game, false);
    requested.reset(hm::config::MergeNodes(preferences, YAML::Clone(launch.configuration.layers.back()), false));
  }
  const auto desired = hm::stitching::read_rink_mask_frame_time(requested);
  if (!desired.ok())
    return desired.status();
  const auto saved = hm::stitching::read_rink_mask_frame_time(launch.saved);
  if (!saved.ok())
    return saved.status();
  const auto sampled = get_node(launch.saved, "rink.mask_frame.selection");
  // A mask made before the frame was recorded is the automatic one.
  return *desired == *saved && (sampled ? sampled->IsScalar() && sampled->Scalar() == *saved : *saved == "auto");
}
} // namespace

absl::StatusOr<ProgramLaunch> ResolveProgramLaunch(const hm::program::AmdPipelineOptions& options) {
  try {
    const auto baseline = hm::baseline_config::load();
    if (!baseline.ok())
      return baseline.status();
    // The account's settings as they stand: an account without any has none, and gets none here.
    const auto account = hm::user_config::load_snapshot();
    if (!account.ok())
      return account.status();
    const YAML::Node& user = account->values;
    const YAML::Node lower = hm::config::MergeNodes(YAML::Clone(baseline->values), YAML::Clone(user), false);
    const auto root = hm::user_config::game_root(lower);
    if (!root.ok())
      return root.status();
    ProgramLaunch launch;
    launch.game = fs::absolute(*root / options.game);
    // The game's settings: one bounded read of a regular file, with no lock and nothing created.
    const fs::path settings = hm::game_storage::StatePath(launch.game, "config.yaml");
    const auto text = hm::stitching::read_bounded_regular_file_no_follow(settings, kMostSettings, "game settings");
    if (!text.ok())
      return text.status();
    launch.saved = YAML::Load(*text);
    if (!launch.saved.IsMap())
      return absl::InvalidArgumentError("Saved game configuration must be a map");
    // The structural file is the launcher's own for a launch that names none.
    const auto configs = hm::baseline_config::resolve_root();
    if (!configs.ok())
      return configs.status();
    const fs::path application = fs::absolute(*configs / "ds_hockey_app_config.yaml");
    std::ifstream input(application, std::ios::binary);
    const std::string structural((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (!input.is_open() || input.bad())
      return absl::NotFoundError("Cannot read " + application.string());
    const YAML::Node native = YAML::Load(structural);
    YAML::Node overlay;
    if (!options.settings_overlay.empty()) {
      const auto loaded = hm::program::ReadRuntimeSettingsOverlay(options.settings_overlay);
      if (!loaded.ok())
        return loaded.status();
      overlay = *loaded;
    }
    const hm::config::ReferenceRoots roots{
        application.parent_path(), baseline->root, launch.game, account->path.parent_path(), fs::current_path()};
    // The launch merges a copy of the game's settings, in which a play-tracker file a save generated and
    // that cannot be read goes back to its recorded base.
    YAML::Node merged = YAML::Clone(launch.saved);
    hm::config::RestoreUnreadableGeneratedPlaytracker(merged, [&](const std::string& file) {
      return hm::config::ResolveReference(file, 2, roots, "pipeline.ds-playtracker.config-file").ok();
    });
    auto configuration = hm::config::ResolveProgramConfiguration(
        baseline->values,
        user,
        merged,
        native,
        options.options,
        options.settings_overlay.empty() ? nullptr : &overlay,
        nullptr);
    if (!configuration.ok())
      return configuration.status();
    launch.configuration = std::move(*configuration);
    return launch;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Program startup configuration: ") + error.what());
  }
}

std::optional<std::string> ProgramLaunchNotPlayed(const ProgramLaunch& launch) {
  const std::string name = launch.game.filename().string();
  const auto calibrating = [&](const std::string& why) {
    return "calibrating: the AMD launcher would calibrate " + name + " before it plays Program (" + why + ")";
  };
  // What the launcher itself ends a launch for, in its own words.
  const auto refused = [](const absl::Status& status) {
    return "a Program launch the AMD launcher refuses: " + std::string(status.message());
  };
  try {
    // What the launcher chooses its stages by: the saved state first.
    const auto inputs = hm::program::InspectSavedProgramCalibrationInputs(launch.game, launch.saved);
    if (!inputs.ok())
      return refused(inputs.status());
    if (!inputs->has_sources)
      return calibrating("no saved cameras");
    if (!inputs->has_alignment)
      return calibrating("a file of the alignment is missing");
    if (!inputs->has_mask)
      return calibrating("no saved rink mask");
    if (Saved(launch.saved, "hstream_ui.stitching_calibration.status") == "pending")
      return calibrating("the calibration is pending");
    const std::string mask = Saved(launch.saved, "hstream_ui.stitching_calibration.rink_mask_status");
    if (mask == "pending" || mask == "omitted")
      return calibrating("the rink mask is " + mask);
    // Then the maps and the mask against what the launch resolves to.
    hm::program::ProgramLaunchConfig read;
    read.game = launch.game;
    read.configuration = launch.configuration;
    const auto canvas = hm::program::SavedProgramCanvasMatchesLaunch(read);
    if (!canvas.ok())
      return refused(canvas.status());
    if (!*canvas)
      return calibrating("the saved maps are of another canvas width");
    const YAML::Node lower = launch.configuration.layers.size() > 1
        ? hm::config::MergeNodes(
              YAML::Clone(launch.configuration.layers[0]), YAML::Clone(launch.configuration.layers[1]), false)
        : YAML::Clone(launch.configuration.values);
    const auto current = SavedMaskIsTheLaunchs(launch, lower);
    if (!current.ok())
      return refused(current.status());
    if (!*current)
      return calibrating("the saved rink mask is of another frame time");
    const auto rotation = hm::program::ResolveCalibrationRotation(launch.configuration);
    if (!rotation.ok())
      return refused(rotation.status());
    if (hm::program::SavedOutputIsOfAnotherRotation(launch.saved, *rotation))
      return calibrating("the saved rink mask is of another rotation of the stitched output");
    // A launch that replays a recording's detections or tracks.
    const auto replay = hm::recording::ReadReplaySelection(launch.configuration.values);
    if (!replay.ok())
      return refused(replay.status());
    if (replay->mode != hm::recording::ReplayMode::kOff)
      return std::string("replaying a recording's detections or tracks");
    // The launcher's admission, as the shared graph's launches are admitted: the one application's stages
    // are that graph's.
    if (const absl::Status admitted =
            hm::program::ValidateAmdProgramAdmission(launch.configuration, true, true, true, true, true);
        !admitted.ok())
      return "what the AMD launcher's admission refuses: " + std::string(admitted.message());
    const auto unselected = hm::program::ProgramScoreboardUnselected(launch.configuration);
    if (!unselected.ok())
      return refused(unselected.status());
    if (*unselected)
      return std::string("selecting the scoreboard's corners: the launch draws or reads a scoreboard and ") + name +
          " has no saved corners";
  } catch (const std::exception& error) {
    return std::string("a Program launch whose settings do not read: ") + error.what();
  }
  return std::nullopt;
}

} // namespace hm::application::amd
