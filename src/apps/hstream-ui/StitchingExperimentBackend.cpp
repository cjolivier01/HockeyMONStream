#include "src/apps/hstream-ui/StitchingExperimentBackend.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/stitching/CalibrationReferenceFrames.h"
#include "hstream/src/libs/stitching/StitchingCalibrationControls.h"

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/common/RewrittenTime.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/stitching/AutoInputLens.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"
#include "hstream/src/libs/stitching/TransactionState.h"
#include "hstream/src/libs/stitching/VideoDiscovery.h"

#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <regex>
#include <set>
#include <system_error>
#include <vector>

#include "yaml-cpp/yaml.h"

namespace fs = std::filesystem;

namespace {

const std::set<std::string> kVideoExtensions = {".avi", ".m4v", ".mkv", ".mov", ".mp4"};
const std::regex kCalibrationAsset(R"(^(?:.*[-_])?calibration(?:[-_].*)?\.(?:json|ya?ml)$)", std::regex::icase);
const std::regex kRootCameraVideo(
    R"((?:G[A-Z][0-9]{6}|VID_[0-9]{8}_[0-9]{6}_[0-9]{3}|(?:left|right)(?:-[0-9]+)?)\.(?:avi|m4v|mkv|mov|mp4))",
    std::regex::icase);

bool is_video(const fs::path& path) {
  std::string extension = path.extension().string();
  std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char value) {
    return static_cast<char>(std::tolower(value));
  });
  return kVideoExtensions.count(extension) != 0;
}

const std::regex kCameraDirectory(R"(^cam[0-9]+$)", std::regex::icase);
// The name the main window registers its imports under (HStreamWindow::importVideoPath).
constexpr char kImportProducer[] = "hstream-ui";

bool inside_game(const fs::path& relative) {
  return !relative.empty() && relative != "." && !relative.is_absolute() && *relative.begin() != "..";
}

// Canonical paths validate ownership and file type, but the local name is
// part of camera playlists and sidecar lookup (notably left_calibration.json).
// Preserve that name when linking an in-game alias into a private workspace.
absl::StatusOr<fs::path> name_in_game(
    const fs::path& source_game_directory,
    const fs::path& canonical_game,
    const fs::path& source,
    const fs::path& configured,
    const std::string& description) {
  std::error_code error;
  const fs::path absolute_game = fs::absolute(source_game_directory, error).lexically_normal();
  if (error)
    return absl::InvalidArgumentError("Unable to resolve the selected game's directory");
  const fs::path absolute_source = fs::absolute(source, error).lexically_normal();
  if (error)
    return absl::InvalidArgumentError("Unable to resolve experiment input " + description);
  fs::path relative = absolute_source.lexically_relative(absolute_game);
  // Configured absolute paths can also name the physical root of a selected
  // game-directory alias. Preserve their in-game spelling in that case too.
  if (!inside_game(relative))
    relative = absolute_source.lexically_relative(canonical_game);
  if (!inside_game(relative))
    return absl::InvalidArgumentError(
        "Experiment input " + description + " must be named inside the selected game: " + configured.string());
  return relative;
}

// The main window's Video Sets import leaves a recording where it is and puts
// a link to it in the game, named for the file. Left, Center and Right go
// under the game's private _hockeymon/hstream-ui/<role>/. Auto goes into a
// camN directory of the game and is registered in its inventory as an input
// reference. Those two are the only names here that may lead out of the
// selected game, and only by their last component: the directories above it
// have to be the game's own. A link anyone else put in the game is refused as
// before, wherever it is, and so is a candidate's own link to its source's
// recording, which the experiment registers. `relative` is the name inside
// the game.
absl::StatusOr<bool> imported_recording(const fs::path& canonical_game, const fs::path& relative) {
  std::vector<std::string> names;
  for (const auto& component : relative)
    names.push_back(component.string());
  const bool by_role = names.size() == 4 && names[0] == "_hockeymon" && names[1] == "hstream-ui" &&
      (names[2] == "left" || names[2] == "center" || names[2] == "right");
  const bool automatic = names.size() == 2 && std::regex_match(names[0], kCameraDirectory);
  if (!by_role && !automatic)
    return false;
  std::error_code error;
  fs::path directory = canonical_game;
  for (size_t index = 0; index + 1 < names.size(); ++index) {
    directory /= names[index];
    if (fs::symlink_status(directory, error).type() != fs::file_type::directory || error)
      return false;
  }
  if (fs::symlink_status(canonical_game / relative, error).type() != fs::file_type::symlink || error)
    return false;
  std::optional<std::string> registered;
  HM_ASSIGN_OR_RETURN(registered, hm::game_storage::RegisteredInputLinkProducer(canonical_game, relative));
  // A camN directory is the operator's, so there the import's own record has
  // to name the link. The private directory is the application's to write:
  // its link is the import's unless somebody else registered it as an input.
  return automatic ? registered == kImportProducer : !registered || registered == kImportProducer;
}

absl::StatusOr<fs::path> normalized_source(
    const fs::path& source_game_directory,
    const fs::path& configured,
    bool calibration_asset = false) {
  const std::string description = calibration_asset ? "calibration asset" : "video";
  if (configured.empty())
    return absl::InvalidArgumentError("Configured experiment input path must not be empty");
  for (const auto& component : configured) {
    if (component == "..")
      return absl::InvalidArgumentError("Experiment input paths must not traverse parent directories");
  }
  fs::path source = configured;
  if (source.is_relative())
    source = source_game_directory / source;
  std::error_code error;
  const fs::path canonical_source = fs::canonical(source, error);
  if (error || !fs::is_regular_file(canonical_source))
    return absl::NotFoundError("Experiment input " + description + " is missing: " + source.string());
  const fs::path canonical_game = fs::canonical(source_game_directory, error);
  if (error)
    return absl::NotFoundError("Experiment game directory is unavailable");
  if (!inside_game(canonical_source.lexically_relative(canonical_game))) {
    // A recording the main window imported is elsewhere by design. Its name in
    // the game is judged here and that it ends at a video below; link_input
    // then links the candidate to the file itself, as for any other alias.
    bool imported = false;
    if (!calibration_asset) {
      const auto named = name_in_game(source_game_directory, canonical_game, source, configured, description);
      if (named.ok())
        HM_ASSIGN_OR_RETURN(imported, imported_recording(canonical_game, *named));
    }
    if (!imported)
      return absl::InvalidArgumentError(
          "Experiment input " + description + " must be inside the selected game: " + configured.string());
  }
  const bool supported_target = calibration_asset
      ? std::regex_match(canonical_source.filename().string(), kCalibrationAsset)
      : is_video(canonical_source);
  if (!supported_target)
    return absl::InvalidArgumentError("Experiment input " + description + " resolves to an unsupported file");
  return name_in_game(source_game_directory, canonical_game, source, configured, description);
}

// Only validated workspace clones may follow a final media/sidecar link outside
// their game. Preserve its local name, reject traversal and directory links, and
// link directly to the resolved regular file so deleting a parent experiment is safe.
absl::StatusOr<fs::path> linked_workspace_source(
    const fs::path& game,
    const fs::path& configured,
    bool calibration_asset = false) {
  if (configured.empty())
    return absl::InvalidArgumentError("Workspace input path must not be empty");
  for (const auto& component : configured) {
    if (component == "..")
      return absl::InvalidArgumentError("Workspace input paths must not traverse parent directories");
  }
  const fs::path absolute_game = fs::absolute(game).lexically_normal();
  const fs::path absolute_source = configured.is_absolute() ? configured : absolute_game / configured;
  const fs::path relative = absolute_source.lexically_normal().lexically_relative(absolute_game);
  if (relative.empty() || relative == "." || relative.is_absolute() || *relative.begin() == "..")
    return absl::InvalidArgumentError("Workspace input must be named inside its game");
  fs::path parent = absolute_game;
  std::error_code error;
  for (const auto& component : relative.parent_path()) {
    parent /= component;
    if (fs::symlink_status(parent, error).type() != fs::file_type::directory || error)
      return absl::InvalidArgumentError("Workspace input directories must not be links");
  }
  const auto resolved = fs::canonical(absolute_game / relative, error);
  if (error || !fs::is_regular_file(resolved, error) || error)
    return absl::NotFoundError("Workspace input must resolve to an existing regular file");
  const auto allowed = [calibration_asset](const fs::path& path) {
    return calibration_asset ? std::regex_match(path.filename().string(), kCalibrationAsset) : is_video(path);
  };
  // A validated clone can point at an opaque storage object (for example an
  // authorized upload UUID). Its local playlist name defines the media type;
  // native decoding verifies the contents. Calibration assets still require
  // the matching canonical filename because sidecar names carry semantics.
  if (!allowed(relative) || (calibration_asset && !allowed(resolved)))
    return absl::InvalidArgumentError("Workspace input resolves to an unsupported file");
  return relative;
}

absl::Status link_input(
    const fs::path& canonical_source,
    const fs::path& candidate_game_directory,
    const fs::path& relative) {
  const auto destination = candidate_game_directory / relative;
  std::error_code error;
  const auto resolved = fs::canonical(canonical_source, error);
  if (error || !fs::is_regular_file(resolved, error) || error)
    return absl::NotFoundError("Experiment input disappeared before linking");
  fs::create_directories(destination.parent_path(), error);
  if (error)
    return absl::InternalError("Unable to create experiment input directory: " + error.message());
  if (fs::exists(destination, error) || fs::is_symlink(destination, error))
    return absl::AlreadyExistsError("Duplicate experiment input destination: " + destination.string());
  fs::create_symlink(resolved, destination, error);
  if (error)
    return absl::InternalError("Unable to link experiment input: " + error.message());
  // The candidate is a game in its own right. Its private-state scan cannot
  // discover these root camera aliases or their directories. Register the local
  // topology, never the original recordings or sidecars behind the links.
  fs::path parent;
  for (const auto& component : relative.parent_path()) {
    parent /= component;
    if (parent != "_hockeymon")
      HM_RETURN_IF_ERROR(hm::game_storage::RegisterInput(candidate_game_directory, parent, "stitching-experiment"));
  }
  return hm::game_storage::RegisterInput(candidate_game_directory, relative, "stitching-experiment");
}

absl::Status link_configured_videos(
    YAML::Node config,
    const fs::path& source_game_directory,
    const fs::path& candidate_game_directory,
    std::set<fs::path>* linked,
    bool allow_linked_inputs = false,
    bool allow_frozen_absolute_aliases = false) {
  const auto resolve = [&](const fs::path& configured) -> absl::StatusOr<fs::path> {
    auto direct = allow_linked_inputs ? linked_workspace_source(source_game_directory, configured)
                                      : normalized_source(source_game_directory, configured);
    if (direct.ok() || !allow_frozen_absolute_aliases || !configured.is_absolute())
      return direct;
    // Exact snapshots retain their playlist spelling because selected-frame
    // provenance binds it. A later snapshot may therefore still name the first
    // workspace. Accept only an already-admitted alias to that same physical
    // file in this source, never an arbitrary external recording.
    std::error_code error;
    const auto physical = fs::canonical(configured, error);
    if (error || !fs::is_regular_file(physical, error) || error)
      return direct.status();
    std::optional<fs::path> admitted;
    size_t entries = 0;
    for (fs::recursive_directory_iterator it(source_game_directory), end; it != end; ++it) {
      if (++entries > 20000)
        return absl::ResourceExhaustedError("Workflow source has too many media aliases");
      const auto relative = it->path().lexically_relative(source_game_directory);
      if (*relative.begin() == "_hockeymon") {
        it.disable_recursion_pending();
        continue;
      }
      if (!is_video(it->path()) || !it->is_regular_file())
        continue;
      if (fs::canonical(it->path()) != physical)
        continue;
      if (admitted)
        return absl::FailedPreconditionError("Frozen absolute playlist has ambiguous workspace aliases");
      HM_ASSIGN_OR_RETURN(admitted, linked_workspace_source(source_game_directory, relative));
    }
    if (!admitted)
      return absl::FailedPreconditionError("Frozen absolute playlist has no admitted workspace alias");
    return *admitted;
  };
  for (const std::pair<const char*, const char*> section :
       {std::make_pair("game", "videos"), std::make_pair("hstream_ui", "video_roles")}) {
    YAML::Node roles = config[section.first][section.second];
    if (!roles || !roles.IsMap())
      continue;
    for (const char* role : {"left", "center", "right"}) {
      YAML::Node values = roles[role];
      if (!values || !values.IsSequence())
        continue;
      for (size_t index = 0; index < values.size(); ++index) {
        if (!values[index].IsScalar())
          return absl::InvalidArgumentError("Experiment video roles must contain path strings");
        fs::path relative;
        HM_ASSIGN_OR_RETURN(relative, resolve(values[index].as<std::string>()));
        if (!is_video(relative))
          return absl::InvalidArgumentError(
              "Configured experiment video is not a supported video file: " + relative.string());
        if (linked->insert(relative).second)
          HM_RETURN_IF_ERROR(link_input(source_game_directory / relative, candidate_game_directory, relative));
        values[index] = relative.generic_string();
      }
    }
  }
  return absl::OkStatus();
}

absl::Status link_auto_videos(
    const fs::path& source_game_directory,
    const fs::path& candidate_game_directory,
    std::set<fs::path>* linked,
    bool allow_linked_inputs = false) {
  std::vector<fs::path> directories{source_game_directory};
  std::error_code error;
  for (const auto& entry : fs::directory_iterator(source_game_directory, error)) {
    if (error)
      return absl::InternalError("Unable to inspect experiment game inputs: " + error.message());
    if (entry.is_directory() && !entry.is_symlink() &&
        std::regex_match(entry.path().filename().string(), kCameraDirectory)) {
      directories.push_back(entry.path());
    }
  }
  for (const fs::path& directory : directories) {
    for (const auto& entry : fs::directory_iterator(directory, error)) {
      if (error)
        return absl::InternalError("Unable to inspect experiment camera inputs: " + error.message());
      if (!entry.is_regular_file() || !is_video(entry.path()) ||
          (directory == source_game_directory &&
           !std::regex_match(entry.path().filename().string(), kRootCameraVideo))) {
        continue;
      }
      fs::path relative;
      HM_ASSIGN_OR_RETURN(
          relative,
          allow_linked_inputs ? linked_workspace_source(source_game_directory, entry.path())
                              : normalized_source(source_game_directory, entry.path()));
      if (!is_video(relative))
        return absl::InvalidArgumentError(
            "Auto-discovered experiment video resolves to a non-video file: " + entry.path().string());
      if (linked->insert(relative).second)
        HM_RETURN_IF_ERROR(link_input(source_game_directory / relative, candidate_game_directory, relative));
    }
  }
  return absl::OkStatus();
}

