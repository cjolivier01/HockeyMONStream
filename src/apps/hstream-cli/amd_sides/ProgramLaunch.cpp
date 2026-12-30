#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string_view>
#include <system_error>
#include <utility>

#include "hstream/src/gst-plugins/gst-rink-map/RinkMapOverlay.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/program/AmdProgramAdmission.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "hstream/src/libs/program/ProgramOutputRotation.h"
#include "hstream/src/libs/program/ProgramScoreboardConfig.h"
#include "hstream/src/libs/program/RuntimeSettingsOverlay.h"
#include "hstream/src/libs/program/SinkSchema.h"
#include "hstream/src/libs/recording/TelemetryReplay.h"
#include "hstream/src/libs/scoreboard/Reading.h"
#include "hstream/src/libs/stitching/CalibrationBackendConfig.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/TransactionState.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveBitrate.h"
#include "src/apps/hstream-cli/amd_sides/LauncherStitcher.h"
#include "src/apps/hstream-cli/amd_sides/ProgramSize.h"
#include "src/apps/hstream-cli/amd_sides/RecordingLaunch.h"
#include "src/apps/hstream-cli/amd_sides/RinkFramingLaunch.h"

namespace hm::application::amd {
namespace {
namespace fs = std::filesystem;

// The most a game's settings file may hold, as the desktop's reader of it takes it.
constexpr size_t kMostSettings = 4 * 1024 * 1024;

// Whether `path` is the key `root` or a key below it.
bool IsOrBelow(std::string_view path, std::string_view root) {
  return path.size() >= root.size() && path.substr(0, root.size()) == root &&
      (path.size() == root.size() || path[root.size()] == '.');
}

} // namespace

absl::StatusOr<bool> SavedMaskIsTheLaunchs(const ProgramLaunch& launch) {
  const YAML::Node& lower = launch.lower;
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
    launch.lower = lower;
    launch.game = fs::absolute(*root / options.game);
    // The game's settings: one bounded read of a regular file, with no lock and nothing created. A game
    // that has none yet is a new game, whose settings are an empty map: the launcher's loader resolves a
    // game it is about to calibrate so (unit 30a). Whether such a game may be launched is the caller's.
    const fs::path settings = hm::game_storage::StatePath(launch.game, "config.yaml");
    std::error_code missing;
    if (!fs::exists(fs::symlink_status(settings, missing))) {
      launch.saved = YAML::Node(YAML::NodeType::Map);
    } else {
      const auto text = hm::stitching::read_bounded_regular_file_no_follow(settings, kMostSettings, "game settings");
      if (!text.ok())
        return text.status();
      launch.saved = YAML::Load(*text);
      if (!launch.saved.IsMap())
        return absl::InvalidArgumentError("Saved game configuration must be a map");
    }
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
    // The line's options once more, as the resolver has just applied them: each group's items in the order
    // of their keys, the groups in the line's order, each key set with hm::set_node_value, and the layer's
    // leaves recorded as the resolver records them. The written keys are kept beside, each with the setting
    // it is.
    {
      YAML::Node layer(YAML::NodeType::Map);
      for (const std::string& group : options.options) {
        std::map<std::string, std::string> items;
        for (size_t at = 0; at <= group.size();) {
          const size_t comma = std::min(group.find(',', at), group.size());
          const std::string item = group.substr(at, comma - at);
          const size_t equals = item.find('=');
          // The resolver has refused an item that is no key and value.
          if (equals != std::string::npos && equals != 0)
            items.emplace(item.substr(0, equals), item.substr(equals + 1));
          at = comma + 1;
        }
        for (const auto& [written, value] : items) {
          layer = hm::set_node_value(layer, written, value);
          launch.option_settings.emplace(written, OptionSetting(written));
        }
      }
      // The rank is the launch's own; only the leaves' paths are kept.
      hm::config::LeafRanks leaves;
      hm::config::RecordLeafRanks(layer, {}, 3, leaves);
      for (const auto& [path, rank] : leaves)
        launch.option_keys.insert(path);
    }
    // As the application's configurator resolves the launch: the choices a calibration generated into the
    // game's settings are taken back before the layers are merged. A game that holds none is resolved once.
    if (YAML::Node own = YAML::Clone(launch.saved); hm::stitching::RestoreCalibrationBackendChoices(own)) {
      hm::config::RestoreUnreadableGeneratedPlaytracker(own, [&](const std::string& file) {
        return hm::config::ResolveReference(file, 2, roots, "pipeline.ds-playtracker.config-file").ok();
      });
      auto restored = hm::config::ResolveProgramConfiguration(
          baseline->values,
          user,
          own,
          native,
          options.options,
          options.settings_overlay.empty() ? nullptr : &overlay,
          nullptr);
      if (!restored.ok())
        return restored.status();
      launch.restored = std::move(*restored);
    }
    // What the AMD launcher gives its stitcher by these layers is kept for model preparation, whose
    // document has no layers (LauncherStitcher.h, unit 25b): a launch that goes on is the last one resolved.
    KeepLauncherStitcher(ReadLauncherStitcher(launch.configuration));
    return launch;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Program startup configuration: ") + error.what());
  }
}

absl::StatusOr<std::optional<std::string>> WhyProgramCalibratesFirst(const ProgramLaunch& launch) {
  try {
    // What the launcher chooses its stages by: the saved state first.
    const auto inputs = hm::program::InspectSavedProgramCalibrationInputs(launch.game, launch.saved);
    if (!inputs.ok())
      return inputs.status();
    if (!inputs->has_sources)
      return std::optional<std::string>("no saved cameras");
    if (!inputs->has_alignment)
      return std::optional<std::string>("a file of the alignment is missing");
    if (!inputs->has_mask)
      return std::optional<std::string>("no saved rink mask");
    // The two states as the loader reads them, with its reader: a state that is no text ends the launcher's
    // launch, and this one in the launcher's words (the caller's handler).
    if (hm::get_node_value(launch.saved, "hstream_ui.stitching_calibration.status", std::string()) == "pending")
      return std::optional<std::string>("the calibration is pending");
    const std::string mask =
        hm::get_node_value(launch.saved, "hstream_ui.stitching_calibration.rink_mask_status", std::string());
    if (mask == "pending" || mask == "omitted")
      return std::optional<std::string>("the rink mask is " + mask);
    // Then the maps and the mask against what the launch resolves to.
    hm::program::ProgramLaunchConfig read;
    read.game = launch.game;
    read.configuration = launch.configuration;
    const auto canvas = hm::program::SavedProgramCanvasMatchesLaunch(read);
    if (!canvas.ok())
      return canvas.status();
    if (!*canvas)
      return std::optional<std::string>("the saved maps are of another canvas width");
    const auto current = SavedMaskIsTheLaunchs(launch);
    if (!current.ok())
      return current.status();
    if (!*current)
      return std::optional<std::string>("the saved rink mask is of another frame time");
    const auto rotation = hm::program::ResolveCalibrationRotation(launch.configuration);
    if (!rotation.ok())
      return rotation.status();
    if (hm::program::SavedOutputIsOfAnotherRotation(launch.saved, *rotation))
      return std::optional<std::string>("the saved rink mask is of another rotation of the stitched output");
  } catch (const std::exception& error) {
    // What the loader makes of a document it cannot read a key of.
    return absl::InvalidArgumentError(std::string("Program startup configuration: ") + error.what());
  }
  return std::optional<std::string>();
}

std::optional<std::string> ProgramLaunchNotPlayed(const ProgramLaunch& launch, bool into_archives) {
  const auto why = WhyProgramCalibratesFirst(launch);
  if (!why.ok())
    return "a Program launch the AMD launcher refuses: " + std::string(why.status().message());
  if (*why)
    return "calibrating: the AMD launcher would calibrate " + launch.game.filename().string() +
        " before it plays Program (" + **why + ")";
  return ProgramNotPlayedWhateverItsCalibration(launch, into_archives);
}