absl::Status link_calibration_assets(
    const fs::path& source_game_directory,
    const fs::path& candidate_game_directory,
    const std::set<fs::path>& linked_videos,
    bool allow_linked_inputs = false,
    std::set<fs::path>* linked_inputs = nullptr) {
  std::set<fs::path> directories{fs::path{}};
  for (const fs::path& video : linked_videos)
    directories.insert(video.parent_path());
  std::set<fs::path> linked_assets;
  std::error_code error;
  for (const fs::path& relative_directory : directories) {
    const fs::path source_directory = source_game_directory / relative_directory;
    for (const auto& entry : fs::directory_iterator(source_directory, error)) {
      if (error)
        return absl::InternalError("Unable to inspect camera calibration assets: " + error.message());
      if (!entry.is_regular_file() || !std::regex_match(entry.path().filename().string(), kCalibrationAsset)) {
        continue;
      }
      fs::path relative;
      HM_ASSIGN_OR_RETURN(
          relative,
          allow_linked_inputs ? linked_workspace_source(source_game_directory, entry.path(), true)
                              : normalized_source(source_game_directory, entry.path(), true));
      if (!std::regex_match(relative.filename().string(), kCalibrationAsset))
        return absl::InvalidArgumentError(
            "Experiment calibration asset resolves to a reserved file: " + entry.path().string());
      if (linked_assets.insert(relative).second) {
        HM_RETURN_IF_ERROR(link_input(source_game_directory / relative, candidate_game_directory, relative));
        if (linked_inputs)
          linked_inputs->insert(relative);
      }
    }
  }
  return absl::OkStatus();
}

bool input_stage_is_stale(YAML::Node config) {
  return config["hstream_ui"]["stitching_calibration"]["stale_from"].as<std::string>("") == "input";
}

void promote_generated_video_roles(YAML::Node config) {
  YAML::Node ui_roles = config["hstream_ui"]["video_roles"];
  const YAML::Node videos = config["game"]["videos"];
  const bool ui_left = ui_roles["left"] && ui_roles["left"].IsSequence() && ui_roles["left"].size() > 0;
  const bool ui_right = ui_roles["right"] && ui_roles["right"].IsSequence() && ui_roles["right"].size() > 0;
  if (!ui_left && !ui_right && videos && videos.IsMap()) {
    if (videos["left"])
      ui_roles["left"] = YAML::Clone(videos["left"]);
    if (videos["right"])
      ui_roles["right"] = YAML::Clone(videos["right"]);
  }
}