std::optional<std::string> ProgramNotPlayedWhateverItsCalibration(const ProgramLaunch& launch, bool into_archives) {
  const std::string name = launch.game.filename().string();
  // What the launcher itself ends a launch for, in its own words.
  const auto refused = [](const absl::Status& status) {
    return "a Program launch the AMD launcher refuses: " + std::string(status.message());
  };
  try {
    // A launch that replays a recording's detections or tracks.
    const auto replay = hm::recording::ReadReplaySelection(launch.configuration.values);
    if (!replay.ok())
      return refused(replay.status());
    // A replay of a recording is played, and a camera planned over it (RecordingLaunch.h): what is refused
    // of either, and the launch as the launcher's admission is asked about it below, which for a launch
    // that plans its camera is the launch without that key.
    const RecordedLaunch recorded = AsRecordingsArePlayed(launch);
    if (recorded.refused)
      return *recorded.refused;
    // The launcher's admission, as the shared graph's launches are admitted: the one application's stages
    // are that graph's. What it refuses, no AMD program plays.
    if (const absl::Status admitted =
            hm::program::ValidateAmdProgramAdmission(recorded.admitted, true, true, true, true, true);
        !admitted.ok())
      return "what the AMD launcher's admission refuses: " + std::string(admitted.message());
    // What the launcher's shared graph plays and the one application has not been shown to play yet: a
    // stitched output that is rotated. The admission of a runner that does not turn it names it. Four things
    // of the shared graph are asked for: a play tracker that records into the directory the launch names;
    // the diagnostic drawings of a launch (unit 28), whose switches reach the cropper and the play tracker
    // through the application's own settings; a play tracker that frames by the rink map, and a detector
    // that passes frames by (unit 31b).
    if (const absl::Status played =
            hm::program::ValidateAmdProgramAdmission(recorded.admitted, true, true, true, true, false);
        !played.ok())
      return "what the one application does not play yet: " + std::string(played.message());
    // A camera framed by the rink map: what the launcher's resolver refuses of its settings, and a game
    // that has no saved map (RinkFramingLaunch.h, unit 31b).
    if (const auto framed = RinkFramingNotPlayed(launch))
      return *framed;
    const auto unselected = hm::program::ProgramScoreboardUnselected(launch.configuration);
    if (!unselected.ok())
      return refused(unselected.status());
    if (*unselected)
      return std::string("selecting the scoreboard's corners: the launch draws or reads a scoreboard and ") + name +
          " has no saved corners";
    // Program's size, as the launcher resolves it by the layers that name it. What the launcher ends a
    // launch for ends this one.
    const auto size = hm::program::ResolveProgramOutputConfig(launch.configuration);
    if (!size.ok())
      return refused(size.status());
    // A scoreboard in use, by the launcher's own resolvers. The reference launches have none: four corners
    // at nought, and no reading layout. With one, the application does more than its shared cropper draws:
    // its own lines hand the corners to the stitcher, keep the readings' timeline and write it when the run
    // ends, and no launch of the one application has played any of it. Each form is refused by its name
    // until a unit plays it: the scoreboard's own camera, a reading layout in use (whatever the corners),
    // and saved corners at which the board is drawn. A line into archives plays the last two (unit 26).
    const std::string yet = "what the one application does not play yet: ";
    if (const auto camera = get_node(launch.configuration.values, "rink.scoreboard.camera");
        camera && (*camera)["enabled"].as<bool>())
      return yet + "a scoreboard from its own camera (rink.scoreboard.camera.enabled)";
    const auto readings = hm::scoreboard::ResolveReadingSettings(launch.configuration.values);
    if (!readings.ok())
      return refused(readings.status());
    if (!readings->profile.empty() && !into_archives)
      return yet + "a scoreboard read with a layout (rink.scoreboard.readings.layout)";
    const auto board = hm::program::ResolveProgramScoreboardConfig(
        launch.configuration, size->width, size->height, hm::program::ScoreboardSizes::kSharedCropper, &*readings);
    if (!board.ok())
      return refused(board.status());
    if (*board && (*board)->corners == hm::program::ScoreboardCorners::kSaved && !into_archives)
      return yet + "a scoreboard drawn at saved corners (rink.scoreboard.perspective_polygon)";
    // The size again, against the one application's step, which has the resolved document alone
    // (ProgramSize.h): where the two do not give one size the line is not one the application plays as the
    // launcher does.
    const auto box = LauncherProgramBox(launch.configuration.values);
    if (!box.ok() || box->width != size->width || box->height != size->height)
      return "sizing Program as the AMD launcher does: the launcher renders inside " + std::to_string(size->width) +
          " by " + std::to_string(size->height) + ", by the layers that name video_out.output_width, " +
          "video_out.output_height and runtime.amd.output, and the one application's settings give " +
          (box.ok() ? std::to_string(box->width) + " by " + std::to_string(box->height)
                    : "none (" + std::string(box.status().message()) + ")");
  } catch (const std::exception& error) {
    // What the loader makes of a document it cannot read a key of.
    return refused(absl::InvalidArgumentError(std::string("Program startup configuration: ") + error.what()));
  }
  return std::nullopt;
}