void remove_downstream_generation(YAML::Node config) {
  YAML::Node stitching = config["stitching"];
  if (stitching && stitching.IsMap()) {
    stitching.remove("control_points");
    stitching.remove("generated_field_mask_post_stitch_rotate_degrees");
  }
  YAML::Node game_stitching = config["game"]["stitching"];
  if (game_stitching && game_stitching.IsMap())
    game_stitching.remove("control_points");
  YAML::Node rink = config["rink"];
  if (!rink || !rink.IsMap()) {
    config["rink"] = YAML::Node(YAML::NodeType::Map);
    rink = config["rink"];
  }
  if (rink.IsMap()) {
    for (const char* key :
         {"stitched_output_generation",
          "stitched_output_persisted_rotation_degrees",
          "stitched_output_pending_generation",
          "stitched_output_pending_authorization_id",
          "stitched_output_pending_owner_process",
          "stitched_output_pending_previous_generation",
          "stitched_output_pending_previous_authorization_id",
          "stitched_output_pending_previous_owner_process",
          "stitched_output_pending_completed_scoreboard_polygon",
          "stitched_output_pending_scoreboard_polygon_invalidated",
          "ice_contours_mask_count",
          "ice_contours_mask_centroid",
          "ice_contours_combined_bbox"}) {
      rink.remove(key);
    }
    YAML::Node scoreboard = rink["scoreboard"];
    if (!scoreboard || !scoreboard.IsMap()) {
      rink["scoreboard"] = YAML::Node(YAML::NodeType::Map);
      scoreboard = rink["scoreboard"];
    }
    scoreboard["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
  }
  if (config["pipeline"]["hmplaycropper"].IsMap())
    config["pipeline"]["hmplaycropper"].remove("scoreboard-perspective-polygon");
}

absl::StatusOr<std::string> reusable_selection_fingerprint(
    const YAML::Node& config,
    const StitchingExperimentSettings& settings) {
  if (settings.camera) {
    hm::stitching::CameraSourceStarts starts;
    const YAML::Node stitching = config["stitching"];
    HM_ASSIGN_OR_RETURN(
        starts,
        hm::stitching::ReadCameraSourceStarts(
            stitching && stitching.IsMap() ? stitching["input_start_times"] : YAML::Node()));
    hm::stitching::CameraFrameFlips flips;
    HM_ASSIGN_OR_RETURN(
        flips,
        hm::stitching::ReadCameraFrameFlips(
            stitching && stitching.IsMap() ? stitching["input_cameras"] : YAML::Node()));
    if (starts != settings.camera->input_start_times ||
        flips != hm::stitching::FrameFlips(settings.camera->input_cameras))
      return std::string();
  }
  std::string fingerprint;
  HM_ASSIGN_OR_RETURN(fingerprint, hm::stitching::player_frame_selection_fingerprint(config));
  if (fingerprint.empty())
    return fingerprint;
  const YAML::Node selection = config["stitching"]["calibration_frame_selection"];
  if (selection["selected"].size() != static_cast<size_t>(settings.frame_count))
    return std::string();
  const YAML::Node inputs = config["stitching"]["calibration_frame_inputs_fingerprint"];
  if (inputs && (!inputs.IsScalar() || inputs.as<std::string>() != fingerprint))
    return absl::FailedPreconditionError("The saved frame input cache reference does not match its selection");
  const std::string anchor = selection["context"]["decode_anchor_ns"].as<std::string>();
  uint64_t anchor_ns = 0;
  const auto parsed = std::from_chars(anchor.data(), anchor.data() + anchor.size(), anchor_ns);
  if (parsed.ec != std::errc() || parsed.ptr != anchor.data() + anchor.size())
    return absl::InvalidArgumentError("The saved player frames have an invalid decode anchor");
  try {
    const auto wrapped = selection["context"]["scan_reference_ns"];
    const bool same_reference = wrapped
        ? wrapped.as<int64_t>() == hm::stitch_frame_time_to_nanoseconds(settings.stitch_frame_time)
        : static_cast<int64_t>(anchor_ns) == hm::stitch_frame_time_to_nanoseconds(settings.stitch_frame_time);
    if (!same_reference)
      return absl::FailedPreconditionError(
          "The saved player frames fix the reference time. Restore that time or explicitly change the frame count; "
          "the saved selection was preserved.");
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError("Invalid candidate reference time: " + std::string(error.what()));
  }
  return fingerprint;
}

absl::Status configure_candidate(
    YAML::Node config,
    StitchingExperimentSettings& settings,
    const std::string& invalidation_id) {
  hm::stitching::CameraSourceStarts previous_starts;
  HM_ASSIGN_OR_RETURN(previous_starts, hm::stitching::ReadCameraSourceStarts(config["stitching"]["input_start_times"]));
  hm::stitching::CameraFrameFlips flips;
  HM_ASSIGN_OR_RETURN(flips, hm::stitching::ReadCameraFrameFlips(config["stitching"]["input_cameras"]));
  const bool flips_changed = settings.camera && flips != hm::stitching::FrameFlips(settings.camera->input_cameras);
  const bool stale_input = input_stage_is_stale(config);
  if (flips_changed)
    settings.manual_control_points.reset();
  if (!flips_changed && !stale_input)
    promote_generated_video_roles(config);
  const bool source_frames_changed =
      settings.camera && (previous_starts != settings.camera->input_start_times || flips_changed);
  if (source_frames_changed)
    hm::stitching::InvalidateStitchingSourceInputs(config);
  std::string selection;
  HM_ASSIGN_OR_RETURN(selection, reusable_selection_fingerprint(config, settings));
  config["stitching"]["calibration_frame_count"] = settings.frame_count;
  if (settings.camera) {
    auto snapshot = *settings.camera;
    for (auto& [source, values] : snapshot.input_cameras)
      values.frozen = true;
    hm::stitching::write_stitch_camera_selection(config, snapshot);
    config["stitching"]["auto_input_lens_frozen"] = snapshot.has_automatic_optics();
    config["hstream_ui"].remove("generated_stitching_backend_choices");
  }
  if (settings.manual_control_points) {
    config["stitching"]["manual_control_points"] = *settings.manual_control_points;
    config["hstream_ui"]["stitching_calibration"]["match_snapshot"] = *settings.manual_control_points;
  } else {
    config["stitching"].remove("manual_control_points");
    config["hstream_ui"]["stitching_calibration"].remove("match_snapshot");
  }
  if (settings.control_point_matcher) {
    config["stitching"]["control_point_matcher"] = *settings.control_point_matcher;
    // The accepted experiment choice must not be restored to an older UI value.
    config["hstream_ui"].remove("generated_stitching_backend_choices");
  }
  if (settings.control_point_filtering) {
    hm::stitching::write_control_point_filtering(config, *settings.control_point_filtering);
    config["hstream_ui"].remove("generated_control_point_filtering");
  }
  if (settings.control_point_selection) {
    config["stitching"]["control_point_selection"] = *settings.control_point_selection;
    config["hstream_ui"].remove("generated_control_point_selection");
  }
  if (settings.control_point_resolution) {
    config["stitching"]["control_point_resolution"] = *settings.control_point_resolution;
    config["hstream_ui"].remove("generated_control_point_resolution");
  }
  if (selection.empty()) {
    config["stitching"]["stitch_frame_time"] = settings.stitch_frame_time;
    config["stitching"].remove("calibration_frame_selection");
    config["stitching"].remove("calibration_frame_inputs_fingerprint");
  } else {
    // The exact persisted timestamp spelling (including absence) belongs to
    // the plan's source context. Solve settings do not replace these inputs.
    const auto reusable = hm::stitching::validate_player_frame_selection_sources(config);
    // A selection names its recordings by the path they had, so a renamed game
    // ends up here. Say what still works; which row to act on is the caller's to say.
    if (!reusable.ok())
      return absl::Status(
          reusable.code(),
          std::string(reusable.message()) +
              ". The saved frame selection cannot be reused; a candidate with a different frame count does not use it");
  }
  if (settings.rink_rotation_degrees.has_value()) {
    auto framing = hm::stitching::read_stitch_projection_framing(config);
    if (!framing.ok())
      return framing.status();
    framing->rotation_degrees[1] = (*settings.rink_rotation_degrees)[1];
    framing->rotation_degrees[2] = (*settings.rink_rotation_degrees)[2];
    framing->rotation_inherited = false;
    hm::stitching::write_stitch_projection_framing(config, *framing);
  }
  YAML::Node calibration = config["hstream_ui"]["stitching_calibration"];
  // A new candidate owns its own solve, never Main's pending view edit.
  calibration.remove("reframe");
  calibration["control_points"] = settings.control_points;
  calibration["frame_count"] = settings.frame_count;
  calibration["status"] = "pending";
  calibration["rink_mask_status"] = "pending";
  // A different source trim or orientation requires new calibration inputs.
  calibration["stale_from"] = source_frames_changed || stale_input ? "input" : "features";
  calibration["artifacts_invalidated"] = false;
  calibration["invalidation_id"] = invalidation_id;
  remove_downstream_generation(config);

  // The CLI reserves the immutable backend generation only after baseline,
  // user, game, and command-line layers have resolved to one effective tuple.
  // A copied game config alone cannot safely pre-reserve inherited choices.
  calibration.remove("backend_generation");
  return absl::OkStatus();
}

absl::Status write_config(const fs::path& path, const YAML::Node& config) {
  std::error_code error;
  const fs::file_status destination = fs::symlink_status(path, error);
  if (error && error != std::errc::no_such_file_or_directory)
    return absl::InternalError("Unable to inspect experiment config destination: " + error.message());
  if (!error && destination.type() != fs::file_type::not_found)
    return absl::AlreadyExistsError("Experiment config destination already exists: " + path.string());
  // Initial workspace publication must remain exclusive. The shared owned-file
  // writer uses O_EXCL/O_NOFOLLOW, writes every byte, and fsyncs the same inode.
  // Its parent entry is made durable by the workspace directory barrier below.
  return hm::stitching::write_owned_directory_marker(
      path.parent_path(), path.filename().string(), YAML::Dump(config) + '\n');
}

absl::Status sync_workspace_directory(const hm::stitching::PinnedDirectory& directory) {
  if (::fsync(directory.descriptor()) != 0)
    return absl::InternalError(
        "Unable to sync experiment workspace directory: " + std::system_category().message(errno));
  return absl::OkStatus();
}

absl::Status sync_workspace_directory_tree(const hm::stitching::PinnedDirectory& directory) {
  std::error_code error;
  for (fs::directory_iterator entry(directory.path(), error), end; entry != end && !error; entry.increment(error)) {
    const auto type = entry->symlink_status(error).type();
    if (error)
      break;
    // Media and calibration sidecars are links. Sync their directory entries,
    // never open, read, or sync the original recording/sidecar targets.
    if (type != fs::file_type::directory)
      continue;
    auto child = directory.OpenChild(entry->path().filename().string(), "experiment workspace subdirectory");
    if (!child.ok())
      return child.status();
    if (!child->has_value())
      return absl::AbortedError("Experiment workspace directory changed before durable publication");
    HM_RETURN_IF_ERROR(sync_workspace_directory_tree(**child));
  }
  if (error)
    return absl::InternalError("Unable to inspect experiment workspace directories: " + error.message());
  return sync_workspace_directory(directory);
}

absl::StatusOr<std::vector<hm::stitching::PinnedDirectory>> pin_workspace_ancestors(const fs::path& experiment_root) {
  std::error_code error;
  const fs::path root = fs::canonical(experiment_root, error);
  if (error)
    return absl::InternalError("Unable to resolve experiment workspace root: " + error.message());
  auto filesystem_root = hm::stitching::PinnedDirectory::Open(root.root_path(), "experiment filesystem root");
  if (!filesystem_root.ok())
    return filesystem_root.status();
  std::vector<hm::stitching::PinnedDirectory> ancestors;
  ancestors.push_back(std::move(*filesystem_root));
  for (const auto& component : root.relative_path()) {
    auto child = ancestors.back().OpenChild(component.string(), "experiment workspace ancestor");
    if (!child.ok())
      return child.status();
    if (!child->has_value())
      return absl::AbortedError("Experiment workspace ancestor disappeared before publication");
    ancestors.push_back(std::move(**child));
  }
  return ancestors;
}

void copy_node(YAML::Node destination, const YAML::Node& source, const char* key) {
  if (source && source.IsMap() && source[key] && source[key].IsDefined())
    destination[key] = YAML::Clone(source[key]);
  else if (destination && destination.IsMap())
    destination.remove(key);
}

absl::Status copy_match_bundles(const fs::path& source, const fs::path& destination, const YAML::Node& config) {
  std::string manual;
  HM_ASSIGN_OR_RETURN(manual, hm::stitching::manual_control_point_fingerprint(config));
  if (!manual.empty())
    HM_RETURN_IF_ERROR(hm::stitching::CopyCalibrationMatches(source, destination, manual));
  const YAML::Node snapshot = config["hstream_ui"]["stitching_calibration"]["match_snapshot"];
  if (snapshot && !snapshot.IsNull()) {
    const auto fingerprint = snapshot.as<std::string>();
    if (fingerprint != manual)
      HM_RETURN_IF_ERROR(hm::stitching::CopyCalibrationMatches(source, destination, fingerprint));
  }
  return absl::OkStatus();
}

absl::Status reconcile_selected_video_paths(
    YAML::Node current,
    const YAML::Node& selected,
    const fs::path& game_directory,
    bool require_playlists = false) {
  const YAML::Node selection = selected["stitching"]["calibration_frame_selection"];
  if (!require_playlists && (!selection || selection.IsNull()))
    return absl::OkStatus();
  std::error_code error;
  const fs::path directory = fs::absolute(game_directory, error).lexically_normal();
  if (error)
    return absl::InvalidArgumentError("Unable to resolve the selected game's directory: " + error.message());
  for (const char* role : {"left", "right"}) {
    const YAML::Node selected_paths = selected["game"]["videos"][role];
    if (!selected_paths.IsSequence() || selected_paths.size() == 0)
      return absl::InvalidArgumentError("Selected player frames require a resolved camera playlist");
    std::vector<fs::path> relative_paths;
    for (const auto& value : selected_paths) {
      if (!value.IsScalar())
        return absl::InvalidArgumentError("Selected camera chapters must be paths");
      const fs::path relative = fs::path(value.as<std::string>()).lexically_normal();
      if (relative.empty() || relative == "." || relative.is_absolute() || *relative.begin() == "..")
        return absl::InvalidArgumentError("Selected camera chapters must remain inside the game");
      relative_paths.push_back(relative);
    }
    for (const auto& section : {std::make_pair("game", "videos"), std::make_pair("hstream_ui", "video_roles")}) {
      const YAML::Node values = current;
      const YAML::Node root = values[section.first];
      if (!root || !root.IsMap())
        continue;
      const YAML::Node roles = root[section.second];
      if (!roles || !roles.IsMap())
        continue;
      YAML::Node paths = roles[role];
      if (!paths || paths.IsNull() || (paths.IsSequence() && paths.size() == 0))
        continue;
      if (!paths.IsSequence() || paths.size() != relative_paths.size())
        return absl::AbortedError("The selected game's camera playlist differs from the player-frame candidate");
      const bool preserve_order = std::string(section.first) == "game";
      std::set<size_t> matched;
      for (size_t index = 0; index < paths.size(); ++index) {
        if (!paths[index].IsScalar())
          return absl::InvalidArgumentError("The selected game's camera chapters must be paths");
        const fs::path path = (directory / paths[index].as<std::string>()).lexically_normal();
        std::optional<size_t> match;
        for (size_t candidate = 0; candidate < relative_paths.size(); ++candidate) {
          // Preserve resolved playlist order. UI roles may precede the runner's
          // chapter sorting, so only normalize their spellings, never their order.
          if (matched.count(candidate) || (preserve_order && candidate != index))
            continue;
          const fs::path expected = directory / relative_paths[candidate];
          // Identical paths need no media access: existing artifacts can still
          // be promoted while their original recordings are unavailable.
          error.clear();
          if (path == expected || (fs::equivalent(path, expected, error) && !error)) {
            match = candidate;
            break;
          }
        }
        if (!match)
          return absl::AbortedError("The selected game's camera input differs from the player-frame candidate");
        matched.insert(*match);
        paths[index] = relative_paths[*match].generic_string();
      }
    }
  }
  return absl::OkStatus();
}

// A new orientation solve may exchange Auto sides. Verify its bindings against
// the operator's roles or the recording groups that the runner would discover.
absl::Status reconcile_oriented_video_paths(YAML::Node current, const YAML::Node& selected, const fs::path& game) {
  auto roles = current["hstream_ui"]["video_roles"];
  auto videos = current["game"]["videos"];
  const auto assigned = [](const YAML::Node& paths) { return paths.IsSequence() && paths.size() > 0; };
  const bool explicit_left = assigned(roles["left"]), explicit_right = assigned(roles["right"]);
  if (!explicit_left && !explicit_right && (assigned(roles["center"]) || assigned(videos["center"])))
    return absl::AbortedError("The selected game now uses a Center recording");
  const bool bound = (explicit_left || assigned(videos["left"])) && (explicit_right || assigned(videos["right"]));
  if (bound && (explicit_left || explicit_right))
    return reconcile_selected_video_paths(current, selected, game, true);

  hm::stitching::VideosDict groups;
  HM_ASSIGN_OR_RETURN(groups, hm::stitching::get_available_videos(fs::absolute(game).string(), false, &current));
  if (groups.count("stitched") && groups.size() == 1 && !explicit_left && !explicit_right)
    return absl::AbortedError("The selected game now uses a panorama recording");
  groups.erase("stitched");
  const bool named = groups.count("left") || groups.count("right");
  if (bound && (groups.empty() || named))
    return reconcile_selected_video_paths(current, selected, game, true);
  if (!named && (groups.size() != 2 || explicit_left || explicit_right))
    return absl::AbortedError("The selected game's camera playlists cannot be resolved");

  YAML::Node expected = YAML::Clone(current);
  auto expected_videos = expected["game"]["videos"];
  auto group = groups.begin();
  for (const char* role : {"left", "right"}) {
    expected_videos.remove(role);
    if (assigned(roles[role]))
      continue;
    auto found = named ? groups.find(role) : group++;
    if (found == groups.end())
      return absl::AbortedError("The selected game's camera playlist could not be found");
    for (const auto& chapter : found->second)
      expected_videos[role].push_back(chapter.second);
  }
  auto matched = reconcile_selected_video_paths(expected, selected, game, true);
  if (!named && absl::IsAborted(matched)) {
    const auto left = YAML::Clone(expected_videos["left"]);
    expected_videos["left"] = YAML::Clone(expected_videos["right"]);
    expected_videos["right"] = left;
    matched = reconcile_selected_video_paths(expected, selected, game, true);
  }
  if (matched.ok() && (explicit_left || explicit_right))
    current["hstream_ui"]["video_roles"] = YAML::Clone(expected["hstream_ui"]["video_roles"]);
  return matched;
}

absl::Status copy_selected_frame_inputs(
    YAML::Node config,
    const YAML::Node& source_config,
    const fs::path& source_directory,
    const fs::path& candidate_directory,
    bool freeze_camera) {
  hm::stitching::CameraSourceStarts candidate_starts, selected_starts;
  HM_ASSIGN_OR_RETURN(
      candidate_starts, hm::stitching::ReadCameraSourceStarts(config["stitching"]["input_start_times"]));
  const YAML::Node source_stitching = source_config["stitching"];
  HM_ASSIGN_OR_RETURN(
      selected_starts,
      hm::stitching::ReadCameraSourceStarts(
          source_stitching && source_stitching.IsMap() ? source_stitching["input_start_times"] : YAML::Node()));
  hm::stitching::CameraFrameFlips candidate_flips, selected_flips;
  HM_ASSIGN_OR_RETURN(candidate_flips, hm::stitching::ReadCameraFrameFlips(config["stitching"]["input_cameras"]));
  HM_ASSIGN_OR_RETURN(
      selected_flips,
      hm::stitching::ReadCameraFrameFlips(
          source_stitching && source_stitching.IsMap() ? source_stitching["input_cameras"] : YAML::Node()));
  if (candidate_flips != selected_flips)
    return absl::FailedPreconditionError("Saved player frames use different camera flips. Select a new frame set.");
  if (candidate_starts != selected_starts)
    return absl::FailedPreconditionError(
        "Saved player frames use different camera starts. Remove that frame-count group or choose another frame count.");
  YAML::Node localized = YAML::Clone(source_config);
  YAML::Node videos = localized["game"]["videos"];
  for (const char* role : {"left", "right"}) {
    YAML::Node paths = videos[role];
    if (!paths.IsSequence() || paths.size() == 0)
      return absl::InvalidArgumentError("The selected frames have no resolved camera playlist");
    for (size_t index = 0; index < paths.size(); ++index) {
      const fs::path path = paths[index].as<std::string>();
      const fs::path relative = path.is_absolute() ? path.lexically_relative(source_directory) : path;
      if (relative.empty() || relative.is_absolute() || *relative.begin() == "..")
        return absl::InvalidArgumentError("A selected camera path cannot be localized to the candidate");
      std::error_code error;
      if (!fs::equivalent(source_directory / relative, candidate_directory / relative, error) || error)
        return absl::AbortedError("Candidate media differ from the saved frame selection");
      paths[index] = relative.generic_string();
    }
  }
  // Existing explicit roles/order and synchronization must agree; only missing
  // resolved fields may be filled from the selection owner.
  HM_RETURN_IF_ERROR(reconcile_selected_video_paths(config, localized, candidate_directory));
  const auto offsets_for = [](const YAML::Node& values) {
    const YAML::Node game = values["game"];
    const YAML::Node game_stitching = game && game.IsMap() ? game["stitching"] : YAML::Node();
    const YAML::Node game_offsets =
        game_stitching && game_stitching.IsMap() ? game_stitching["frame_offsets"] : YAML::Node();
    if (game_offsets && !game_offsets.IsNull())
      return game_offsets;
    const YAML::Node stitching = values["stitching"];
    return stitching && stitching.IsMap() ? stitching["frame_offsets"] : YAML::Node();
  };
  const YAML::Node source_offsets = offsets_for(source_config);
  const YAML::Node current_offsets = offsets_for(config);
  for (const char* role : {"left", "right"}) {
    if (current_offsets && current_offsets[role] &&
        current_offsets[role].as<double>() != source_offsets[role].as<double>())
      return absl::AbortedError("Candidate synchronization differs from the saved frame selection");
    config["hstream_ui"]["video_roles"][role] = YAML::Clone(videos[role]);
  }
  config["game"]["videos"] = YAML::Clone(videos);
  config["game"]["stitching"]["frame_offsets"] = YAML::Clone(source_offsets);
  copy_node(config["game"]["stitching"], source_config["game"]["stitching"], "input_start_times");
  config["stitching"].remove("frame_offsets");
  if (freeze_camera) {
    for (const char* key :
         {"camera_configs",
          "camera_config",
          "camera_fov",
          "input_lens",
          "camera_automation",
          "input_cameras",
          "input_start_times"})
      copy_node(config["stitching"], source_config["stitching"], key);
  }
  copy_node(config["stitching"], source_config["stitching"], "stitch_frame_time");
  copy_node(config["stitching"], source_config["stitching"], "calibration_frame_selection");
  copy_node(config["stitching"], source_config["stitching"], "calibration_frame_inputs_fingerprint");
  return hm::stitching::validate_player_frame_selection_sources(config);
}

absl::Status copy_selected_input_bundle(
    const fs::path& source_directory,
    const fs::path& candidate_directory,
    YAML::Node config) {
  const YAML::Node values = config;
  const YAML::Node stitching = values["stitching"];
  const YAML::Node selection = stitching && stitching.IsMap() ? stitching["calibration_frame_selection"] : YAML::Node();
  if (!selection || selection.IsNull())
    return absl::OkStatus();
  hm::stitching::PlayerFrameSelectionPlan plan;
  HM_ASSIGN_OR_RETURN(plan, hm::stitching::ParsePlayerFrameSelectionPlan(selection));
  const auto copied = hm::stitching::CopyPlayerFrameInputs(source_directory, candidate_directory, plan);
  const YAML::Node marker = stitching["calibration_frame_inputs_fingerprint"];
  if (marker && (!marker.IsScalar() || marker.as<std::string>() != plan.fingerprint))
    return absl::FailedPreconditionError("The saved frame input cache reference does not match its selection");
  if (absl::IsNotFound(copied) && (!marker || marker.IsNull()))
    return absl::OkStatus();
  HM_RETURN_IF_ERROR(copied);
  config["stitching"]["calibration_frame_inputs_fingerprint"] = plan.fingerprint;
  return absl::OkStatus();
}

absl::StatusOr<std::string> read_inspection_file(const fs::path& path, size_t limit) {
  std::error_code error;
  const auto status = fs::symlink_status(path, error);
  if (error == std::errc::no_such_file_or_directory || status.type() == fs::file_type::not_found)
    return absl::NotFoundError("Calibration inspection file is missing: " + path.string());
  if (error || status.type() != fs::file_type::regular)
    return absl::FailedPreconditionError("Calibration inspection file must be a regular owned file");
  const auto size = fs::file_size(path, error);
  if (error)
    return absl::InternalError("Unable to size calibration inspection file");
  if (size > limit)
    return absl::ResourceExhaustedError("Calibration inspection file exceeds its byte limit");
  std::ifstream input(path, std::ios::binary);
  if (!input)
    return absl::InternalError("Unable to read calibration inspection file");
  // Promotion retains all pair images until staging. Allocate for their actual
  // payloads, not 4/5 MiB per file: resize() alone would retain that capacity.
  std::string bytes(static_cast<size_t>(size) + 1, '\0');
  input.read(bytes.data(), bytes.size());
  bytes.resize(input.gcount());
  if (input.bad())
    return absl::InternalError("Unable to read calibration inspection file");
  if (bytes.size() != size)
    return absl::AbortedError("Calibration inspection file changed while being read");
  return bytes;
}

// Called only inside Hugin's promotion callback, with source/destination
// artifact locks and destination config ownership already held.
absl::Status copy_frame_inspection_for_promotion(
    const fs::path& source_game,
    const fs::path& destination_game,
    const YAML::Node& selected_config) {
  const YAML::Node selection = selected_config["stitching"]["calibration_frame_selection"];
  const bool player_selected = selection && !selection.IsNull();
  const YAML::Node calibration = selected_config["hstream_ui"]["stitching_calibration"];
  const std::string owner = calibration["invalidation_id"].as<std::string>("");
  if (!std::regex_match(owner, std::regex("[A-Za-z0-9][A-Za-z0-9_.-]{0,159}")))
    return absl::InvalidArgumentError("Invalid calibration inspection owner during promotion");
  const fs::path source = source_game / "_hockeymon/calibration-frame-inspection" / owner;
  for (const auto& directory : {source.parent_path(), source}) {
    std::error_code error;
    const auto type = fs::symlink_status(directory, error).type();
    if (error == std::errc::no_such_file_or_directory || type == fs::file_type::not_found)
      return absl::OkStatus();
    if (error || type != fs::file_type::directory)
      return absl::FailedPreconditionError("Calibration inspection must remain in owned directories");
  }
  const size_t count = calibration["frame_count"].as<size_t>(0);
  if (count == 0 || count > 16)
    return absl::FailedPreconditionError("Invalid promoted calibration inspection pair count");
  std::vector<std::pair<std::string, std::string>> files;
  if (!player_selected) {
    std::string manifest_bytes;
    auto manifest_file = read_inspection_file(source / "frames.yaml", 64 * 1024);
    if (absl::IsNotFound(manifest_file.status())) {
      std::error_code error;
      if (!fs::exists(source, error) && !error)
        return absl::OkStatus(); // Legacy candidate without inspection artifacts.
    }
    HM_ASSIGN_OR_RETURN(manifest_bytes, std::move(manifest_file));
    const YAML::Node manifest = YAML::Load(manifest_bytes);
    if (manifest["version"].as<int>(0) != 1 || manifest["invalidation_id"].as<std::string>("") != owner ||
        count != manifest["expected_pair_count"].as<size_t>(0) || !manifest["pairs"].IsSequence() ||
        manifest["pairs"].size() != count)
      return absl::FailedPreconditionError("Cannot promote incomplete or mismatched calibration frame inspection");
    files.emplace_back("frames.yaml", std::move(manifest_bytes));
    for (size_t index = 0; index < count; ++index) {
      if (manifest["pairs"][index]["index"].as<size_t>(16) != index)
        return absl::FailedPreconditionError("Invalid calibration frame inspection ordering");
      for (const char* camera : {"left", "right"}) {
        const std::string filename = std::string(camera) + "_" + std::to_string(index) + ".jpg";
        std::string contents;
        HM_ASSIGN_OR_RETURN(contents, read_inspection_file(source / filename, 4 * 1024 * 1024));
        files.emplace_back(filename, std::move(contents));
      }
    }
  }
  // Match pictures are optional for old candidates and failed/skipped pairs.
  // Players input bundles are shared across solves; these pictures are not.
  for (size_t index = 0; index < count; ++index) {
    for (const char* kind : {"points_", "matches_"}) {
      const std::string filename = std::string(kind) + std::to_string(index) + ".jpg";
      auto contents = read_inspection_file(source / filename, 5 * 1024 * 1024);
      if (absl::IsNotFound(contents.status()))
        continue;
      if (!contents.ok())
        return contents.status();
      files.emplace_back(filename, std::move(*contents));
    }
  }
  if (files.empty())
    return absl::OkStatus();
  const fs::path root = destination_game / "_hockeymon/calibration-frame-inspection";
  const fs::path destination = root / owner;
  std::error_code error;
  const auto root_type = fs::symlink_status(root, error).type();
  if (error && error != std::errc::no_such_file_or_directory)
    return absl::InternalError("Unable to inspect the destination calibration inspection directory");
  if (!error && root_type != fs::file_type::not_found && root_type != fs::file_type::directory)
    return absl::FailedPreconditionError("Destination calibration inspection directory must not be a symlink");
  error.clear();
  if (fs::exists(destination, error)) {
    if (fs::symlink_status(destination, error).type() != fs::file_type::directory || error)
      return absl::FailedPreconditionError("Destination calibration inspection owner is not a private directory");
    for (const auto& [name, contents] : files) {
      std::string existing;
      HM_ASSIGN_OR_RETURN(existing, read_inspection_file(destination / name, 5 * 1024 * 1024));
      if (existing != contents)
        return absl::FailedPreconditionError("A different calibration inspection already owns the destination ID");
    }
    return absl::OkStatus();
  }
  fs::create_directories(root, error);
  if (error)
    return absl::InternalError("Cannot create promoted calibration inspection directory: " + error.message());
  std::string pattern = (root / ".staging-XXXXXX").string();
  std::vector<char> writable(pattern.begin(), pattern.end());
  writable.push_back('\0');
  const char* created = ::mkdtemp(writable.data());
  if (!created)
    return absl::InternalError("Cannot stage promoted calibration inspection");
  const fs::path staging(created);
  struct Cleanup {
    fs::path path;
    ~Cleanup() {
      std::error_code ignored;
      fs::remove_all(path, ignored);
    }
  } cleanup{staging};
  for (const auto& [name, contents] : files) {
    std::ofstream output(staging / name, std::ios::binary);
    output.write(contents.data(), contents.size());
    output.close();
    if (!output)
      return absl::InternalError("Cannot write promoted calibration inspection");
    HM_RETURN_IF_ERROR(hm::stitching::fsync_stitch_path(staging / name));
  }
  HM_RETURN_IF_ERROR(hm::stitching::fsync_stitch_path(staging, true));
  fs::rename(staging, destination, error);
  if (error)
    return absl::InternalError("Cannot publish promoted calibration inspection: " + error.message());
  return hm::stitching::fsync_stitch_path(root, true);
}

} // namespace

absl::StatusOr<std::string> ReusableStitchingExperimentSelectionFingerprint(
    const fs::path& game_directory,
    const StitchingExperimentSettings& settings,
    bool advisory_read) {
  auto lock = advisory_read ? hm::stitching::GameConfigTransactionLock::TryAcquireSnapshot(game_directory)
                            : hm::stitching::GameConfigTransactionLock::Acquire(game_directory);
  if (!lock.ok())
    return lock.status();
  try {
    return reusable_selection_fingerprint(
        YAML::LoadFile((game_directory / "_hockeymon/config.yaml").string()), settings);
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Unable to read saved frame selection: " + std::string(error.what()));
  }
}

absl::StatusOr<std::optional<StitchingExperimentWorkspace>> MainStitchingExperimentWorkspace(
    const fs::path& game_directory,
    const StitchingExperimentSettings& displayed_settings,
    bool advisory_read) {
  auto lock = advisory_read ? hm::stitching::GameConfigTransactionLock::TryAcquireSnapshot(game_directory)
                            : hm::stitching::GameConfigTransactionLock::Acquire(game_directory);
  if (!lock.ok())
    return lock.status();
  try {
    YAML::Node config = YAML::LoadFile((game_directory / "_hockeymon/config.yaml").string());
    const YAML::Node calibration = config["hstream_ui"]["stitching_calibration"];
    std::string fingerprint;
    HM_ASSIGN_OR_RETURN(fingerprint, hm::stitching::player_frame_selection_fingerprint(config));
    if (fingerprint.empty() && calibration["status"].as<std::string>("") != "complete")
      return std::nullopt;
    StitchingExperimentSettings settings = displayed_settings;
    std::string manual;
    HM_ASSIGN_OR_RETURN(manual, hm::stitching::manual_control_point_fingerprint(config));
    settings.manual_control_points = manual.empty() ? std::nullopt : std::make_optional(manual);
    // This row describes the saved solve, not the current experiment controls.
    settings.control_point_selection = "legacy";
    settings.control_point_resolution.reset();
    settings.control_point_filtering.reset();
    settings.control_point_matcher.reset();
    settings.camera.reset();
    const YAML::Node claim = calibration["backend_generation"];
    const YAML::Node stitching = config["stitching"];
    YAML::Node saved_filter_config = YAML::Clone(config);
    if (calibration["status"].as<std::string>("") == "complete" && claim && claim.IsMap() &&
        claim["invalidation_id"].as<std::string>("") == calibration["invalidation_id"].as<std::string>("") &&
        claim["control_point_filtering"])
      saved_filter_config["stitching"]["control_point_filtering"] = YAML::Clone(claim["control_point_filtering"]);
    if (saved_filter_config["stitching"]["control_point_filtering"])
      HM_ASSIGN_OR_RETURN(
          settings.control_point_filtering, hm::stitching::read_control_point_filtering(saved_filter_config));
    YAML::Node saved_mode(YAML::NodeType::Undefined);
    if (stitching && stitching.IsMap() && stitching["control_point_selection"])
      saved_mode.reset(stitching["control_point_selection"]);
    if (calibration["status"].as<std::string>("") == "complete" && claim && claim.IsMap() &&
        claim["invalidation_id"].as<std::string>("") == calibration["invalidation_id"].as<std::string>("")) {
      // A claim predating this switch always describes the legacy algorithm.
      saved_mode =
          claim["control_point_selection"] ? YAML::Clone(claim["control_point_selection"]) : YAML::Node("legacy");
    }
    if (saved_mode && !saved_mode.IsNull()) {
      hm::stitching::ControlPointSelection mode;
      HM_ASSIGN_OR_RETURN(mode, hm::stitching::ParseControlPointSelection(saved_mode.as<std::string>()));
      settings.control_point_selection = hm::stitching::ControlPointSelectionName(mode);
    }
    // A missing key read from a const node is a node that cannot be reset. A game the CLI
    // calibrated alone has no size of its own beside the one its claim records.
    YAML::Node saved_resolution(YAML::NodeType::Undefined);
    if (stitching && stitching.IsMap() && stitching["control_point_resolution"])
      saved_resolution.reset(stitching["control_point_resolution"]);
    if (calibration["status"].as<std::string>("") == "complete" && claim && claim.IsMap() &&
        claim["invalidation_id"].as<std::string>("") == calibration["invalidation_id"].as<std::string>("") &&
        claim["control_point_resolution"]) {
      saved_resolution.reset(claim["control_point_resolution"]);
    }
    if (saved_resolution && !saved_resolution.IsNull()) {
      hm::stitching::ControlPointResolution resolution;
      HM_ASSIGN_OR_RETURN(resolution, hm::stitching::ParseControlPointResolution(saved_resolution.as<std::string>()));
      settings.control_point_resolution = hm::stitching::ControlPointResolutionName(resolution);
    }
    YAML::Node saved_matcher(YAML::NodeType::Undefined);
    if (stitching && stitching.IsMap() && stitching["control_point_matcher"])
      saved_matcher.reset(stitching["control_point_matcher"]);
    if (calibration["status"].as<std::string>("") == "complete" && claim && claim.IsMap() &&
        claim["invalidation_id"].as<std::string>("") == calibration["invalidation_id"].as<std::string>("") &&
        claim["control_point_matcher"]) {
      saved_matcher.reset(claim["control_point_matcher"]);
    }
    if (saved_matcher && !saved_matcher.IsNull()) {
      hm::stitching::ControlPointMatcher matcher;
      HM_ASSIGN_OR_RETURN(matcher, hm::stitching::ParseControlPointMatcher(saved_matcher.as<std::string>()));
      settings.control_point_matcher = hm::stitching::ControlPointMatcherName(matcher);
    }
    YAML::Node camera_config;
    camera_config["stitching"] = YAML::Clone(stitching);
    if (calibration["status"].as<std::string>("") == "complete" && claim && claim.IsMap() &&
        claim["invalidation_id"].as<std::string>("") == calibration["invalidation_id"].as<std::string>("") &&
        claim["camera_fov"])
      camera_config["stitching"] = YAML::Clone(claim);
    // Generation claims identify geometry; source policies remain recording configuration.
    if (stitching["camera_automation"])
      camera_config["stitching"]["camera_automation"] = YAML::Clone(stitching["camera_automation"]);
    HM_ASSIGN_OR_RETURN(settings.camera, hm::stitching::read_stitch_camera_selection(camera_config));
    settings.control_points = calibration["control_points"].as<int>(settings.control_points);
    settings.frame_count = fingerprint.empty()
        ? calibration["frame_count"].as<int>(settings.frame_count)
        : static_cast<int>(config["stitching"]["calibration_frame_selection"]["selected"].size());
    settings.stitch_frame_time = config["stitching"]["stitch_frame_time"].as<std::string>(settings.stitch_frame_time);
    // A game's file can hold the number a YAML 1.1 writer left of this time (common/RewrittenTime.h).
    // Experiment settings hold a time as it is spelled: the catalog stores at most -HH:MM:SS.mmm and
    // compares its rows as text, and a candidate's own check refuses a number.
    settings.stitch_frame_time =
        hm::RewrittenTimeSpelling(settings.stitch_frame_time).value_or(settings.stitch_frame_time);
    // The saved calibration owns its rink rotation like every other restored setting. An explicit
    // persisted override binds this row to those angles; an inherited selection shows "Saved setting".
    // Leaving the dialog controls' choice here misstates the solve and breaks duplicate detection,
    // which compares nullopt against values.
    hm::stitching::StitchProjectionFraming framing;
    HM_ASSIGN_OR_RETURN(framing, hm::stitching::read_stitch_projection_framing(config));
    settings.rink_rotation_degrees =
        framing.rotation_inherited ? std::nullopt : std::optional<std::array<double, 3>>(framing.rotation_degrees);
    if (!fingerprint.empty() && !config["stitching"]["calibration_frame_selection"]["context"]["scan_clock"]) {
      const uint64_t anchor =
          config["stitching"]["calibration_frame_selection"]["context"]["decode_anchor_ns"].as<uint64_t>();
      if (anchor >= 24ULL * 3600ULL * 1000000000ULL || anchor % 1000000ULL != 0)
        return absl::InvalidArgumentError("The main calibration frame selection has an invalid reference time");
      char timestamp[13];
      const uint64_t seconds = anchor / 1000000000ULL;
      std::snprintf(
          timestamp,
          sizeof(timestamp),
          "%02u:%02u:%02u.%03u",
          static_cast<unsigned>(seconds / 3600),
          static_cast<unsigned>((seconds / 60) % 60),
          static_cast<unsigned>(seconds % 60),
          static_cast<unsigned>((anchor / 1000000ULL) % 1000));
      settings.stitch_frame_time = timestamp;
    }
    return StitchingExperimentWorkspace{
        .root = game_directory.parent_path(),
        .game_directory = game_directory,
        .game_id = game_directory.filename().string(),
        .invalidation_id = calibration["invalidation_id"].as<std::string>(""),
        .settings = settings};
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Unable to inspect the main calibration: " + std::string(error.what()));
  }
}