std::optional<std::string> LaunchTurnsTheSavedOutput(const ProgramLaunch& launch) {
  // The shortest text that reads back as the angle, so that two angles that differ never print alike.
  const auto degrees = [](double angle) {
    char text[32];
    const auto end = std::to_chars(text, text + sizeof(text), angle);
    return std::string(text, end.ptr);
  };
  try {
    const auto rotation = hm::program::ResolveCalibrationRotation(launch.configuration);
    if (!rotation.ok())
      return "a launch the AMD launcher refuses: " + std::string(rotation.status().message());
    const auto turning = [&](const std::string& why) {
      return "turning the stitched output: the launch's rotation is " + degrees(*rotation) + " degrees, and the " +
          "saved rink mask and scoreboard corners of " + launch.game.filename().string() +
          " would be dropped for it (" + why + ")";
    };
    // The configurator's rule, its record first: a record is what a launch is compared with; without one a
    // rotated launch finds its state stale, and an unrotated one does where the game's own setting is a
    // rotation. Then the saved output's own name.
    if (hm::program::MaskRotationRecordIsStale(launch.saved, *rotation))
      return turning("the game's record of the rotation its mask was made for is not of this rotation");
    if (hm::program::SavedOutputIsOfAnotherRotation(launch.saved, *rotation)) {
      const auto saved = hm::program::SavedOutputRotation(launch.saved);
      return turning(
          "the saved output is rotated by " + (saved ? degrees(*saved) : std::string("another")) + " degrees");
    }
  } catch (const std::exception& error) {
    return "a launch the AMD launcher refuses: Program startup configuration: " + std::string(error.what());
  }
  return std::nullopt;
}

std::optional<std::string> SavedMapsAreOfAnotherCanvas(const ProgramLaunch& launch) {
  try {
    hm::program::ProgramLaunchConfig read;
    read.game = launch.game;
    read.configuration = launch.configuration;
    const auto canvas = hm::program::SavedProgramCanvasMatchesLaunch(read);
    if (canvas.ok() && !*canvas)
      return "calibrating: the AMD launcher would calibrate " + launch.game.filename().string() +
          " before it plays its stitched panorama (the saved maps are of another canvas width)";
  } catch (const std::exception&) {
    // Settings the reading cannot take are not this function's to refuse.
  }
  return std::nullopt;
}

std::optional<std::string> SavedRotationLeftAuthorized(const ProgramLaunch& launch) {
  const auto held = [&](const std::string& what) {
    return "finishing a rotation of the stitched output: the saved settings of " + launch.game.filename().string() +
        " hold " + what + ", a rotation that was authorized while the game played and neither published nor taken back";
  };
  const YAML::Node rink = launch.saved["rink"];
  if (!rink.IsDefined())
    return std::nullopt;
  if (!rink.IsMap())
    return held("a `rink` that is no map");
  for (const char* key : {"stitched_output_pending_generation", "stitched_output_pending_authorization_id"}) {
    if (rink[key].IsDefined())
      return held(std::string("rink.") + key);
  }
  return std::nullopt;
}

std::string OptionSetting(const std::string& written) {
  std::string setting;
  for (size_t at = 0; at <= written.size();) {
    const size_t dot = std::min(written.find('.', at), written.size());
    if (dot > at) {
      if (!setting.empty())
        setting += '.';
      setting.append(written, at, dot - at);
    }
    at = dot + 1;
  }
  return setting;
}

bool PlaybackMayName(const std::string& path) {
  if (!hm::config::NamesCalibrationSetting(path))
    return true;
  return std::any_of(std::begin(kOpenPlaybackSettings), std::end(kOpenPlaybackSettings), [&](const OpenSetting& open) {
    return IsOrBelow(path, open.key);
  });
}

std::optional<std::string> LaunchNamesTheCalibration(const ProgramLaunch& launch) {
  // The leaves of the launch's own rank, which the options and the overlay share: the keys they name, as
  // the configurator's test of a command line's key reads them.
  constexpr int kLaunchRank = 3;
  for (const auto& [path, rank] : launch.configuration.ranks) {
    if (rank >= kLaunchRank && !PlaybackMayName(path))
      return "calibrating: the launch's options or overlay name " + path +
          ", a setting the stitching's calibration of " + launch.game.filename().string() +
          " is made from, and a playback line names none of them";
  }
  return std::nullopt;
}

std::optional<std::string> ProgramArchivesNotWritten(const ProgramLaunch& launch, const std::set<std::string>& sinks) {
  try {
    const auto rink_map = hm::rink_map::ResolveSettings(launch.configuration.values);
    if (!rink_map.ok())
      return "a Program launch the AMD launcher refuses: " + std::string(rink_map.status().message());
    const auto rank = [&](const std::string& path) {
      const auto found = launch.configuration.ranks.find(path);
      return found == launch.configuration.ranks.end() ? 0 : found->second;
    };
    // A container or a profile that a layer names for the sink of one of the line's archives, and that the
    // AMD outputs do not write: every archive is MP4, an HEVC archive is Main 10 and an H.264 one High. The
    // launcher refuses both by the key's rank and asks no profile of its mobile copy
    // (program/ProgramArchiveConfig.cpp); the structural file's own values are no layer's and are passed over,
    // as there. The stitched archive is HEVC. The Program archive and the 4K copy are H.264 where their sink
    // names that codec, and HEVC otherwise, unless the launch prefers H.264 and the configurator chooses it,
    // which is decided on the device: for such a launch Main 10 and High are both profiles the outputs write.
    const auto prefers = get_node(launch.configuration.values, "video_out.prefer_h264");
    const bool preferred = prefers && prefers->IsScalar() && prefers->as<bool>();
    // The sink's numbers: an H.265 profile of 1 is Main 10, an H.264 profile of 4 High.
    constexpr int kMain10 = 1, kHigh = 4;
    for (const auto& [name, type] : std::initializer_list<std::pair<const char*, int>>{
             {"ENCODE_FILE", hm::sink_schema::kEncodeFile},
             {"ENCODE_PROGRAM_4K_FILE", hm::sink_schema::kEncodeProgram4KFile},
             {"ENCODE_PROGRAM_MOBILE_FILE", hm::sink_schema::kEncodeProgramMobileFile},
             {"ENCODE_STITCHED_FILE", hm::sink_schema::kEncodeStitchedFile}}) {
      if (!sinks.count(name))
        continue;
      for (const auto& entry : launch.configuration.values["pipeline"]) {
        const auto section = entry.first.as<std::string>();
        const YAML::Node sink = entry.second;
        if (section.rfind("sink", 0) != 0 || !sink.IsMap() || !sink["type"] || sink["type"].as<int>() != type)
          continue;
        const std::string prefix = "pipeline." + section + ".";
        if (rank(prefix + "container") > 0 && sink["container"].as<int>() != hm::sink_schema::kContainerMp4)
          return "an archive in a container other than MP4 (" + prefix + "container)";
        if (type == hm::sink_schema::kEncodeProgramMobileFile || rank(prefix + "profile") <= 0)
          continue;
        const int profile = sink["profile"].as<int>();
        const bool program = type != hm::sink_schema::kEncodeStitchedFile;
        const bool names_h264 = program && sink["codec"] && sink["codec"].as<int>() == hm::sink_schema::kCodecH264;
        const bool may_be_h264 = names_h264 || (program && preferred);
        if (!((!names_h264 && profile == kMain10) || (may_be_h264 && profile == kHigh)))
          return "an archive's profile that the AMD outputs do not write (" + prefix + "profile)";
      }
    }
    // The launcher's own bitrate key, where a layer names it: what the launcher's resolver refuses of the
    // line, and the number it writes an archive at kept for the sinks' side (ArchiveBitrate.h, unit 31b).
    if (const auto keyed = LaunchersBitrateNotWritten(launch, sinks))
      return *keyed;
  } catch (const std::exception& error) {
    return std::string("a Program launch whose settings do not read: ") + error.what();
  }
  return std::nullopt;
}