static absl::StatusOr<StitchingExperimentWorkspace> create_workspace(
    const fs::path& source_game_directory,
    const fs::path& experiment_root,
    const StitchingExperimentSettings& settings,
    int sequence,
    bool allow_linked_inputs,
    std::optional<bool> refresh_camera_metadata = std::nullopt) {
  if (settings.control_point_matcher) {
    if (settings.control_point_matcher->empty())
      return absl::InvalidArgumentError("An explicit experiment control-point matcher must not be empty");
    HM_RETURN_IF_ERROR(hm::stitching::ParseControlPointMatcher(*settings.control_point_matcher).status());
  }
  if (settings.camera) {
    YAML::Node check;
    hm::stitching::write_stitch_camera_selection(check, *settings.camera);
    HM_RETURN_IF_ERROR(hm::stitching::read_stitch_camera_selection(check).status());
  }
  if (settings.control_points <= 0 || settings.frame_count <= 0 || sequence <= 0)
    return absl::InvalidArgumentError("Stitching experiment counts and sequence must be positive");
  if (settings.control_point_selection) {
    if (settings.control_point_selection->empty())
      return absl::InvalidArgumentError("An explicit experiment control-point selection must not be empty");
    const auto selection = hm::stitching::ParseControlPointSelection(*settings.control_point_selection);
    if (!selection.ok())
      return selection.status();
  }
  if (settings.control_point_resolution) {
    if (settings.control_point_resolution->empty())
      return absl::InvalidArgumentError("An explicit experiment control-point resolution must not be empty");
    const auto resolution = hm::stitching::ParseControlPointResolution(*settings.control_point_resolution);
    if (!resolution.ok())
      return resolution.status();
  }
  if (settings.manual_control_points) {
    YAML::Node requested;
    requested["stitching"]["manual_control_points"] = *settings.manual_control_points;
    const auto fingerprint = hm::stitching::manual_control_point_fingerprint(requested);
    if (!fingerprint.ok())
      return fingerprint.status();
  }
  try {
    (void)hm::stitch_frame_time_to_nanoseconds(settings.stitch_frame_time);
  } catch (const std::exception& exception) {
    return absl::InvalidArgumentError(std::string("Invalid stitching experiment start frame: ") + exception.what());
  }
  // The parser also reads the number a YAML 1.1 writer left of a time. Settings are given the spelling where
  // they are taken from a game's file; a number that reaches a candidate any other way is refused, as it was.
  if (hm::RewrittenTimeSpelling(settings.stitch_frame_time))
    return absl::InvalidArgumentError(
        "Invalid stitching experiment start frame: Expected HH:MM:SS or HH:MM:SS.mmm: " + settings.stitch_frame_time);
  std::error_code error;
  if (!fs::is_directory(source_game_directory, error) || error)
    return absl::NotFoundError("Select an existing game directory for stitching experiments");
  const fs::path source_config = source_game_directory / "_hockeymon/config.yaml";
  if (!fs::is_regular_file(source_config, error) || error)
    return absl::NotFoundError("The selected game has no config.yaml");
  fs::create_directories(experiment_root, error);
  if (error)
    return absl::InternalError("Unable to create stitching experiment root: " + error.message());
  std::vector<hm::stitching::PinnedDirectory> ancestors;
  HM_ASSIGN_OR_RETURN(ancestors, pin_workspace_ancestors(experiment_root));
  const auto& session = ancestors.back();

  const std::string game_id = source_game_directory.filename().string() + "-stitch-exp-" + std::to_string(sequence);
  const fs::path candidate = experiment_root / game_id;
  const fs::path pinned_candidate_path = session.path() / game_id;
  const bool created = fs::create_directory(pinned_candidate_path, error);
  if (!created && !error)
    return absl::AlreadyExistsError("Duplicate stitching experiment workspace: " + candidate.string());
  if (error)
    return absl::InternalError("Unable to create stitching experiment workspace: " + error.message());
  auto pinned_candidate = session.OpenChild(game_id, "new experiment workspace");
  if (!pinned_candidate.ok())
    return pinned_candidate.status();
  if (!pinned_candidate->has_value())
    return absl::AbortedError("New experiment workspace disappeared before publication");
  const fs::path workspace_path = (**pinned_candidate).path();
  HM_RETURN_IF_ERROR(hm::game_storage::EnsureStateDirectory(workspace_path));
  struct CleanupCandidate {
    const hm::stitching::PinnedDirectory& parent;
    const hm::stitching::PinnedDirectory& directory;
    std::string name;
    bool retain{false};
    ~CleanupCandidate() {
      if (!retain)
        (void)hm::stitching::remove_pinned_directory(parent, name, directory);
    }
  } cleanup{session, **pinned_candidate, game_id};

  try {
    YAML::Node config = YAML::LoadFile(source_config.string());
    if (!config || !config.IsMap())
      return absl::InvalidArgumentError("The selected game config must contain a YAML map");
    hm::stitching::restore_generated_stitching_backend_choices(config);
    // A candidate made from the game carries the game's calibration inputs as its operator last
    // saved them, which the copied settings already hold where the game keeps that record, and as
    // they are now where it keeps none yet. A candidate made with linked inputs keeps what its
    // source's settings carry and gets nothing here: a copy of another candidate, whose own
    // settings are not the game's; a copy of the Main calibration's row; and the game and the
    // candidates Stream Studio's job stages, which are copies of one document.
    if (!allow_linked_inputs && !hm::stitching::RecordedStitchingCalibrationInputs(config).IsDefined())
      hm::stitching::RecordSavedStitchingCalibrationInputs(config);
    StitchingExperimentSettings frozen_settings = settings;
    const YAML::Node source_stitching = static_cast<const YAML::Node&>(config)["stitching"];
    const YAML::Node source_matcher = source_stitching && source_stitching.IsMap()
        ? source_stitching["control_point_matcher"]
        : YAML::Node(YAML::NodeType::Undefined);
    if (settings.control_point_matcher || (source_matcher && !source_matcher.IsNull())) {
      hm::stitching::ControlPointMatcher matcher;
      HM_ASSIGN_OR_RETURN(
          matcher,
          hm::stitching::ParseControlPointMatcher(
              settings.control_point_matcher ? *settings.control_point_matcher : source_matcher.as<std::string>()));
      frozen_settings.control_point_matcher = hm::stitching::ControlPointMatcherName(matcher);
    }
    if (!settings.control_point_filtering && source_stitching && source_stitching["control_point_filtering"])
      HM_ASSIGN_OR_RETURN(frozen_settings.control_point_filtering, hm::stitching::read_control_point_filtering(config));
    const YAML::Node source_resolution = source_stitching && source_stitching.IsMap()
        ? source_stitching["control_point_resolution"]
        : YAML::Node(YAML::NodeType::Undefined);
    if (settings.control_point_resolution || (source_resolution && !source_resolution.IsNull())) {
      hm::stitching::ControlPointResolution resolution;
      HM_ASSIGN_OR_RETURN(
          resolution,
          hm::stitching::ParseControlPointResolution(
              settings.control_point_resolution ? *settings.control_point_resolution
                                                : source_resolution.as<std::string>()));
      frozen_settings.control_point_resolution = hm::stitching::ControlPointResolutionName(resolution);
    }
    hm::stitching::ControlPointSelection match_selection;
    if (settings.control_point_selection) {
      HM_ASSIGN_OR_RETURN(
          match_selection, hm::stitching::ParseControlPointSelection(*settings.control_point_selection));
    } else {
      HM_ASSIGN_OR_RETURN(match_selection, hm::stitching::read_control_point_selection(config));
    }
    frozen_settings.control_point_selection = hm::stitching::ControlPointSelectionName(match_selection);
    std::set<fs::path> linked;
    HM_RETURN_IF_ERROR(
        link_configured_videos(config, source_game_directory, workspace_path, &linked, allow_linked_inputs));
    if (!allow_linked_inputs || linked.empty())
      HM_RETURN_IF_ERROR(link_auto_videos(source_game_directory, workspace_path, &linked, allow_linked_inputs));
    if (linked.size() < 2)
      return absl::FailedPreconditionError("Stitching experiments require at least two camera videos");
    HM_RETURN_IF_ERROR(link_calibration_assets(source_game_directory, workspace_path, linked, allow_linked_inputs));
    // Desktop callers already resolved their controls. Worker candidates must
    // first bind authorized media, then import optics from those private aliases.
    // A present false flag resolves unfrozen sources but honors a saved snapshot;
    // true matches Qt's explicit-edit refresh of an existing frozen source.
    if (refresh_camera_metadata.has_value() && frozen_settings.camera) {
      auto metadata_config = YAML::Clone(config);
      hm::baseline_config::BaselineConfig baseline;
      HM_ASSIGN_OR_RETURN(baseline, hm::baseline_config::load());
      const auto effective_stitching =
          hm::config::MergeNodes(YAML::Clone(baseline.values["stitching"]), YAML::Clone(config["stitching"]), false);
      // Qt resolves profile defaults and recording-mode matches from baseline
      // plus game overrides. Copy only that catalog into the metadata reader;
      // its playlists must remain the validated private aliases above.
      metadata_config["stitching"]["camera_configs"] = YAML::Clone(effective_stitching["camera_configs"]);
      if (*refresh_camera_metadata)
        metadata_config["stitching"].remove("auto_input_lens_frozen");
      frozen_settings.camera =
          hm::stitching::ReadAutoInputLensForGame(workspace_path, metadata_config, *frozen_settings.camera).camera;
    }
    if (frozen_settings.camera)
      for (auto& [source, values] : frozen_settings.camera->input_cameras)
        values.frozen = true;
    const std::string invalidation_id = "stitch-experiment-" + std::to_string(::getpid()) + "-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(sequence);
    HM_RETURN_IF_ERROR(configure_candidate(config, frozen_settings, invalidation_id));
    HM_RETURN_IF_ERROR(copy_selected_input_bundle(source_game_directory, workspace_path, config));
    HM_RETURN_IF_ERROR(copy_match_bundles(source_game_directory, workspace_path, config));
    if (frozen_settings.manual_control_points) {
      hm::stitching::CalibrationMatchSet matches;
      HM_ASSIGN_OR_RETURN(
          matches, hm::stitching::LoadCalibrationMatches(workspace_path, *frozen_settings.manual_control_points));
      if (!matches.manual)
        return absl::InvalidArgumentError("Manual control points must reference an edited match set");
      HM_RETURN_IF_ERROR(
          hm::stitching::ValidateCalibrationMatchInputs(matches, config, workspace_path, frozen_settings.frame_count));
    }
    HM_RETURN_IF_ERROR(write_config(workspace_path / "_hockeymon/config.yaml", config));
    HM_RETURN_IF_ERROR(hm::game_storage::RefreshManifest(workspace_path, "stitching-experiment"));
    HM_RETURN_IF_ERROR(sync_workspace_directory_tree(**pinned_candidate));
    // Candidate and session names must survive with their config and media-link
    // hierarchy before a later catalog Save may advertise the queued row. Qt
    // can create the session itself, so sync its existing parent links too.
    for (auto ancestor = ancestors.rbegin(); ancestor != ancestors.rend(); ++ancestor)
      HM_RETURN_IF_ERROR(sync_workspace_directory(*ancestor));
    cleanup.retain = true;
    return StitchingExperimentWorkspace{
        .root = experiment_root,
        .game_directory = candidate,
        .game_id = game_id,
        .invalidation_id = invalidation_id,
        .settings = frozen_settings,
    };
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError(
        "Unable to prepare stitching experiment config: " + std::string(exception.what()));
  }
}

absl::StatusOr<StitchingExperimentWorkspace> CreateStitchingExperimentWorkspace(
    const fs::path& source_game_directory,
    const fs::path& experiment_root,
    const StitchingExperimentSettings& settings,
    int sequence) {
  return create_workspace(source_game_directory, experiment_root, settings, sequence, false);
}

absl::StatusOr<StitchingExperimentWorkspace> CreateStagedStitchingExperimentWorkspace(
    const fs::path& source_game_directory,
    const fs::path& experiment_root,
    const StitchingExperimentSettings& settings,
    int sequence,
    const std::vector<fs::path>& authorized_media,
    bool refresh_camera_metadata) {
  try {
    if (authorized_media.size() > 10000)
      return absl::InvalidArgumentError("Too many authorized experiment inputs");
    std::set<fs::path> allowed;
    for (const auto& path : authorized_media) {
      if (!path.is_absolute() || !fs::is_regular_file(path))
        return absl::InvalidArgumentError("Authorized experiment inputs must be absolute regular media files");
      allowed.insert(fs::canonical(path));
    }
    for (fs::recursive_directory_iterator entry(source_game_directory), end; entry != end; ++entry) {
      if (!entry->is_symlink())
        continue;
      const auto target = fs::canonical(entry->path());
      if (!fs::is_regular_file(target) || !allowed.count(target))
        return absl::PermissionDeniedError("Staged experiment alias is not an authorized media input");
    }
    return create_workspace(source_game_directory, experiment_root, settings, sequence, true, refresh_camera_metadata);
  } catch (const fs::filesystem_error& error) {
    return absl::InvalidArgumentError("Cannot validate staged experiment inputs: " + std::string(error.what()));
  }
}

static absl::Status validate_clone_source(const StitchingExperimentWorkspace& source, const YAML::Node& config) {
  std::error_code error;
  if (source.game_id.empty() || source.game_id != source.game_directory.filename() ||
      fs::absolute(source.root / source.game_id).lexically_normal() !=
          fs::absolute(source.game_directory).lexically_normal() ||
      fs::symlink_status(source.game_directory, error).type() != fs::file_type::directory || error ||
      fs::symlink_status(source.game_directory / "_hockeymon/config.yaml", error).type() != fs::file_type::regular ||
      error)
    return absl::FailedPreconditionError("Experiment source workspace identity is invalid");
  if (source.invalidation_id.empty() ||
      config["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>("") != source.invalidation_id)
    return absl::AbortedError("Experiment source generation changed before copying");
  return absl::OkStatus();
}

absl::StatusOr<StitchingExperimentWorkspace> SnapshotStitchingExperimentWorkspace(
    const StitchingExperimentWorkspace& source,
    const fs::path& destination_root) {
  auto config_lock = hm::stitching::GameConfigTransactionLock::Acquire(source.game_directory);
  if (!config_lock.ok())
    return config_lock.status();
  try {
    YAML::Node config = YAML::LoadFile((source.game_directory / "_hockeymon/config.yaml").string());
    HM_RETURN_IF_ERROR(validate_clone_source(source, config));
    fs::create_directories(destination_root);
    std::vector<hm::stitching::PinnedDirectory> ancestors;
    HM_ASSIGN_OR_RETURN(ancestors, pin_workspace_ancestors(destination_root));
    const auto& parent = ancestors.back();
    const auto destination = parent.path() / source.game_id;
    if (!fs::create_directory(destination))
      return absl::AlreadyExistsError("Workflow successor workspace already exists");
    auto pinned = parent.OpenChild(source.game_id, "workflow successor");
    if (!pinned.ok())
      return pinned.status();
    if (!pinned->has_value())
      return absl::AbortedError("Workflow successor disappeared");
    struct Cleanup {
      const hm::stitching::PinnedDirectory& parent;
      const hm::stitching::PinnedDirectory& child;
      std::string name;
      bool retain{false};
      ~Cleanup() {
        if (!retain)
          (void)hm::stitching::remove_pinned_directory(parent, name, child);
      }
    } cleanup{parent, **pinned, source.game_id};
    HM_RETURN_IF_ERROR(hm::game_storage::EnsureStateDirectory(destination));
    std::set<fs::path> linked;
    HM_RETURN_IF_ERROR(link_configured_videos(config, source.game_directory, destination, &linked, true, true));
    // Fresh Auto candidates have no saved Left/Right playlist until orientation
    // runs. Preserve their admitted camera aliases through every task snapshot.
    if (linked.empty())
      HM_RETURN_IF_ERROR(link_auto_videos(source.game_directory, destination, &linked, true));
    if (linked.size() < 2)
      return absl::FailedPreconditionError("Workflow snapshot requires at least two camera videos");
    std::set<fs::path> linked_inputs = linked;
    HM_RETURN_IF_ERROR(link_calibration_assets(source.game_directory, destination, linked, true, &linked_inputs));
    const auto state = source.game_directory / "_hockeymon";
    size_t entries = 0;
    uint64_t bytes = 0;
    for (fs::recursive_directory_iterator it(state), end; it != end; ++it) {
      if (++entries > 20000)
        return absl::ResourceExhaustedError("Workflow snapshot has too many entries");
      const auto relative = it->path().lexically_relative(state);
      const auto name = it->path().filename().string();
      if (name == "stitching-experiments" || name == "workflows") {
        it.disable_recursion_pending();
        continue;
      }
      // Never copy another process's locks, ownership or incomplete publication.
      if (name.empty() || name.front() == '.' || name == "game-operation.yaml") {
        if (it->is_directory())
          it.disable_recursion_pending();
        continue;
      }
      const auto type = it->symlink_status().type();
      const auto target = destination / "_hockeymon" / relative;
      if (linked_inputs.count(fs::path("_hockeymon") / relative)) {
        // Private media aliases and their sidecars were already validated and
        // linked directly to the recording. Do not copy over those links or
        // reject them with unrelated private symlinks below.
        if (fs::symlink_status(target).type() != fs::file_type::symlink ||
            fs::canonical(it->path()) != fs::read_symlink(target))
          return absl::AbortedError("Workflow input changed after its alias was linked");
        continue;
      }
      if (type == fs::file_type::directory) {
        fs::create_directory(target);
      } else if (type == fs::file_type::regular) {
        const uint64_t size = it->file_size();
        if (size > 16ULL * 1024 * 1024 * 1024 - bytes)
          return absl::ResourceExhaustedError("Workflow snapshot exceeds its aggregate size bound");
        bytes += size;
        // Inventory is regenerated from the new private tree and media aliases.
        if (name == "manifest.json")
          continue;
        HM_RETURN_IF_ERROR(hm::stitching::snapshot_regular_file_for_rollback(it->path(), target, false, size));
      } else {
        return absl::FailedPreconditionError("Workflow snapshot contains a symlink or special private file");
      }
    }
    // Freeze pre-switch workspaces in the successor without changing the sealed source.
    hm::stitching::ControlPointSelection saved_mode;
    HM_ASSIGN_OR_RETURN(saved_mode, hm::stitching::read_saved_control_point_selection(config));
    const std::string selection = hm::stitching::ControlPointSelectionName(saved_mode);
    if (source.settings.control_point_selection && *source.settings.control_point_selection != selection)
      return absl::AbortedError("Snapshot match selection differs from its saved workspace");
    if (!config["stitching"]["control_point_selection"] || config["hstream_ui"]["generated_control_point_selection"]) {
      config["stitching"]["control_point_selection"] = selection;
      config["hstream_ui"].remove("generated_control_point_selection");
      HM_RETURN_IF_ERROR(hm::stitching::publish_game_config(destination, YAML::Dump(config) + "\n"));
    }
    HM_RETURN_IF_ERROR(hm::game_storage::RefreshManifest(destination, "workflow-snapshot"));
    HM_RETURN_IF_ERROR(sync_workspace_directory_tree(**pinned));
    for (auto ancestor = ancestors.rbegin(); ancestor != ancestors.rend(); ++ancestor)
      HM_RETURN_IF_ERROR(sync_workspace_directory(*ancestor));
    cleanup.retain = true;
    auto result = source;
    result.settings.control_point_selection = selection;
    result.root = destination_root;
    result.game_directory = destination_root / source.game_id;
    return result;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError("Cannot snapshot experiment workspace: " + std::string(error.what()));
  }
}

absl::StatusOr<StitchingExperimentWorkspace> CreateStitchingExperimentEditableCopy(
    const StitchingExperimentWorkspace& source,
    const fs::path& experiment_root,
    int sequence) {
  auto lock = hm::stitching::GameConfigTransactionLock::Acquire(source.game_directory);
  if (!lock.ok())
    return lock.status();
  try {
    const YAML::Node config = YAML::LoadFile((source.game_directory / "_hockeymon/config.yaml").string());
    HM_RETURN_IF_ERROR(validate_clone_source(source, config));
    auto settings = source.settings;
    settings.manual_control_points.reset();
    return create_workspace(source.game_directory, experiment_root, settings, sequence, true);
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Unable to copy experiment: " + std::string(error.what()));
  }
}

absl::StatusOr<StitchingExperimentWorkspace> CreateEditedStitchingExperimentWorkspace(
    const StitchingExperimentWorkspace& source,
    const fs::path& experiment_root,
    const std::string& expected_match_snapshot,
    const hm::stitching::CalibrationMatchSet& edited,
    int sequence) {
  auto lock = hm::stitching::GameConfigTransactionLock::Acquire(source.game_directory);
  if (!lock.ok())
    return lock.status();
  try {
    const YAML::Node config = YAML::LoadFile((source.game_directory / "_hockeymon/config.yaml").string());
    HM_RETURN_IF_ERROR(validate_clone_source(source, config));
    const YAML::Node calibration = config["hstream_ui"]["stitching_calibration"];
    if (source.invalidation_id.empty() || expected_match_snapshot.empty() ||
        calibration["invalidation_id"].as<std::string>("") != source.invalidation_id ||
        calibration["match_snapshot"].as<std::string>("") != expected_match_snapshot)
      return absl::AbortedError("Calibration matches changed while the editor was open; reopen the saved matches");
    hm::stitching::CalibrationMatchSet original;
    HM_ASSIGN_OR_RETURN(
        original, hm::stitching::LoadCalibrationMatches(source.game_directory, expected_match_snapshot));
    HM_RETURN_IF_ERROR(
        hm::stitching::ValidateCalibrationMatchInputs(
            original, config, source.game_directory, source.settings.frame_count));
    if (edited.input_fingerprint != original.input_fingerprint || edited.frames.size() != original.frames.size() ||
        edited.selection_fingerprint != original.selection_fingerprint ||
        edited.source_context != original.source_context || edited.matcher != original.matcher)
      return absl::AbortedError("Edited matches no longer identify the inspected camera frames");
    auto replacement = original;
    replacement.fingerprint.clear();
    replacement.manual = true;
    replacement.automatic_fingerprint = original.manual ? original.automatic_fingerprint : original.fingerprint;
    for (size_t pair = 0; pair < original.frames.size(); ++pair) {
      const auto& before = original.frames[pair];
      const auto& after = edited.frames[pair];
      if (after.images != before.images || after.sizes != before.sizes || after.source_paths != before.source_paths ||
          after.source_seconds != before.source_seconds)
        return absl::AbortedError("Edited matches changed the inspected frame inputs");
      // Only endpoints/scores are editable. Lens and all input provenance are
      // copied from the immutable source rather than accepted from the editor.
      replacement.frames[pair].matches = after.matches;
    }
    std::string fingerprint;
    HM_ASSIGN_OR_RETURN(fingerprint, hm::stitching::PublishCalibrationMatches(source.game_directory, replacement));
    StitchingExperimentSettings settings = source.settings;
    settings.manual_control_points = fingerprint;
    return create_workspace(source.game_directory, experiment_root, settings, sequence, true);
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Unable to save edited calibration matches: " + std::string(error.what()));
  }
}

absl::Status PromoteStitchingExperiment(
    const StitchingExperimentWorkspace& experiment,
    const fs::path& game_directory,
    const std::optional<StitchingExperimentBlend>& blend,
    bool record_game_inputs) {
  // Give a reader of the main game one admission poll to finish. Only
  // destination lock acquisition can retry, never the publication itself.
  const auto baseline = hm::baseline_config::load();
  if (!baseline.ok())
    return baseline.status();
  const auto workflow = baseline->values["workflow"];
  const int poll_ms = workflow && workflow.IsMap() ? workflow["poll_interval_ms"].as<int>(0) : 0;
  if (poll_ms <= 0)
    return absl::InvalidArgumentError("Expected a positive workflow.poll_interval_ms in the baseline");
  hm::game_operation::Asking retry{std::chrono::milliseconds(poll_ms), {}};
  return hm::stitching::HuginProject::PromoteArtifactsAndConfig(
      experiment.game_directory,
      game_directory,
      [&]() -> absl::StatusOr<std::string> {
        try {
          const YAML::Node source = YAML::LoadFile((experiment.game_directory / "_hockeymon/config.yaml").string());
          const YAML::Node calibration = source["hstream_ui"]["stitching_calibration"];
          const YAML::Node request = calibration["reframe"];
          if (calibration["status"].as<std::string>("") != "complete" || (request && !request.IsNull()))
            return absl::FailedPreconditionError("Only a completed experiment without a pending view edit can be used");
        } catch (const YAML::Exception& error) {
          return absl::InvalidArgumentError("Invalid experiment calibration state: " + std::string(error.what()));
        }
        std::string selected;
        HM_ASSIGN_OR_RETURN(
            selected,
            BuildStitchingExperimentSelectionConfig(
                experiment.game_directory / "_hockeymon/config.yaml",
                game_directory / "_hockeymon/config.yaml",
                blend,
                record_game_inputs));
        try {
          const YAML::Node selected_config = YAML::Load(selected);
          HM_RETURN_IF_ERROR(copy_match_bundles(experiment.game_directory, game_directory, selected_config));
          HM_RETURN_IF_ERROR(
              copy_frame_inspection_for_promotion(experiment.game_directory, game_directory, selected_config));
        } catch (const YAML::Exception& error) {
          return absl::InvalidArgumentError("Invalid promoted frame inspection: " + std::string(error.what()));
        }
        return selected;
      },
      &retry);
}

absl::StatusOr<std::string> BuildStitchingExperimentSelectionConfig(
    const fs::path& experiment_config,
    const fs::path& game_config,
    const std::optional<StitchingExperimentBlend>& blend,
    bool record_game_inputs) {
  try {
    YAML::Node selected = YAML::LoadFile(experiment_config.string());
    YAML::Node current = YAML::LoadFile(game_config.string());
    const fs::path game = game_config.parent_path().parent_path();
    YAML::Node selected_stitching = selected["stitching"];
    YAML::Node current_stitching = current["stitching"];
    // The candidate has to belong to the game as it is now. Its settings: the calibration inputs
    // the game's operator last saved have to be the ones the candidate was made from, whatever has
    // completed since, because selection writes the candidate's own frame policy over them. A game
    // that keeps no record of them is compared by the inputs its settings hold, while a calibration
    // is still owed for them. Its recordings: checked below, where the game's are newer than its
    // calibration or the candidate turned one.
    const YAML::Node frozen_inputs = hm::stitching::RecordedStitchingCalibrationInputs(selected);
    const YAML::Node recorded_inputs = hm::stitching::RecordedStitchingCalibrationInputs(current);
    // For a game that keeps no record: the inputs its settings hold now, before the selection writes
    // the candidate's frame policy over them. What a candidate made from it at this moment carries.
    YAML::Node unrecorded_inputs(YAML::NodeType::Undefined);
    if (!recorded_inputs.IsDefined()) {
      YAML::Node unrecorded = YAML::Clone(current);
      hm::stitching::restore_generated_stitching_backend_choices(unrecorded);
      unrecorded_inputs.reset(hm::stitching::SavedStitchingCalibrationInputs(unrecorded));
    }
    if (frozen_inputs.IsDefined()) {
      // The game's record; for a game that keeps none, the inputs its settings hold while a
      // calibration is owed for them, and nothing once it is complete.
      const bool owed = current["hstream_ui"]["stitching_calibration"]["status"].as<std::string>("") != "complete";
      const YAML::Node& game_inputs = recorded_inputs.IsDefined() || !owed ? recorded_inputs : unrecorded_inputs;
      if (game_inputs.IsDefined() && !hm::stitching::SameStitchingCalibrationInputs(game_inputs, frozen_inputs))
        return absl::FailedPreconditionError(kStitchingExperimentBelongsElsewhere);
    }
    // The same sentence where the recordings are the ones that differ, with what differs after it.
    const auto same_recordings = [](const absl::Status& status) {
      return absl::IsAborted(status)
          ? absl::AbortedError(std::string(kStitchingExperimentBelongsElsewhere) + ": " + std::string(status.message()))
          : status;
    };
    hm::stitching::CameraFrameFlips previous_flips, selected_flips;
    HM_ASSIGN_OR_RETURN(previous_flips, hm::stitching::ReadCameraFrameFlips(current_stitching["input_cameras"]));
    HM_ASSIGN_OR_RETURN(selected_flips, hm::stitching::ReadCameraFrameFlips(selected_stitching["input_cameras"]));
    const bool reoriented = previous_flips != selected_flips;
    if (reoriented || input_stage_is_stale(current)) {
      auto candidate_directory = fs::absolute(experiment_config).parent_path();
      if (candidate_directory.filename() == "_hockeymon")
        candidate_directory = candidate_directory.parent_path();
      // Named root cameras can be saved as absolute paths inside the candidate.
      // Keep external paths absolute so the playlist check below rejects them.
      for (const char* role : {"left", "right"}) {
        auto paths = selected["game"]["videos"][role];
        if (!paths.IsSequence())
          continue;
        for (size_t i = 0; i < paths.size(); ++i) {
          const fs::path path = paths[i].as<std::string>();
          if (std::find(path.begin(), path.end(), "..") != path.end())
            return absl::InvalidArgumentError("Selected camera chapters cannot contain parent traversal");
          if (path.is_absolute())
            paths[i] = hm::stitching::stitch_input_camera_key(candidate_directory, path);
        }
      }
      HM_RETURN_IF_ERROR(same_recordings(reconcile_oriented_video_paths(current, selected, game)));
      for (const char* role : {"left", "right"})
        current["game"]["videos"][role] = YAML::Clone(selected["game"]["videos"][role]);
    } else {
      HM_RETURN_IF_ERROR(same_recordings(reconcile_selected_video_paths(current, selected, game)));
    }
    const YAML::Node request = selected["hstream_ui"]["stitching_calibration"]["reframe"];
    if (request && !request.IsNull())
      return absl::FailedPreconditionError("The selected experiment still has a pending view edit");
    const YAML::Node retained_plan = current_stitching["calibration_frame_selection"];
    const YAML::Node selected_plan = selected_stitching["calibration_frame_selection"];
    if (retained_plan && !retained_plan.IsNull() && (!selected_plan || selected_plan.IsNull())) {
      hm::stitching::PlayerFrameSelectionPlan plan;
      HM_ASSIGN_OR_RETURN(plan, hm::stitching::ParsePlayerFrameSelectionPlan(retained_plan));
      const size_t selected_count = selected_stitching["calibration_frame_count"].as<size_t>(
          selected["hstream_ui"]["stitching_calibration"]["frame_count"].as<size_t>(0));
      if (selected_count == 0 || selected_count == plan.selected.size())
        return absl::FailedPreconditionError(
            "This ordinary candidate would replace the saved player-rich frames at the same frame count. "
            "Choose a candidate using those frames, or explicitly forget the selection first.");
    }
    for (const char* key :
         {"calibration_frame_count",
          "calibration_frame_selection",
          "calibration_frame_inputs_fingerprint",
          "camera_config",
          "auto_input_lens_frozen",
          "camera_automation",
          "input_lens",
          "input_cameras",
          "input_start_times",
          "camera_fov",
          "control_point_execution_provider",
          "control_point_matcher",
          "control_point_resolution",
          "control_point_selection",
          "control_point_filtering",
          "manual_control_points",
          "mapping_backend",
          "max_output_width",
          "projection",
          "projection_framing",
          "projection_parameters",
          "run_autooptimizer",
          "stitch_frame_time"}) {
      copy_node(current_stitching, selected_stitching, key);
    }
    copy_node(current["game"]["stitching"], selected["game"]["stitching"], "frame_offsets");
    copy_node(current["game"]["stitching"], selected["game"]["stitching"], "input_start_times");
    current["hstream_ui"]["stitching_calibration"] = YAML::Clone(selected["hstream_ui"]["stitching_calibration"]);
    YAML::Node calibration = current["hstream_ui"]["stitching_calibration"];
    calibration["status"] = "complete";
    calibration["rink_mask_status"] = "pending";
    calibration["review_pending"] = true;
    calibration.remove("reframe");
    calibration.remove("stale_from");
    calibration.remove("artifacts_invalidated");
    copy_node(current["hstream_ui"], selected["hstream_ui"], "generated_stitching_backend_choices");
    hm::stitching::ControlPointSelection selected_mode;
    HM_ASSIGN_OR_RETURN(selected_mode, hm::stitching::read_saved_control_point_selection(selected));
    current["stitching"]["control_point_selection"] = hm::stitching::ControlPointSelectionName(selected_mode);
    current["hstream_ui"].remove("generated_control_point_selection");
    copy_node(current["hstream_ui"], selected["hstream_ui"], "generated_control_point_resolution");
    copy_node(current["hstream_ui"], selected["hstream_ui"], "generated_control_point_filtering");
    // Experiment previews do not offer crop selection. Leave the promoted
    // alignment unreviewed so Play can ask for framing before Program starts.
    current["hstream_ui"].remove("projection_crop_geometry");
    const fs::path project_path = experiment_config.parent_path() / "autooptimiser_out.pto";
    std::error_code project_error;
    const bool has_project = fs::is_regular_file(project_path, project_error);
    if (project_error && project_error != std::errc::no_such_file_or_directory)
      return absl::InternalError(
          "Unable to inspect the selected candidate's crop geometry: " + project_error.message());
    if (has_project) {
      std::string pto;
      HM_ASSIGN_OR_RETURN(pto, hm::stitching::HuginProject::ReadProject(project_path));
      hm::stitching::StitchProjectionFraming framing;
      HM_ASSIGN_OR_RETURN(framing, hm::stitching::read_stitch_projection_framing(selected));
      const std::string geometry = hm::stitching::projection_crop_geometry(pto, framing);
      if (geometry.empty())
        return absl::FailedPreconditionError("Selected candidate has no valid crop geometry");
    }
    remove_downstream_generation(current);
    // A game that keeps no record takes one here: its own inputs as its settings held them before
    // this selection, which for a candidate made under those settings is the candidate's record.
    // Its settings hold the candidate's frame policy from here on, and compared by those the next
    // candidate made under the same settings, or this one again, would be refused as soon as a
    // review or Clean Stitching left the calibration owed; a candidate made afterwards would carry
    // that policy as the game's inputs. The game's own, and not the candidate's: a candidate made by
    // an earlier build carries none, and one made before the settings were changed outside this
    // application carries older ones. A record the game already keeps is its operator's, and is not
    // replaced.
    if (record_game_inputs && unrecorded_inputs.IsDefined())
      current["hstream_ui"]["saved_calibration_inputs"] = unrecorded_inputs;
    // Blend is an explicit render choice, independent of the candidate's calibration settings.
    if (blend.has_value()) {
      HM_RETURN_IF_ERROR(hm::stitching::WriteBlendSettings(current, blend->mode, blend->feather_fraction));
    }
    return YAML::Dump(current) + "\n";
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError(
        "Unable to promote stitching experiment config: " + std::string(exception.what()));
  }
}

absl::Status CompleteStitchingExperimentWorkspace(
    const StitchingExperimentWorkspace& experiment,
    bool require_ice_mask) {
  std::optional<std::string> mask_generation;
  if (require_ice_mask) {
    HM_ASSIGN_OR_RETURN(
        mask_generation, hm::stitching::current_stitched_output_generation_id(experiment.game_directory));
    auto mask = hm::stitching::load_field_mask(experiment.game_directory, *mask_generation, experiment.invalidation_id);
    if (!mask.ok())
      return mask.status();
  }
  auto lock = hm::stitching::HuginProject::RecoverAndLock(experiment.game_directory);
  if (!lock.ok())
    return lock.status();
  HM_RETURN_IF_ERROR(hm::stitching::validate_stitch_generation_artifact_bounds_locked(experiment.game_directory));
  auto generation = hm::stitching::stitch_artifact_generation_id_locked(experiment.game_directory);
  if (!generation.ok())
    return generation.status();
  auto config_lock = hm::stitching::GameConfigTransactionLock::Acquire(experiment.game_directory);
  if (!config_lock.ok())
    return config_lock.status();
  try {
    YAML::Node config = YAML::LoadFile((experiment.game_directory / "_hockeymon/config.yaml").string());
    HM_RETURN_IF_ERROR(hm::stitching::validate_stitching_generation_owner(config, experiment.invalidation_id));
    if (mask_generation) {
      HM_RETURN_IF_ERROR(hm::stitching::validate_stitched_output_generation_hugin(*mask_generation, *generation));
      if (config["rink"]["stitched_output_generation"].as<std::string>("") != *mask_generation)
        return absl::AbortedError("The experiment rink mask changed before bootstrap completion");
    }
    // Calibration-only runners leave UI completion persistence to their owner.
    // Leaving this pending makes the next preview clean and regenerate its maps.
    YAML::Node calibration = config["hstream_ui"]["stitching_calibration"];
    const auto mask_status = calibration["rink_mask_status"].as<std::string>("");
    if (calibration["status"].as<std::string>("") == "complete" &&
        (mask_status == "complete" || (!require_ice_mask && mask_status == "omitted")) && !calibration["stale_from"] &&
        !calibration["artifacts_invalidated"])
      return absl::OkStatus(); // Replayed adoption must not rewrite sealed result bytes or discard a completed mask.
    calibration["status"] = "complete";
    calibration["rink_mask_status"] = require_ice_mask ? "complete" : "omitted";
    calibration.remove("stale_from");
    calibration.remove("artifacts_invalidated");
    return hm::stitching::publish_game_config(experiment.game_directory, YAML::Dump(config) + "\n");
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError("Unable to complete stitching experiment: " + std::string(exception.what()));
  }
}

absl::StatusOr<StitchingExperimentPlayerSelection> PreparePlayerSelectedStitchingExperiment(
    const StitchingExperimentWorkspace& baseline,
    const StitchingExperimentWorkspace& candidate,
    const fs::path& report_path,
    int search_duration_seconds) {
  if (search_duration_seconds < 1 || search_duration_seconds > 300)
    return absl::InvalidArgumentError("Player search duration must be between 1 and 300 seconds");
  hm::stitching::PlayerFrameSelectionReport report;
  HM_ASSIGN_OR_RETURN(report, hm::stitching::LoadPlayerFrameSelectionReport(report_path));
  if (!report.plan)
    return StitchingExperimentPlayerSelection{false, report.unavailable_reason};
  const auto& plan = *report.plan;
  if (plan.settings.frame_count != static_cast<size_t>(candidate.settings.frame_count) ||
      plan.settings.duration_ns != static_cast<uint64_t>(search_duration_seconds) * hm::stitching::kPlayerFrameSecond ||
      plan.settings.interval_ns != hm::stitching::kPlayerFrameSecond / 2 ||
      baseline.settings.frame_count != candidate.settings.frame_count) {
    return absl::InvalidArgumentError("Player scan and candidate calibration settings differ");
  }
  HM_RETURN_IF_ERROR(hm::stitching::ValidatePlayerFrameSources(plan));
  const auto anchor_value = plan.context.find("decode_anchor_ns");
  if (anchor_value == plan.context.end() || anchor_value->second.empty() ||
      !std::all_of(anchor_value->second.begin(), anchor_value->second.end(), [](unsigned char value) {
        return std::isdigit(value);
      })) {
    return absl::InvalidArgumentError("Player scan does not identify its decode anchor");
  }
  uint64_t anchor_ns = 0;
  try {
    anchor_ns = std::stoull(anchor_value->second);
  } catch (const std::exception&) {
    return absl::InvalidArgumentError("Player scan decode anchor is out of range");
  }
  try {
    const auto reference = hm::stitch_frame_time_to_nanoseconds(candidate.settings.stitch_frame_time);
    if (const auto clock = plan.context.find("scan_clock"); clock != plan.context.end()) {
      if (clock->second != "wrapped-elapsed-v1" || !candidate.settings.player_scan_playback_start)
        return absl::InvalidArgumentError("Wrapped scan is missing its frozen Playback start");
      const auto config = YAML::LoadFile((baseline.game_directory / "_hockeymon/config.yaml").string());
      hm::stitching::CalibrationRecordingTimeline timeline;
      HM_ASSIGN_OR_RETURN(timeline, hm::stitching::ReadCalibrationRecordingTimeline(baseline.game_directory, config));
      const auto playback = hm::stitch_frame_time_to_nanoseconds(*candidate.settings.player_scan_playback_start);
      hm::stitching::PlayerFrameScanWindow window;
      HM_ASSIGN_OR_RETURN(
          window,
          hm::stitching::PlanPlayerFrameScanWindow(
              reference, timeline.duration_ns, timeline.frame_interval_ns, playback, plan.settings.duration_ns));
      if (anchor_ns != window.anchor_ns || plan.context.at("scan_reference_ns") != std::to_string(reference) ||
          plan.context.at("scan_recording_duration_ns") != std::to_string(timeline.duration_ns) ||
          plan.context.at("scan_playback_start_ns") != std::to_string(playback))
        return absl::AbortedError("Player scan used a different reference, recording or Playback start");
    } else if (reference < 0 || anchor_ns != static_cast<uint64_t>(reference)) {
      return absl::AbortedError("Player scan used a different anchor from its candidate");
    }
  } catch (const std::exception&) {
    return absl::InvalidArgumentError("The candidate has an invalid calibration anchor");
  }

  // Validate the existing mask through its publication locks before taking the
  // artifact/config locks below; the field-mask reader acquires those itself.
  auto mask = hm::stitching::load_field_mask(
      baseline.game_directory, plan.context.at("output_generation"), baseline.invalidation_id);
  if (!mask.ok())
    return mask.status();
  std::string mask_fingerprint;
  HM_ASSIGN_OR_RETURN(mask_fingerprint, hm::stitching::PlayerFrameMaskFingerprint(*mask));
  if (mask_fingerprint != plan.context.at("rink_mask_sha256"))
    return absl::AbortedError("The baseline rink mask changed after player scanning");

  auto artifact_lock = hm::stitching::HuginProject::RecoverAndLock(baseline.game_directory);
  if (!artifact_lock.ok())
    return artifact_lock.status();
  std::string baseline_generation;
  HM_ASSIGN_OR_RETURN(
      baseline_generation, hm::stitching::HuginProject::GenerationId(baseline.game_directory, **artifact_lock));
  if (baseline_generation != plan.context.at("baseline_generation"))
    return absl::AbortedError("The baseline geometry changed after player scanning");
  auto baseline_config_lock = hm::stitching::GameConfigTransactionLock::Acquire(baseline.game_directory);
  if (!baseline_config_lock.ok())
    return baseline_config_lock.status();
  auto candidate_config_lock = hm::stitching::GameConfigTransactionLock::Acquire(candidate.game_directory);
  if (!candidate_config_lock.ok())
    return candidate_config_lock.status();
  try {
    const YAML::Node source_config = YAML::LoadFile((baseline.game_directory / "_hockeymon/config.yaml").string());
    YAML::Node config = YAML::LoadFile((candidate.game_directory / "_hockeymon/config.yaml").string());
    HM_RETURN_IF_ERROR(hm::stitching::validate_stitching_generation_owner(source_config, baseline.invalidation_id));
    HM_RETURN_IF_ERROR(hm::stitching::validate_pending_stitching_invalidation(config, candidate.invalidation_id));
    if (source_config["hstream_ui"]["stitching_calibration"]["status"].as<std::string>("") != "complete" ||
        source_config["rink"]["stitched_output_generation"].as<std::string>("") !=
            plan.context.at("output_generation")) {
      return absl::AbortedError("The baseline is no longer complete for the player scan geometry");
    }
    std::string expected_context;
    HM_ASSIGN_OR_RETURN(expected_context, hm::stitching::player_frame_source_context(source_config, anchor_ns));
    HM_RETURN_IF_ERROR(hm::stitching::ValidatePlayerFrameSourceContext(plan, expected_context));

    // The baseline runner has already resolved inherited camera settings. The
    // pending candidate has not run yet, so freeze that same effective selection
    // before validating its context instead of falling back to bundled defaults.
    // Reference-time reconciliation may remove a redundant inherited timestamp;
    // retain the same persisted form (including absence). The actual decode
    // anchor was independently checked against the candidate settings above.
    YAML::Node selected_source = YAML::Clone(source_config);
    selected_source["stitching"]["calibration_frame_selection"] = hm::stitching::PlayerFrameSelectionPlanYaml(plan);
    // The fresh scan has selected new frames; the baseline's retained images
    // still belong to its previous selection. Materialization must publish the
    // new bundle before this candidate can claim those images are available.
    selected_source["stitching"].remove("calibration_frame_inputs_fingerprint");
    HM_RETURN_IF_ERROR(copy_selected_frame_inputs(
        config,
        selected_source,
        baseline.game_directory,
        candidate.game_directory,
        /*freeze_camera=*/!candidate.settings.camera.has_value()));
    HM_ASSIGN_OR_RETURN(expected_context, hm::stitching::player_frame_source_context(config, anchor_ns));
    HM_RETURN_IF_ERROR(hm::stitching::ValidatePlayerFrameSourceContext(plan, expected_context));
    config["stitching"]["calibration_frame_selection"] = hm::stitching::PlayerFrameSelectionPlanYaml(plan);
    HM_RETURN_IF_ERROR(hm::stitching::publish_game_config(candidate.game_directory, YAML::Dump(config) + "\n"));
    return StitchingExperimentPlayerSelection{
        true,
        "Selected " + std::to_string(plan.selected.size()) + " synchronized pairs from " +
            std::to_string(report.observation_count) +
            " samples; far/middle/near observations: " + std::to_string(report.observed_size_band_counts[0]) + "/" +
            std::to_string(report.observed_size_band_counts[1]) + "/" +
            std::to_string(report.observed_size_band_counts[2])};
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError("Unable to freeze player frame selection: " + std::string(exception.what()));
  }
}

absl::Status ReuseStitchingExperimentPlayerSelection(
    const StitchingExperimentWorkspace& source,
    const StitchingExperimentWorkspace& candidate) {
  if (source.game_directory == candidate.game_directory)
    return absl::InvalidArgumentError("Frame selection reuse requires a separate candidate");
  auto source_lock = hm::stitching::GameConfigTransactionLock::Acquire(source.game_directory);
  if (!source_lock.ok())
    return source_lock.status();
  auto candidate_lock = hm::stitching::GameConfigTransactionLock::Acquire(candidate.game_directory);
  if (!candidate_lock.ok())
    return candidate_lock.status();
  try {
    const YAML::Node source_config = YAML::LoadFile((source.game_directory / "_hockeymon/config.yaml").string());
    YAML::Node config = YAML::LoadFile((candidate.game_directory / "_hockeymon/config.yaml").string());
    if (source.invalidation_id.empty() ||
        source_config["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>("") !=
            source.invalidation_id)
      return absl::AbortedError("The frame selection owner was superseded");
    HM_RETURN_IF_ERROR(hm::stitching::validate_pending_stitching_invalidation(config, candidate.invalidation_id));
    std::string fingerprint;
    HM_ASSIGN_OR_RETURN(fingerprint, reusable_selection_fingerprint(source_config, candidate.settings));
    if (fingerprint.empty())
      return absl::FailedPreconditionError("The frame selection owner has no compatible saved frames");
    HM_RETURN_IF_ERROR(hm::stitching::validate_player_frame_selection_sources(source_config));
    HM_RETURN_IF_ERROR(copy_selected_frame_inputs(
        config, source_config, source.game_directory, candidate.game_directory, /*freeze_camera=*/false));
    HM_RETURN_IF_ERROR(copy_selected_input_bundle(source.game_directory, candidate.game_directory, config));
    return hm::stitching::publish_game_config(candidate.game_directory, YAML::Dump(config) + "\n");
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Unable to reuse saved player frames: " + std::string(error.what()));
  }
}

absl::StatusOr<StitchingExperimentFrameInspection> InspectStitchingExperimentFrames(
    const StitchingExperimentWorkspace& experiment) {
  auto lock = hm::stitching::GameConfigTransactionLock::Acquire(experiment.game_directory);
  if (!lock.ok())
    return lock.status();
  try {
    const YAML::Node config = YAML::LoadFile((experiment.game_directory / "_hockeymon/config.yaml").string());
    // A failed or cancelled solve still has useful frozen choices to inspect.
    // Unlike publication, this read-only path only needs the workspace identity.
    if (experiment.invalidation_id.empty() ||
        config["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>("") !=
            experiment.invalidation_id)
      return absl::AbortedError("Selected frame workspace was superseded");
    const YAML::Node selection = config["stitching"]["calibration_frame_selection"];
    if (!std::regex_match(experiment.invalidation_id, std::regex("[A-Za-z0-9][A-Za-z0-9_.-]{0,159}")))
      return absl::InvalidArgumentError("Invalid calibration inspection owner");
    const fs::path match_images =
        experiment.game_directory / "_hockeymon/calibration-frame-inspection" / experiment.invalidation_id;
    const auto set_match_images = [&](StitchingExperimentSelectedFrame& frame, size_t index) {
      frame.match_images = {
          match_images / ("points_" + std::to_string(index) + ".jpg"),
          match_images / ("matches_" + std::to_string(index) + ".jpg")};
    };
    if (!selection || selection.IsNull()) {
      const fs::path images =
          experiment.game_directory / "_hockeymon/calibration-frame-inspection" / experiment.invalidation_id;
      std::ifstream file(images / "frames.yaml");
      if (!file)
        return absl::NotFoundError("No captured calibration frames are available for this candidate");
      std::string contents(64 * 1024 + 1, '\0');
      file.read(contents.data(), contents.size());
      contents.resize(file.gcount());
      if (file.bad() || contents.size() > 64 * 1024)
        return absl::InvalidArgumentError("Calibration frame inspection exceeds its read limit");
      const YAML::Node manifest = YAML::Load(contents);
      if (!manifest.IsMap() || manifest["version"].as<int>(0) != 1 ||
          manifest["invalidation_id"].as<std::string>("") != experiment.invalidation_id)
        return absl::InvalidArgumentError("Calibration frame inspection has an invalid owner or version");
      StitchingExperimentFrameInspection result;
      result.expected_pair_count = manifest["expected_pair_count"].as<size_t>(0);
      const YAML::Node pairs = manifest["pairs"];
      if (!result.expected_pair_count || result.expected_pair_count > 16 ||
          result.expected_pair_count != static_cast<size_t>(experiment.settings.frame_count) || !pairs.IsSequence() ||
          pairs.size() > result.expected_pair_count || pairs.size() == 0)
        return absl::InvalidArgumentError("Calibration frame inspection has an invalid pair count");
      const bool complete = config["hstream_ui"]["stitching_calibration"]["status"].as<std::string>("") == "complete";
      if (complete && pairs.size() != result.expected_pair_count)
        return absl::FailedPreconditionError("Completed calibration is missing captured frame inspection pairs");
      for (size_t index = 0; index < pairs.size(); ++index) {
        const YAML::Node pair = pairs[index];
        if (pair["index"].as<size_t>(16) != index)
          return absl::InvalidArgumentError("Calibration frame inspection pair indices are invalid");
        StitchingExperimentSelectedFrame frame;
        set_match_images(frame, index);
        for (size_t camera = 0; camera < 2; ++camera) {
          const char* role = camera == 0 ? "left" : "right";
          frame.camera_paths[camera] = pair[role]["path"].as<std::string>();
          frame.source_seconds[camera] = pair[role]["source_seconds"].as<double>();
          if (!std::isfinite(frame.source_seconds[camera]) || frame.source_seconds[camera] < 0)
            return absl::InvalidArgumentError("Calibration frame inspection has an invalid source time");
          frame.thumbnails[camera] = images / (std::string(role) + "_" + std::to_string(index) + ".jpg");
        }
        result.frames.push_back(std::move(frame));
      }
      result.source_validation = "Captured " + std::to_string(result.frames.size()) + " of " +
          std::to_string(result.expected_pair_count) + " calibration pairs for this candidate.";
      if (result.frames.size() != result.expected_pair_count)
        result.source_validation += " Partial capture: the remaining pairs are unavailable.";
      return result;
    }
    hm::stitching::PlayerFrameSelectionPlan plan;
    HM_ASSIGN_OR_RETURN(
        plan, hm::stitching::ParsePlayerFrameSelectionPlan(config["stitching"]["calibration_frame_selection"]));
    StitchingExperimentFrameInspection result;
    result.player_selected = true;
    result.expected_pair_count = plan.selected.size();
    const auto anchor = plan.context.find("decode_anchor_ns");
    if (anchor == plan.context.end())
      return absl::InvalidArgumentError("Selected frames do not identify their decode anchor");
    result.anchor_ns = std::stoull(anchor->second);
    result.fingerprint = plan.fingerprint;
    std::optional<hm::stitching::PlayerFrameInputSet> bundle;
    HM_ASSIGN_OR_RETURN(
        bundle,
        hm::stitching::LoadPlayerFrameInputs(
            experiment.game_directory, plan, hm::stitching::PlayerFrameInputValidation::kInspection));
    const YAML::Node marker = config["stitching"]["calibration_frame_inputs_fingerprint"];
    if (marker && (!marker.IsScalar() || marker.as<std::string>() != plan.fingerprint || !bundle))
      return absl::FailedPreconditionError("The saved frame input bundle is missing or does not match its selection");
    const absl::Status sources = hm::stitching::ValidatePlayerFrameSources(plan);
    result.source_validation =
        sources.ok() ? "Source files still match the recorded selection." : "Source validation: " + sources.ToString();
    const fs::path images = experiment.game_directory / "_hockeymon/player-frame-inspection" / plan.fingerprint;
    for (size_t index = 0; index < plan.selected.size(); ++index) {
      const auto& selected = plan.selected[index];
      StitchingExperimentSelectedFrame frame;
      set_match_images(frame, index);
      frame.timeline_ns = selected.pair.timeline_pts_ns;
      frame.eligible_people = selected.eligible_people;
      frame.size_band_counts = selected.size_band_counts;
      frame.quality = selected.quality;
      frame.coverage = selected.coverage;
      for (size_t camera = 0; camera < 2; ++camera) {
        frame.camera_paths[camera] = selected.pair.cameras[camera].path;
        frame.source_pts_ns[camera] = selected.pair.cameras[camera].source_pts_ns;
        frame.decoded_sequences[camera] = selected.pair.cameras[camera].sequence;
        frame.thumbnails[camera] = bundle
            ? bundle->thumbnails[index][camera]
            : images / ((camera == 0 ? "left_" : "right_") + std::to_string(index) + ".jpg");
      }
      result.frames.push_back(std::move(frame));
    }
    return result;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError("Unable to inspect selected frames: " + std::string(error.what()));
  }
}