std::optional<std::string> ProgramPreviewNotShown(const ProgramLaunch& launch) {
  try {
    const auto named = [&](const std::string& path) {
      const auto found = launch.configuration.ranks.find(path);
      return found != launch.configuration.ranks.end() && found->second > 0;
    };
    // What an NVIDIA launch's render sink does by each key, which the AMD preview does by another rule.
    static constexpr std::pair<const char*, const char*> kOwn[] = {
        {"width", "size"}, {"height", "size"}, {"sync", "clock"}, {"qos", "lateness"}};
    for (const auto& entry : launch.configuration.values["pipeline"]) {
      const auto section = entry.first.as<std::string>();
      const YAML::Node sink = entry.second;
      // A render sink is one of two types, as the configurator's own test of a render sink has it; the
      // sinks' bin makes the first and refuses the second by name.
      if (section.rfind("sink", 0) != 0 || !sink.IsMap() || !sink["type"] || !sink["type"].IsScalar())
        continue;
      const int type = sink["type"].as<int>();
      if (type != hm::sink_schema::kRender && type != hm::sink_schema::kRenderDrm)
        continue;
      for (const auto& [key, what] : kOwn) {
        const std::string path = "pipeline." + section + "." + key;
        if (named(path))
          return std::string("a render sink's ") + what + " by its own section (" + path + ")";
      }
    }
  } catch (const std::exception& error) {
    return std::string("a Program launch whose settings do not read: ") + error.what();
  }
  return std::nullopt;
}

std::optional<std::string> RecordingNotPlayedBesideAPreview(
    const ProgramLaunch& launch,
    const std::string& game_id,
    bool into_archives) {
  try {
    const auto replay = hm::recording::ReadReplaySelection(launch.configuration.values);
    if (!replay.ok())
      return "a Program launch the AMD launcher refuses: " + std::string(replay.status().message());
    if (replay->mode != hm::recording::ReplayMode::kOff)
      return std::string("a preview beside a recording's replay (telemetry.reuse.mode with the render sink)");
    // A managed run, as the publication reads its name: one that is empty is none.
    const char* manifest = std::getenv("HSTREAM_JOB_MANIFEST");
    if (manifest && *manifest)
      return std::string(
                 into_archives ? "a preview beside archives in a managed run"
                               : "a preview in a managed run for the telemetry alone") +
          " (HSTREAM_JOB_MANIFEST with the render sink)";
    // What the launch records itself, by the AMD launcher's answer for the kind of launch it is.
    const auto recording = LaunchersRecording(launch, game_id);
    if (!recording.ok())
      return "a Program launch the AMD launcher refuses: " + std::string(recording.status().message());
    if (!recording->directory.empty())
      return std::string("a preview beside a recording the launch makes (a telemetry directory with the render sink)");
  } catch (const std::exception& error) {
    return std::string("a Program launch whose settings do not read: ") + error.what();
  }
  return std::nullopt;
}

} // namespace hm::application::amd
