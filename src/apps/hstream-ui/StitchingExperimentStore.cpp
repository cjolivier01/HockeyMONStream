#include "src/apps/hstream-ui/StitchingExperimentStore.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/common/GameStorage.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <limits>
#include <memory>
#include <new>
#include <regex>
#include <set>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>

#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/TransactionState.h"

namespace fs = std::filesystem;

namespace {

constexpr size_t kMaximumConfigBytes = 4 * 1024 * 1024;
constexpr size_t kMaximumFailureBytes = 4096;
constexpr size_t kMaximumOwnerBytes = 16 * 1024;

struct Reservation {
  int64_t anchor_ns{0};
  std::string key;
  std::string token;
};

struct Index {
  StitchingExperimentCatalog catalog;
  std::map<int, Reservation> reservations;
};

struct Descriptor {
  int value{-1};
  ~Descriptor() {
    if (value >= 0)
      ::close(value);
  }
};

struct StoreLock {
  // The game's private state directory, which holds the stable lock file.
  hm::stitching::PinnedDirectory state;
  hm::stitching::PinnedDirectory directory;
  Descriptor descriptor;
  bool discard_pending{false};
};

absl::Status io_error(const std::string& action) {
  return absl::InternalError(action + ": " + std::strerror(errno));
}

void require(bool condition, const std::string& message) {
  if (!condition)
    throw std::invalid_argument(message);
}

bool safe_component(const std::string& value) {
  return !value.empty() && value != "." && value != ".." && value.size() <= 255 &&
      value.find_first_of("/\\") == std::string::npos && value.find('\0') == std::string::npos;
}

std::string string_value(const YAML::Node& node, size_t maximum, bool allow_empty = false) {
  require(node.IsScalar(), "Experiment catalog value must be scalar");
  const auto value = node.as<std::string>();
  require(
      (allow_empty || !value.empty()) && value.size() <= maximum && value.find('\0') == std::string::npos,
      "Experiment catalog string exceeds its bounds");
  return value;
}

uint64_t uint_value(const YAML::Node& node) {
  const std::string value = string_value(node, 20);
  uint64_t result = 0;
  const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
  require(
      parsed.ec == std::errc() && parsed.ptr == value.data() + value.size(), "Experiment catalog integer is invalid");
  return result;
}

int count_value(const YAML::Node& node) {
  const uint64_t count = uint_value(node);
  require(count > 0 && count <= hm::stitching::kPlayerFrameMaximumPairs, "Experiment frame count is out of bounds");
  return static_cast<int>(count);
}

void keys(const YAML::Node& node, const std::set<std::string>& allowed) {
  require(node.IsMap(), "Experiment catalog entry must be a map");
  std::set<std::string> seen;
  for (const auto& item : node) {
    const auto key = string_value(item.first, 128);
    require(allowed.count(key) && seen.insert(key).second, "Unknown or duplicate experiment catalog field: " + key);
  }
}

std::string path_key(const StitchingExperimentStore& store, const fs::path& candidate) {
  require(candidate.is_absolute() && candidate == candidate.lexically_normal(), "Experiment path must be normalized");
  const auto relative = candidate.lexically_relative(store.directory);
  std::vector<std::string> components;
  for (const auto& component : relative)
    components.push_back(component.string());
  require(
      components.size() == 3 && components[0] == "sessions" && safe_component(components[1]) &&
          safe_component(components[2]),
      "Experiment record must be inside sessions/<session>/<candidate>");
  return relative.generic_string();
}

fs::path key_path(const StitchingExperimentStore& store, const std::string& key) {
  const fs::path path = store.directory / key;
  require(path_key(store, path) == key, "Experiment catalog contains an unsafe record path");
  return path;
}

int64_t anchor(const StitchingExperimentSettings& settings) {
  return hm::stitch_frame_time_to_nanoseconds(settings.stitch_frame_time);
}

// A time written as one, not as the seconds a YAML 1.1 writer leaves of it.
bool spelled(const std::string& time) {
  return time.find(':') != std::string::npos;
}

bool same_camera_snapshot(
    const hm::stitching::StitchCameraSelection& left,
    const hm::stitching::StitchCameraSelection& right) {
  // Geometry equality ignores unused shared defaults and automation policy.
  // A saved candidate retains those settings too, even with independent optics.
  return left.configuration == right.configuration && left.horizontal_fov == right.horizontal_fov &&
      left.vertical_fov == right.vertical_fov && left.input_lens == right.input_lens &&
      left.input_cameras == right.input_cameras && left.input_start_times == right.input_start_times &&
      left.same_automation(right, true);
}

bool same_settings(const StitchingExperimentSettings& left, const StitchingExperimentSettings& right) {
  return left.player_scan_playback_start == right.player_scan_playback_start &&
      left.control_points == right.control_points && left.frame_count == right.frame_count &&
      left.stitch_frame_time == right.stitch_frame_time && left.rink_rotation_degrees == right.rink_rotation_degrees &&
      left.control_point_selection.value_or("legacy") == right.control_point_selection.value_or("legacy") &&
      left.control_point_resolution == right.control_point_resolution &&
      left.control_point_filtering == right.control_point_filtering &&
      left.control_point_matcher == right.control_point_matcher &&
      left.manual_control_points == right.manual_control_points &&
      left.camera.has_value() == right.camera.has_value() &&
      (!left.camera || same_camera_snapshot(*left.camera, *right.camera));
}

YAML::Node settings_yaml(const StitchingExperimentSettings& settings) {
  require(
      settings.control_points > 0 && settings.frame_count > 0 &&
          settings.frame_count <= static_cast<int>(hm::stitching::kPlayerFrameMaximumPairs),
      "Experiment settings counts are invalid");
  (void)anchor(settings);
  // The catalog holds a time as it is spelled, [-]HH:MM:SS[.mmm]: its reader takes no longer text and its rows
  // are compared as text. The parser above also reads the number a YAML 1.1 writer left of a time
  // (common/RewrittenTime.h); such a number is refused here, so that nothing is written that cannot be read.
  require(spelled(settings.stitch_frame_time), "Experiment settings reference must be HH:MM:SS or HH:MM:SS.mmm");
  YAML::Node node;
  node["control_points"] = settings.control_points;
  node["frame_count"] = settings.frame_count;
  node["reference"] = settings.stitch_frame_time;
  if (settings.player_scan_playback_start) {
    require(
        hm::stitch_frame_time_to_nanoseconds(*settings.player_scan_playback_start) >= 0,
        "Player scan Playback start must be nonnegative");
    require(
        spelled(*settings.player_scan_playback_start), "Player scan Playback start must be HH:MM:SS or HH:MM:SS.mmm");
    node["player_scan_playback_start"] = *settings.player_scan_playback_start;
  }
  if (settings.camera) {
    YAML::Node saved;
    hm::stitching::write_stitch_camera_selection(saved, *settings.camera);
    require(hm::stitching::read_stitch_camera_selection(saved).ok(), "Invalid experiment camera settings");
    node["camera"] = saved["stitching"];
  }
  if (settings.manual_control_points) {
    const auto& fingerprint = *settings.manual_control_points;
    require(
        fingerprint.size() == 64 && fingerprint.find_first_not_of("0123456789abcdef") == std::string::npos,
        "Experiment manual control-point fingerprint is invalid");
    node["manual_control_points"] = fingerprint;
  }
  if (settings.control_point_matcher) {
    require(
        !settings.control_point_matcher->empty() &&
            hm::stitching::ParseControlPointMatcher(*settings.control_point_matcher).ok(),
        "Experiment control-point matcher is invalid");
    node["control_point_matcher"] = *settings.control_point_matcher;
  }
  if (settings.control_point_filtering) {
    YAML::Node saved;
    hm::stitching::write_control_point_filtering(saved, *settings.control_point_filtering);
    node["control_point_filtering"] = saved["stitching"]["control_point_filtering"];
  }
  if (settings.control_point_selection) {
    require(
        !settings.control_point_selection->empty() &&
            hm::stitching::ParseControlPointSelection(*settings.control_point_selection).ok(),
        "Experiment control-point selection is invalid");
    node["control_point_selection"] = *settings.control_point_selection;
  }
  if (settings.control_point_resolution) {
    require(
        !settings.control_point_resolution->empty() &&
            hm::stitching::ParseControlPointResolution(*settings.control_point_resolution).ok(),
        "Experiment control-point resolution is invalid");
    node["control_point_resolution"] = *settings.control_point_resolution;
  }
  if (settings.rink_rotation_degrees) {
    for (double value : *settings.rink_rotation_degrees) {
      require(std::isfinite(value) && std::abs(value) <= 180, "Experiment rotation is invalid");
      node["rotation"].push_back(value);
    }
  }
  return node;
}

StitchingExperimentSettings parse_settings(const YAML::Node& node) {
  keys(
      node,
      {"control_points",
       "frame_count",
       "reference",
       "player_scan_playback_start",
       "rotation",
       "control_point_selection",
       "control_point_resolution",
       "control_point_filtering",
       "manual_control_points",
       "control_point_matcher",
       "camera"});
  StitchingExperimentSettings settings;
  const uint64_t control_points = uint_value(node["control_points"]);
  require(control_points > 0 && control_points <= std::numeric_limits<int>::max(), "Invalid control-point budget");
  settings.control_points = static_cast<int>(control_points);
  settings.frame_count = count_value(node["frame_count"]);
  settings.stitch_frame_time = string_value(node["reference"], 13);
  if (node["player_scan_playback_start"])
    settings.player_scan_playback_start = string_value(node["player_scan_playback_start"], 13);
  if (node["camera"]) {
    YAML::Node saved;
    saved["stitching"] = YAML::Clone(node["camera"]);
    auto camera = hm::stitching::read_stitch_camera_selection(saved);
    require(camera.ok(), "Invalid stored experiment camera");
    settings.camera = *camera;
  }
  if (node["manual_control_points"])
    settings.manual_control_points = string_value(node["manual_control_points"], 64);
  if (node["control_point_matcher"])
    settings.control_point_matcher = string_value(node["control_point_matcher"], 64);
  if (node["control_point_filtering"]) {
    YAML::Node saved;
    saved["stitching"]["control_point_filtering"] = YAML::Clone(node["control_point_filtering"]);
    const auto filtering = hm::stitching::read_control_point_filtering(saved);
    require(filtering.ok(), "Invalid stored experiment geometric filtering");
    settings.control_point_filtering = *filtering;
  }
  if (node["control_point_selection"])
    settings.control_point_selection = string_value(node["control_point_selection"], 32);
  if (node["control_point_resolution"])
    settings.control_point_resolution = string_value(node["control_point_resolution"], 16);
  if (node["rotation"]) {
    require(node["rotation"].IsSequence() && node["rotation"].size() == 3, "Invalid experiment rotation tuple");
    std::array<double, 3> rotation;
    for (size_t index = 0; index < rotation.size(); ++index)
      rotation[index] = node["rotation"][index].as<double>();
    settings.rink_rotation_degrees = rotation;
  }
  (void)settings_yaml(settings);
  return settings;
}

void validate_workflow_result_path(const StitchingExperimentStore& store, const StoredStitchingExperiment& record) {
  require(record.workflow_id.empty() == record.workflow_directory.empty(), "Incomplete workflow ownership");
  if (record.workflow_id.empty()) {
    require(
        !record.workflow_active && !record.result_workspace && record.result_attempt_id.empty() &&
            !record.selection_workspace && record.selection_attempt_id.empty(),
        "Unowned workflow result");
    return;
  }
  require(
      safe_component(record.workflow_id) &&
          record.workflow_directory == store.game_directory / "_hockeymon/workflows" / record.workflow_id,
      "Invalid workflow directory");
  require(
      (record.process_session_id == 0 && record.process_token.empty()) ||
          (!record.workflow_active && record.state == "complete" && record.result_workspace &&
           !record.process_token.empty()),
      "Only an inactive completed workflow result may have a separate local preview");
  const auto validate_reference = [&](const std::optional<StitchingExperimentWorkspace>& saved,
                                      const std::string& attempt_id) {
    if (!saved) {
      require(attempt_id.empty(), "Missing adopted workflow result");
      return;
    }
    const auto& result = *saved;
    require(
        safe_component(attempt_id) && result.root == result.game_directory.parent_path() &&
            result.game_id == result.game_directory.filename() && safe_component(result.invalidation_id) &&
            same_settings(result.settings, record.workspace.settings),
        "Invalid workflow result descriptor");
    const auto attempt = record.workflow_directory / "attempts" / attempt_id;
    const auto relative = result.game_directory.lexically_relative(attempt);
    require(
        result.game_directory.is_absolute() && result.game_directory == result.game_directory.lexically_normal() &&
            !relative.empty() && !relative.is_absolute() && *relative.begin() != "..",
        "Result escapes its workflow attempt");
    for (const auto& component : relative)
      require(safe_component(component.string()), "Unsafe result component");
  };
  validate_reference(record.result_workspace, record.result_attempt_id);
  validate_reference(record.selection_workspace, record.selection_attempt_id);
}

void validate_record(const StitchingExperimentStore& store, const StoredStitchingExperiment& record) {
  (void)path_key(store, record.workspace.game_directory);
  validate_workflow_result_path(store, record);
  require(
      record.workspace.root == record.workspace.game_directory.parent_path() &&
          record.workspace.game_id == record.workspace.game_directory.filename().string(),
      "Experiment workspace identity does not match its path");
  require(safe_component(record.workspace.invalidation_id), "Experiment workspace owner is invalid");
  const std::set<std::string> states{"queued", "running", "scan", "frozen", "complete", "failed", "quarantined"};
  require(states.count(record.state), "Unknown saved experiment state");
  require(
      record.selection_fingerprint.empty() ||
          (record.selection_fingerprint.size() == 64 &&
           record.selection_fingerprint.find_first_not_of("0123456789abcdef") == std::string::npos),
      "Invalid saved selection fingerprint");
  require(
      record.artifact_generation_id.size() <= 255 && record.artifact_generation_id.find('\0') == std::string::npos,
      "Invalid saved artifact generation");
  require(
      record.process_session_id >= 0 && record.process_session_id <= std::numeric_limits<int>::max(),
      "Invalid experiment process session");
  require(
      record.process_token.size() <= 160 && record.process_token.find('\0') == std::string::npos,
      "Invalid experiment process token");
  require(
      record.reservation_token.size() <= 160 && record.reservation_token.find('\0') == std::string::npos,
      "Invalid experiment reservation token");
  require(
      record.sequence > 0 && record.baseline_sequence >= 0 && record.selection_owner_sequence >= 0,
      "Invalid session-local experiment sequence");
  require(
      (record.baseline_sequence == 0) == record.baseline_workspace_key.empty() &&
          (record.selection_owner_sequence == 0) == record.selection_owner_workspace_key.empty(),
      "Experiment dependency sequences require their workspace keys");
  for (const auto& dependency : {record.baseline_workspace_key, record.selection_owner_workspace_key}) {
    if (!dependency.empty())
      (void)key_path(store, dependency);
  }
  require(
      record.scan_duration_seconds > 0 && record.scan_duration_seconds <= 300,
      "Experiment scan duration exceeds its bound");
  require(
      record.saved_selection_fingerprint.empty() ||
          (record.saved_selection_fingerprint.size() == 64 &&
           record.saved_selection_fingerprint.find_first_not_of("0123456789abcdef") == std::string::npos),
      "Invalid inherited experiment selection fingerprint");
  require(
      record.source_config_revision.empty() ||
          (record.source_config_revision.size() == 64 &&
           record.source_config_revision.find_first_not_of("0123456789abcdef") == std::string::npos),
      "Invalid experiment source config revision");
  require(
      (record.state != "running" && record.state != "scan") || !record.process_token.empty() ||
          !record.workflow_id.empty(),
      "Running experiments require a persisted process token");
  require(
      record.state != "complete" || !record.artifact_generation_id.empty(),
      "Completed experiments require their artifact generation");
  require(
      record.failure.size() <= kMaximumFailureBytes && record.failure.find('\0') == std::string::npos,
      "Experiment failure message exceeds its limit");
  (void)settings_yaml(record.workspace.settings);
}

YAML::Node record_yaml(const StitchingExperimentStore& store, const StoredStitchingExperiment& record) {
  validate_record(store, record);
  YAML::Node node;
  node["key"] = path_key(store, record.workspace.game_directory);
  node["owner"] = record.workspace.invalidation_id;
  node["settings"] = settings_yaml(record.workspace.settings);
  node["state"] = record.state;
  node["selection"] = record.selection_fingerprint;
  node["artifact_generation"] = record.artifact_generation_id;
  node["process_session"] = record.process_session_id;
  node["process_token"] = record.process_token;
  node["reservation_token"] = record.reservation_token;
  if (!record.workflow_id.empty()) {
    node["workflow_id"] = record.workflow_id;
    node["workflow_active"] = record.workflow_active;
    node["workflow_directory"] = record.workflow_directory.string();
    if (record.result_workspace) {
      node["result_attempt_id"] = record.result_attempt_id;
      node["result_workspace"]["game_directory"] = record.result_workspace->game_directory.string();
      node["result_workspace"]["owner"] = record.result_workspace->invalidation_id;
    }
    if (record.selection_workspace) {
      node["selection_attempt_id"] = record.selection_attempt_id;
      node["selection_workspace"]["game_directory"] = record.selection_workspace->game_directory.string();
      node["selection_workspace"]["owner"] = record.selection_workspace->invalidation_id;
    }
  }
  node["sequence"] = record.sequence;
  node["baseline_sequence"] = record.baseline_sequence;
  node["selection_owner_sequence"] = record.selection_owner_sequence;
  node["baseline_workspace_key"] = record.baseline_workspace_key;
  node["selection_owner_workspace_key"] = record.selection_owner_workspace_key;
  node["saved_selection"] = record.saved_selection_fingerprint;
  if (!record.source_config_revision.empty())
    node["source_config_revision"] = record.source_config_revision;
  node["scan_duration_seconds"] = record.scan_duration_seconds;
  node["requires_ice_mask"] = record.requires_ice_mask;
  node["failure"] = record.failure;
  node["revision"] = record.revision;
  return node;
}

StoredStitchingExperiment parse_record(const StitchingExperimentStore& store, const YAML::Node& node) {
  keys(
      node,
      {"key",
       "owner",
       "settings",
       "state",
       "selection",
       "artifact_generation",
       "process_session",
       "process_token",
       "reservation_token",
       "workflow_id",
       "workflow_active",
       "workflow_directory",
       "result_attempt_id",
       "result_workspace",
       "selection_attempt_id",
       "selection_workspace",
       "sequence",
       "baseline_sequence",
       "selection_owner_sequence",
       "baseline_workspace_key",
       "selection_owner_workspace_key",
       "saved_selection",
       "source_config_revision",
       "scan_duration_seconds",
       "requires_ice_mask",
       "failure",
       "revision"});
  StoredStitchingExperiment record;
  record.workspace.game_directory = key_path(store, string_value(node["key"], 520));
  record.workspace.root = record.workspace.game_directory.parent_path();
  record.workspace.game_id = record.workspace.game_directory.filename().string();
  record.workspace.invalidation_id = string_value(node["owner"], 255);
  record.workspace.settings = parse_settings(node["settings"]);
  record.state = string_value(node["state"], 32);
  record.selection_fingerprint = string_value(node["selection"], 64, true);
  record.artifact_generation_id = string_value(node["artifact_generation"], 255, true);
  const uint64_t session = uint_value(node["process_session"]);
  require(session <= std::numeric_limits<int>::max(), "Experiment process session overflows");
  record.process_session_id = static_cast<int64_t>(session);
  record.process_token = string_value(node["process_token"], 160, true);
  record.reservation_token = string_value(node["reservation_token"], 160, true);
  if (node["workflow_id"]) {
    record.workflow_id = string_value(node["workflow_id"], 160);
    record.workflow_active = node["workflow_active"].as<bool>();
    record.workflow_directory = string_value(node["workflow_directory"], 4096);
    if (node["result_workspace"]) {
      keys(node["result_workspace"], {"game_directory", "owner"});
      record.result_attempt_id = string_value(node["result_attempt_id"], 160);
      auto result = record.workspace;
      result.game_directory = string_value(node["result_workspace"]["game_directory"], 4096);
      result.root = result.game_directory.parent_path();
      result.game_id = result.game_directory.filename().string();
      result.invalidation_id = string_value(node["result_workspace"]["owner"], 255);
      record.result_workspace = result;
    }
    if (node["selection_workspace"]) {
      keys(node["selection_workspace"], {"game_directory", "owner"});
      record.selection_attempt_id = string_value(node["selection_attempt_id"], 160);
      auto result = record.workspace;
      result.game_directory = string_value(node["selection_workspace"]["game_directory"], 4096);
      result.root = result.game_directory.parent_path();
      result.game_id = result.game_directory.filename().string();
      result.invalidation_id = string_value(node["selection_workspace"]["owner"], 255);
      record.selection_workspace = result;
    }
  } else {
    require(
        !node["workflow_directory"] && !node["workflow_active"] && !node["result_workspace"] &&
            !node["result_attempt_id"] && !node["selection_workspace"] && !node["selection_attempt_id"],
        "Result fields require workflow ownership");
  }
  const auto sequence = [&](const char* key) {
    const uint64_t value = uint_value(node[key]);
    require(value <= std::numeric_limits<int>::max(), "Experiment queue sequence overflows");
    return static_cast<int>(value);
  };
  record.sequence = sequence("sequence");
  record.baseline_sequence = sequence("baseline_sequence");
  record.selection_owner_sequence = sequence("selection_owner_sequence");
  record.baseline_workspace_key = string_value(node["baseline_workspace_key"], 520, true);
  record.selection_owner_workspace_key = string_value(node["selection_owner_workspace_key"], 520, true);
  record.saved_selection_fingerprint = string_value(node["saved_selection"], 64, true);
  if (node["source_config_revision"])
    record.source_config_revision = string_value(node["source_config_revision"], 64);
  record.scan_duration_seconds = sequence("scan_duration_seconds");
  require(node["requires_ice_mask"].IsScalar(), "Experiment mask flag is invalid");
  record.requires_ice_mask = node["requires_ice_mask"].as<bool>();
  record.failure = string_value(node["failure"], kMaximumFailureBytes, true);
  record.revision = uint_value(node["revision"]);
  require(record.revision > 0, "Saved experiment revision must be positive");
  validate_record(store, record);
  return record;
}

// Opens parent/name as a directory without following a link. The status says
// whether the saved data is at fault (NotFound: it is missing, InvalidArgument:
// it is a link or some other non-directory) or the filesystem refused
// (Internal), so recovery never mistakes the latter for a bad history.
absl::StatusOr<hm::stitching::PinnedDirectory> open_owned_directory(
    const hm::stitching::PinnedDirectory& parent,
    const std::string& name,
    const std::string& description) {
  struct stat metadata{};
  if (::fstatat(parent.descriptor(), name.c_str(), &metadata, AT_SYMLINK_NOFOLLOW) != 0)
    return errno == ENOENT ? absl::NotFoundError("The " + description + " " + name + " is missing")
                           : io_error("Cannot inspect the " + description + " " + name);
  if (!S_ISDIR(metadata.st_mode))
    return absl::InvalidArgumentError("The " + description + " " + name + " is not a directory");
  auto child = parent.OpenChild(name, description);
  if (!child.ok())
    return absl::InternalError(std::string(child.status().message()));
  if (!child->has_value())
    return absl::NotFoundError("The " + description + " " + name + " is missing");
  return std::move(**child);
}

// Strict callers get the statuses they always got, which the workflow task
// maps into its error protocol. Recovery asks for the precise ones.
absl::StatusOr<hm::stitching::PinnedDirectory> open_workspace(
    const StoreLock& lock,
    const StitchingExperimentStore& store,
    const fs::path& path,
    bool precise = false) {
  const auto workflow_root = store.game_directory / "_hockeymon/workflows";
  const auto workflow_relative = path.lexically_relative(workflow_root);
  const bool workflow =
      !workflow_relative.empty() && !workflow_relative.is_absolute() && *workflow_relative.begin() != "..";
  const auto key = workflow ? workflow_relative : fs::path(path_key(store, path));
  for (const auto& component : key)
    require(safe_component(component.string()), "Invalid workspace component");
  auto current =
      hm::stitching::PinnedDirectory::Open(workflow ? workflow_root : lock.directory.path(), "experiment store");
  if (!current.ok())
    return current.status();
  for (const auto& component : key) {
    if (precise) {
      auto next = open_owned_directory(*current, component.string(), "experiment workspace directory");
      if (absl::IsNotFound(next.status()))
        return absl::NotFoundError("Saved experiment workspace is missing: " + path.string());
      if (!next.ok())
        return next.status();
      current = std::move(*next);
      continue;
    }
    auto next = current->OpenChild(component.string(), "experiment workspace");
    if (!next.ok())
      return next.status();
    if (!next->has_value())
      return absl::NotFoundError("Saved experiment workspace is missing: " + path.string());
    current = std::move(**next);
  }
  return std::move(*current);
}

absl::StatusOr<YAML::Node> read_config(const fs::path& path) {
  std::string text;
  HM_ASSIGN_OR_RETURN(
      text, hm::stitching::read_bounded_regular_file_no_follow(path, kMaximumConfigBytes, "experiment config"));
  auto node = YAML::Load(text);
  require(node.IsMap(), "Experiment config must contain a map");
  return node;
}

absl::StatusOr<YAML::Node> validate_workspace_config(
    const StoreLock& lock,
    const StitchingExperimentStore& store,
    const StitchingExperimentWorkspace& workspace) {
  auto directory = open_workspace(lock, store, workspace.game_directory);
  if (!directory.ok())
    return directory.status();
  YAML::Node config;
  HM_ASSIGN_OR_RETURN(config, read_config(directory->path() / "_hockeymon/config.yaml"));
  const YAML::Node calibration = config["hstream_ui"]["stitching_calibration"];
  require(
      calibration.IsMap() && calibration["invalidation_id"].as<std::string>("") == workspace.invalidation_id,
      "Saved experiment workspace owner changed");
  require(
      calibration["control_points"].as<int>(0) == workspace.settings.control_points &&
          calibration["frame_count"].as<int>(0) == workspace.settings.frame_count &&
          config["stitching"]["calibration_frame_count"].as<int>(0) == workspace.settings.frame_count,
      "Saved experiment count/settings no longer match their workspace");
  if (workspace.settings.camera) {
    const auto actual = hm::stitching::read_stitch_camera_selection(config);
    require(
        actual.ok() && same_camera_snapshot(*actual, *workspace.settings.camera),
        "Saved experiment input lens or FOV no longer matches its workspace");
  }
  if (workspace.settings.control_point_matcher) {
    const auto actual =
        hm::stitching::ParseControlPointMatcher(config["stitching"]["control_point_matcher"].as<std::string>(""));
    const auto expected = hm::stitching::ParseControlPointMatcher(*workspace.settings.control_point_matcher);
    require(
        config["stitching"]["control_point_matcher"] && actual.ok() && expected.ok() && *actual == *expected,
        "Saved experiment control-point matcher no longer matches its workspace");
  }
  if (workspace.settings.control_point_filtering) {
    const auto actual = hm::stitching::read_control_point_filtering(config);
    require(
        actual.ok() && *actual == *workspace.settings.control_point_filtering,
        "Saved experiment geometric filtering no longer matches its workspace");
  }
  if (workspace.settings.control_point_selection) {
    const auto actual = hm::stitching::read_control_point_selection(config);
    const auto expected = hm::stitching::ParseControlPointSelection(*workspace.settings.control_point_selection);
    require(
        config["stitching"]["control_point_selection"] && actual.ok() && expected.ok() && *actual == *expected,
        "Saved experiment control-point selection no longer matches its workspace");
  }
  if (workspace.settings.control_point_resolution) {
    const auto actual = hm::stitching::read_control_point_resolution(config);
    const auto expected = hm::stitching::ParseControlPointResolution(*workspace.settings.control_point_resolution);
    require(
        config["stitching"]["control_point_resolution"] && actual.ok() && expected.ok() && *actual == *expected,
        "Saved experiment control-point resolution no longer matches its workspace");
  }
  std::string manual;
  HM_ASSIGN_OR_RETURN(manual, hm::stitching::manual_control_point_fingerprint(config));
  require(
      manual == workspace.settings.manual_control_points.value_or(""),
      "Saved experiment manual control points no longer match their workspace");
  return config;
}

absl::StatusOr<hm::stitching::PlayerFrameSelectionPlan> selected_plan(const YAML::Node& config) {
  return hm::stitching::ParsePlayerFrameSelectionPlan(config["stitching"]["calibration_frame_selection"]);
}

int64_t plan_anchor(const hm::stitching::PlayerFrameSelectionPlan& plan) {
  if (const auto reference = plan.context.find("scan_reference_ns"); reference != plan.context.end())
    return YAML::Node(reference->second).as<int64_t>();
  const auto found = plan.context.find("decode_anchor_ns");
  require(found != plan.context.end(), "Saved selection has no numeric decode anchor");
  return uint_value(YAML::Node(found->second));
}

absl::Status make_private_directory(const fs::path& path);

// Recovery's view of owner.yaml. Strict readers validate it inline, exactly as
// they always have: the workflow task derives its protocol code from the text
// of an error.
struct OwnerMarker {
  uint64_t version{0};
  // The canonical game directory the store was created in.
  std::string game_directory;
  bool discard_pending{false};
};

OwnerMarker parse_owner(const std::string& text) {
  const auto marker = YAML::Load(text);
  keys(marker, {"version", "game_directory", "discard_pending"});
  return {
      uint_value(marker["version"]),
      string_value(marker["game_directory"], kMaximumOwnerBytes),
      marker["discard_pending"].as<bool>(false)};
}

// Recovery's reader for owner.yaml and index.yaml. A missing, oversized or
// non-regular file is invalid saved data; failing to read a sound file is an
// I/O error, which must never be mistaken for a bad history. Strict readers
// keep read_bounded_regular_file_no_follow and the statuses it has always had.
absl::StatusOr<std::string> read_catalog_file(
    const hm::stitching::PinnedDirectory& directory,
    const char* name,
    size_t maximum,
    const std::string& description) {
  struct stat metadata{};
  if (::fstatat(directory.descriptor(), name, &metadata, AT_SYMLINK_NOFOLLOW) != 0)
    return errno == ENOENT ? absl::NotFoundError("The " + description + " is missing")
                           : io_error("Cannot inspect the " + description);
  if (!S_ISREG(metadata.st_mode) || metadata.st_size < 0 || static_cast<uint64_t>(metadata.st_size) > maximum)
    return absl::InvalidArgumentError("The " + description + " is not a bounded regular file");
  auto text = hm::stitching::read_bounded_regular_file_no_follow(directory.path() / name, maximum, description);
  if (!text.ok())
    return absl::InternalError(std::string(text.status().message()));
  return text;
}

// Takes the stable game-level lock. The store directory need not exist. With
// an admission, nothing is created or locked unless the private state directory
// found here is the one that admission was taken on: both are found by path,
// and a game put at the path in between may be owned by something else.
absl::StatusOr<std::unique_ptr<StoreLock>> lock_store(
    const StitchingExperimentStore& store,
    bool create,
    bool advisory,
    const hm::game_operation::Lock* admission = nullptr) {
  require(
      store.directory.is_absolute() && store.directory == store.directory.lexically_normal() &&
          store.game_directory.is_absolute() && store.game_directory == store.game_directory.lexically_normal(),
      "Experiment store paths must be canonical absolute paths");
  require(
      store.directory == store.game_directory / "_hockeymon/stitching-experiments",
      "Experiment store is outside its game");
  if (create)
    HM_RETURN_IF_ERROR(hm::game_storage::EnsureStateDirectory(store.game_directory));
  auto game = hm::stitching::PinnedDirectory::Open(
      hm::game_storage::StateDirectory(store.game_directory), "experiment game state");
  if (!game.ok())
    return game.status();
  if (admission != nullptr) {
    bool admitted = false;
    HM_ASSIGN_OR_RETURN(admitted, admission->Guards(game->descriptor()));
    if (!admitted)
      return absl::AbortedError("The game was replaced while its saved experiments were being opened");
  }
  auto lock = std::make_unique<StoreLock>();
  // This inode survives explicit cache deletion. A lock inside the removable
  // directory would let a concurrent opener create a second lock during discard.
  lock->descriptor.value = ::openat(
      game->descriptor(),
      ".stitching-experiments.lock",
      (advisory ? O_RDONLY : O_CREAT | O_RDWR) | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK,
      0600);
  if (lock->descriptor.value < 0)
    return io_error("Cannot open experiment store lock");
  struct stat metadata{};
  if (::fstat(lock->descriptor.value, &metadata) != 0 || !S_ISREG(metadata.st_mode))
    return absl::FailedPreconditionError("Experiment store lock is not a regular file");
  if (admission != nullptr) {
    // Waiting for a lock on the file admission already has locked would never end.
    bool aliased = false;
    HM_ASSIGN_OR_RETURN(aliased, admission->LockedOn(lock->descriptor.value));
    if (aliased)
      return absl::FailedPreconditionError(
          ".stitching-experiments.lock and .game-operation.lock in " +
          hm::game_storage::StateDirectory(store.game_directory).string() +
          " are one file. Delete both while nothing is using the game; they are made again when needed");
  }
  while (::flock(lock->descriptor.value, advisory ? LOCK_SH | LOCK_NB : LOCK_EX) != 0) {
    if (advisory && errno == EWOULDBLOCK)
      return absl::UnavailableError("Experiment catalog is being updated");
    if (errno != EINTR)
      return io_error("Cannot lock experiment store");
  }
  lock->state = std::move(*game);
  return lock;
}

absl::StatusOr<std::unique_ptr<StoreLock>> acquire(
    const StitchingExperimentStore& store,
    bool validate_owner = true,
    bool create = false,
    bool allow_pending_discard = false,
    bool advisory = false) {
  auto locked = lock_store(store, create, advisory);
  if (!locked.ok())
    return locked.status();
  auto lock = std::move(*locked);
  if (create)
    HM_RETURN_IF_ERROR(make_private_directory(lock->state.path() / "stitching-experiments"));
  auto directory = lock->state.OpenChild("stitching-experiments", "experiment store");
  if (!directory.ok())
    return directory.status();
  if (!directory->has_value())
    return absl::NotFoundError("Experiment store was removed");
  lock->directory = std::move(**directory);
  if (validate_owner) {
    std::string text;
    HM_ASSIGN_OR_RETURN(
        text,
        hm::stitching::read_bounded_regular_file_no_follow(
            lock->directory.path() / "owner.yaml", kMaximumOwnerBytes, "experiment store owner"));
    const auto owner = YAML::Load(text);
    keys(owner, {"version", "game_directory", "discard_pending"});
    require(
        uint_value(owner["version"]) == 1 &&
            string_value(owner["game_directory"], kMaximumOwnerBytes) == store.game_directory.generic_string(),
        "Experiment store belongs to another game or schema");
    lock->discard_pending = owner["discard_pending"].as<bool>(false);
    if (lock->discard_pending && !allow_pending_discard)
      return absl::FailedPreconditionError(
          "Experiment discard was interrupted. Use Discard results again to finish removing its retained data.");
  }
  return lock;
}

absl::Status atomic_write(const StoreLock& lock, const std::string& name, const std::string& contents) {
  static std::atomic<uint64_t> sequence{0};
  std::string temporary;
  Descriptor output;
  for (int attempt = 0; attempt < 16; ++attempt) {
    temporary = ".write-" + std::to_string(::getpid()) + "-" + std::to_string(++sequence);
    output.value = ::openat(
        lock.directory.descriptor(), temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (output.value >= 0)
      break;
    if (errno != EEXIST)
      return io_error("Cannot stage experiment catalog");
  }
  if (output.value < 0)
    return absl::AlreadyExistsError("Cannot reserve an experiment catalog staging file");
  struct Cleanup {
    int directory;
    const std::string& name;
    ~Cleanup() {
      ::unlinkat(directory, name.c_str(), 0);
    }
  } cleanup{lock.directory.descriptor(), temporary};
  size_t offset = 0;
  while (offset < contents.size()) {
    const ssize_t written = ::write(output.value, contents.data() + offset, contents.size() - offset);
    if (written < 0 && errno == EINTR)
      continue;
    if (written <= 0)
      return io_error("Cannot write experiment catalog");
    offset += written;
  }
  if (::fsync(output.value) != 0)
    return io_error("Cannot sync experiment catalog");
  if (::renameat(lock.directory.descriptor(), temporary.c_str(), lock.directory.descriptor(), name.c_str()) != 0)
    return io_error("Cannot publish experiment catalog");
  return ::fsync(lock.directory.descriptor()) == 0 ? absl::OkStatus() : io_error("Cannot sync experiment store");
}

absl::StatusOr<std::string> index_text(const StitchingExperimentStore& store, const Index& index) {
  if (index.catalog.experiments.size() > kMaximumStoredStitchingExperiments)
    return absl::ResourceExhaustedError("Experiment history is full; retained frame sets were not removed");
  YAML::Node node;
  node["version"] = 1;
  node["experiments"] = YAML::Node(YAML::NodeType::Sequence);
  node["selected_by_count"] = YAML::Node(YAML::NodeType::Map);
  node["reservations"] = YAML::Node(YAML::NodeType::Map);
  for (const auto& record : index.catalog.experiments)
    node["experiments"].push_back(record_yaml(store, record));
  for (const auto& [count, key] : index.catalog.selected_by_count)
    node["selected_by_count"][std::to_string(count)] = key;
  for (const auto& [count, reservation] : index.reservations) {
    auto item = node["reservations"][std::to_string(count)];
    item["anchor_ns"] = reservation.anchor_ns;
    item["key"] = reservation.key;
    item["token"] = reservation.token;
  }
  YAML::Emitter emitter;
  emitter.SetDoublePrecision(std::numeric_limits<double>::max_digits10);
  emitter << node;
  if (!emitter.good() || emitter.size() + 1 > kMaximumStitchingExperimentCatalogBytes)
    return absl::ResourceExhaustedError("Experiment catalog is full; retained history was not truncated");
  return std::string(emitter.c_str()) + '\n';
}

absl::Status write_index(const StoreLock& lock, const StitchingExperimentStore& store, const Index& index) {
  std::string text;
  HM_ASSIGN_OR_RETURN(text, index_text(store, index));
  HM_RETURN_IF_ERROR(atomic_write(lock, "index.yaml", text));
  return hm::game_storage::RefreshManifest(store.game_directory, "stitching-experiments");
}

absl::StatusOr<Index> read_index(
    const StoreLock& lock,
    const StitchingExperimentStore& store,
    bool advisory = false,
    bool precise = false) {
  std::string text;
  HM_ASSIGN_OR_RETURN(
      text,
      hm::stitching::read_bounded_regular_file_no_follow(
          lock.directory.path() / "index.yaml", kMaximumStitchingExperimentCatalogBytes, "experiment catalog"));
  const auto node = YAML::Load(text);
  keys(node, {"version", "experiments", "selected_by_count", "reservations"});
  require(uint_value(node["version"]) == 1, "Unknown experiment catalog version");
  require(
      node["experiments"].IsSequence() && node["experiments"].size() <= kMaximumStoredStitchingExperiments,
      "Experiment history exceeds its row limit");
  Index index;
  std::set<std::string> record_keys;
  std::set<std::pair<fs::path, int>> session_sequences;
  for (const auto& item : node["experiments"]) {
    auto record = parse_record(store, item);
    const auto key = path_key(store, record.workspace.game_directory);
    require(record_keys.insert(key).second, "Duplicate saved experiment record");
    require(
        session_sequences.emplace(record.workspace.root, record.sequence).second,
        "Duplicate experiment sequence within one session");
    if (!advisory) {
      auto directory = open_workspace(lock, store, record.workspace.game_directory, precise);
      if (!directory.ok())
        return directory.status();
    }
    index.catalog.experiments.push_back(std::move(record));
  }
  for (const auto& record : index.catalog.experiments) {
    for (const auto& dependency : {record.baseline_workspace_key, record.selection_owner_workspace_key})
      require(dependency.empty() || record_keys.count(dependency), "Experiment dependency refers to a missing record");
  }
  require(
      node["selected_by_count"].IsMap() && node["selected_by_count"].size() <= hm::stitching::kPlayerFrameMaximumPairs,
      "Invalid selected-count catalog");
  for (const auto& item : node["selected_by_count"]) {
    const int count = count_value(item.first);
    const auto key = string_value(item.second, 520);
    require(
        record_keys.count(key) && index.catalog.selected_by_count.emplace(count, key).second,
        "Selected count refers to a missing or duplicate record");
    const auto found =
        std::find_if(index.catalog.experiments.begin(), index.catalog.experiments.end(), [&](const auto& record) {
          return path_key(store, record.workspace.game_directory) == key;
        });
    require(
        found->workspace.settings.frame_count == count && !found->selection_fingerprint.empty(),
        "Selected-count owner has no matching frozen plan");
  }
  require(
      node["reservations"].IsMap() && node["reservations"].size() <= hm::stitching::kPlayerFrameMaximumPairs,
      "Invalid count reservation catalog");
  for (const auto& item : node["reservations"]) {
    const int count = count_value(item.first);
    keys(item.second, {"anchor_ns", "key", "token"});
    Reservation reservation{
        item.second["anchor_ns"].as<int64_t>(),
        string_value(item.second["key"], 520),
        string_value(item.second["token"], 160)};
    (void)key_path(store, reservation.key);
    require(index.reservations.emplace(count, std::move(reservation)).second, "Duplicate count reservation");
  }
  for (auto row = index.catalog.experiments.rbegin(); row != index.catalog.experiments.rend(); ++row) {
    const int count = row->workspace.settings.frame_count;
    if (!row->saved_selection_fingerprint.empty() && row->saved_selection_fingerprint == row->selection_fingerprint &&
        !index.catalog.selected_by_count.count(count) && !index.reservations.count(count)) {
      // Insertion order records when each immutable main snapshot was queued;
      // later runner state revisions must not make an older snapshot current.
      index.catalog.retained_by_count.emplace(count, path_key(store, row->workspace.game_directory));
    }
  }
  return index;
}

absl::Status make_private_directory(const fs::path& path) {
  if (::mkdir(path.c_str(), 0700) != 0 && errno != EEXIST)
    return io_error("Cannot create experiment directory");
  struct stat metadata{};
  if (::lstat(path.c_str(), &metadata) != 0)
    return io_error("Cannot inspect experiment directory");
  if (!S_ISDIR(metadata.st_mode))
    return absl::FailedPreconditionError("Experiment directory is not a real directory: " + path.string());
  Descriptor parent{::open(path.parent_path().c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY)};
  if (parent.value < 0 || ::fsync(parent.value) != 0)
    return io_error("Cannot sync experiment directory creation");
  return absl::OkStatus();
}

absl::Status invalid_catalog(const std::exception& error) {
  return absl::InvalidArgumentError("Invalid saved stitching experiments: " + std::string(error.what()));
}

std::string owner_text(const fs::path& game) {
  YAML::Node marker;
  marker["version"] = 1;
  marker["game_directory"] = game.generic_string();
  std::string contents = YAML::Dump(marker) + '\n';
  require(contents.size() <= kMaximumOwnerBytes, "Canonical game path exceeds the owner-marker limit");
  return contents;
}

absl::Status write_owner(const StoreLock& lock, const fs::path& game) {
  return atomic_write(lock, "owner.yaml", owner_text(game));
}

constexpr char kStoreName[] = "stitching-experiments";
// A history the dialog cannot use is renamed to a hidden sibling of the store,
// named with this prefix and the UTC time. The leading dot keeps workflow
// snapshots, which copy a game's private state, from taking it along. Nothing
// deletes it: a kept copy can hold rows whose runners were never confirmed
// stopped, so only the operator can decide that it is no longer needed.
constexpr char kUnusablePrefix[] = ".stitching-experiments-unusable-";
// The empty store that takes its place is written under a name with this
// prefix, made for the attempt, and renamed into place complete.
constexpr char kStagedPrefix[] = ".stitching-experiments-new-";

// Recovery acts only on what it found in the saved data itself: something
// missing (NotFound) or of the wrong kind (InvalidArgument). Every other status
// is the filesystem refusing this time and goes back to the caller untouched.
bool history_unusable(const absl::Status& status) {
  return absl::IsInvalidArgument(status) || absl::IsNotFound(status);
}

// Only the names a replacement produces, sorted by name. A directory someone
// else put beside the store is not listed as a kept history. A listing that
// cannot be read to the end is an error, not a shorter list.
absl::StatusOr<std::vector<fs::path>> unusable_histories(const fs::path& game) {
  static const std::regex kept(R"(\.stitching-experiments-unusable-[0-9]{8}T[0-9]{6}Z(-[0-9]{1,2})?)");
  std::vector<fs::path> result;
  std::error_code error;
  for (fs::directory_iterator entry(hm::game_storage::StateDirectory(game), error), end; !error && entry != end;
       entry.increment(error)) {
    if (std::regex_match(entry->path().filename().string(), kept))
      result.push_back(entry->path());
  }
  if (error)
    return absl::InternalError("Cannot list the kept experiment histories: " + error.message());
  std::sort(result.begin(), result.end());
  return result;
}

// Opening creates a missing sessions directory; anything else under that name
// can never hold a workspace.
absl::Status check_sessions(const StoreLock& lock) {
  struct stat sessions{};
  if (::fstatat(lock.directory.descriptor(), "sessions", &sessions, AT_SYMLINK_NOFOLLOW) != 0)
    return errno == ENOENT ? absl::OkStatus() : io_error("Cannot inspect experiment sessions");
  return S_ISDIR(sessions.st_mode) ? absl::OkStatus()
                                   : absl::InvalidArgumentError("Experiment sessions is not a directory");
}

// Where the name recorded in an owner marker leads, found out before any lock
// is taken. The name can be anywhere, including on a filesystem that has
// stopped answering, and nothing but this open should have to wait on that.
struct RecordedName {
  // As recorded. Empty when the marker could not be read or names this game.
  std::string text;
  // The store the marker was read from. What was found out is about that one:
  // another open can have replaced it by the time this one has the locks.
  struct stat read_from{};
  // Why the marker could not be read here, if the filesystem refused.
  std::string unread;
  // The store the strict open would use under that name: the text is a
  // canonical spelling, character for character as the strict open compares
  // it, and its private state and store directories are there as themselves,
  // not as links.
  bool leads_somewhere{false};
  struct stat store{};
  // Why the lookup has no answer, if it failed for any reason but the name
  // being gone.
  std::string unanswered;
};

RecordedName look_up_recorded_name(const StitchingExperimentStore& store) {
  RecordedName recorded;
  std::string text;
  {
    // Through the private state and store directories opened as themselves. A
    // store that is a link is kept aside as the link it is, unread: what it
    // points to can be anywhere, and is not this open's to look into.
    Descriptor state, directory, file;
    state.value = ::open(
        hm::game_storage::StateDirectory(store.game_directory).c_str(),
        O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (state.value < 0)
      return recorded;
    directory.value = ::openat(state.value, kStoreName, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (directory.value < 0)
      return recorded;
    if (::fstat(directory.value, &recorded.read_from) != 0) {
      recorded.unread = std::strerror(errno);
      return recorded;
    }
    file.value = ::openat(directory.value, "owner.yaml", O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (file.value < 0) {
      if (errno != ENOENT && errno != ELOOP)
        recorded.unread = std::strerror(errno);
      return recorded;
    }
    struct stat metadata{};
    if (::fstat(file.value, &metadata) != 0) {
      recorded.unread = std::strerror(errno);
      return recorded;
    }
    // Anything but a marker of ordinary size is judged under the lock.
    if (!S_ISREG(metadata.st_mode) || metadata.st_size < 0 ||
        static_cast<uint64_t>(metadata.st_size) > kMaximumOwnerBytes)
      return recorded;
    text.resize(static_cast<size_t>(metadata.st_size));
    size_t offset = 0;
    while (offset < text.size()) {
      const ssize_t count = ::read(file.value, text.data() + offset, text.size() - offset);
      if (count < 0 && errno == EINTR)
        continue;
      if (count < 0) {
        recorded.unread = std::strerror(errno);
        return recorded;
      }
      if (count == 0)
        break;
      offset += static_cast<size_t>(count);
    }
    text.resize(offset);
  }
  try {
    const auto marker = parse_owner(text);
    if (marker.game_directory == store.game_directory.generic_string())
      return recorded;
    recorded.text = marker.game_directory;
  } catch (const std::bad_alloc&) {
    throw;
  } catch (const std::exception&) {
    // A marker that does not parse is judged under the lock.
    return recorded;
  }
  const fs::path name(recorded.text);
  if (!name.is_absolute())
    return recorded;
  std::error_code error;
  const fs::path canonical = fs::canonical(name, error);
  if (error) {
    if (error != std::errc::no_such_file_or_directory && error != std::errc::not_a_directory)
      recorded.unanswered = error.message();
    return recorded;
  }
  if (canonical.generic_string() != recorded.text)
    return recorded;
  // Both directories as themselves, and the store's own identity: a mount can
  // cover the store under one name of the game and not under another.
  struct stat state{};
  const fs::path state_directory = hm::game_storage::StateDirectory(name);
  for (const auto& [path, found] :
       {std::pair{state_directory, &state}, std::pair{state_directory / kStoreName, &recorded.store}}) {
    if (::lstat(path.c_str(), found) != 0) {
      if (errno != ENOENT && errno != ENOTDIR)
        recorded.unanswered = std::strerror(errno);
      return recorded;
    }
    if (!S_ISDIR(found->st_mode))
      return recorded;
  }
  recorded.leads_somewhere = true;
  return recorded;
}

// What is wrong with the saved history, if anything. Throws, like every catalog
// reader, for contents that do not parse. recorded is what was found out about
// the marker's name before the locks were taken.
absl::Status judge(const StoreLock& lock, const StitchingExperimentStore& store, const RecordedName& recorded) {
  auto text = read_catalog_file(lock.directory, "owner.yaml", kMaximumOwnerBytes, "experiment store owner");
  if (absl::IsNotFound(text.status())) {
    // Without a marker only an empty directory is a store; opening creates it.
    std::error_code error;
    for (fs::directory_iterator entry(lock.directory.path(), error), end; !error && entry != end;
         entry.increment(error)) {
      if (entry->path().filename() != ".lock")
        return absl::InvalidArgumentError("Experiment store has data but no valid ownership marker");
    }
    return error ? absl::InternalError("Cannot read the saved experiments: " + error.message()) : absl::OkStatus();
  }
  if (!text.ok())
    return text.status();
  const auto marker = parse_owner(*text);
  if (marker.game_directory != store.game_directory.generic_string()) {
    // The recorded name can still be a canonical name of this very directory:
    // a bind mount gives one directory two. Then nothing was renamed. The
    // history is in use under the other name, and setting it aside here would
    // take it away from there, and the next open there would do the same to
    // this one. What counts is whether opening the recorded name would open
    // this history. A link left at the old name after a rename does not
    // qualify: opening it leads here. A lookup that failed for any reason but
    // the name being gone is not an answer, and is reported. The lookup itself
    // was done before the locks were taken; here its result is only compared.
    // What was looked up is about the store the marker was read from then, and
    // the name it held. Another open can have replaced that store since, with
    // one whose marker reads the same; this one starts again rather than judge
    // the newcomer by what the old one's name led to.
    struct stat judged{};
    if (::fstat(lock.directory.descriptor(), &judged) != 0)
      return io_error("Cannot inspect the saved experiments");
    if (!recorded.unread.empty())
      return absl::InternalError("Cannot read the experiment store owner: " + recorded.unread);
    if (recorded.text != marker.game_directory || recorded.read_from.st_dev != judged.st_dev ||
        recorded.read_from.st_ino != judged.st_ino)
      return absl::AbortedError("The saved experiments changed while they were being opened");
    if (!recorded.unanswered.empty())
      return absl::InternalError(
          "Cannot tell whether " + marker.game_directory +
          ", which the saved stitching experiments were saved for, is another name of this directory: " +
          recorded.unanswered);
    if (recorded.leads_somewhere) {
      // The store that name leads to against the one being judged here.
      if (recorded.store.st_dev == judged.st_dev && recorded.store.st_ino == judged.st_ino)
        return absl::FailedPreconditionError(
            "The saved stitching experiments were saved for " + marker.game_directory +
            ", which is another name of this same directory. Open the game under that name: an experiment " +
            "history does not yet follow its game to another name");
    }
    // Saved for another directory: the game was renamed, moved or copied. Rows
    // name that directory in their workflow paths, media links, frame
    // selections and match bundles, so they cannot be used from here. The
    // marker decides that; nothing else in the history is read, however little
    // it holds.
    return absl::InvalidArgumentError(
        "they were saved for " + marker.game_directory + ", but this game is " + store.game_directory.generic_string() +
        ", and an experiment history does not yet follow its game to another directory");
  }
  if (marker.version != 1)
    return absl::InvalidArgumentError("Unknown experiment store version");
  // An interrupted discard is finished by Discard, which the dialog offers.
  if (marker.discard_pending)
    return absl::OkStatus();
  HM_RETURN_IF_ERROR(check_sessions(lock));
  // The strict reader reports a missing catalog and one it could not read with
  // the same status. Tell them apart before reading it for its contents.
  const auto catalog =
      read_catalog_file(lock.directory, "index.yaml", kMaximumStitchingExperimentCatalogBytes, "experiment catalog");
  if (!catalog.ok())
    return catalog.status();
  return read_index(lock, store, /*advisory=*/false, /*precise=*/true).status();
}

// Whether name in directory is this inode. kUnknown when the lookup itself
// failed, which a caller must not take for "it is something else".
enum class Named { kYes, kNo, kUnknown };
Named named(int directory, const char* name, const struct stat& inode) noexcept {
  struct stat entry{};
  if (::fstatat(directory, name, &entry, AT_SYMLINK_NOFOLLOW) != 0)
    return errno == ENOENT ? Named::kNo : Named::kUnknown;
  return entry.st_dev == inode.st_dev && entry.st_ino == inode.st_ino ? Named::kYes : Named::kNo;
}

// Test hook, in the manner of HM_TEST_TRANSACTION_RMDIR_FAILURE. An allocation
// failure half way through a replacement, a publication that fails, a rename
// whose reply is lost and a staged store that cannot be removed cannot be
// produced from outside.
bool injected_failure(const char* step) noexcept {
  const char* failure = std::getenv("HSTREAM_TEST_EXPERIMENT_REPLACEMENT_FAILURE");
  return failure != nullptr && std::strcmp(failure, step) == 0;
}

// Renames from to a free name, never onto an existing entry, and says whether
// moved is now under to. It renames only while from is still moved; if it is
// not, moved may already be under to, and that is the answer. NFS can perform a
// rename and still report failure when its reply is lost, so after an error
// the answer also comes from what is on disk, and can be kUnknown; errno is
// then still the rename's. NFS has no no-replace rename either. There the
// destination is looked at once more just before the rename: it was last seen
// free under locks that every cooperating writer takes, but that can be a
// whole inventory scan ago.
Named rename_to_free_name(int directory, const char* from, const char* to, const struct stat& moved) noexcept {
  const Named source = named(directory, from, moved);
  if (source != Named::kYes)
    return source == Named::kUnknown ? Named::kUnknown : named(directory, to, moved);
  int error = 0;
  if (::renameat2(directory, from, directory, to, RENAME_NOREPLACE) != 0) {
    error = errno;
    if (error == EINVAL || error == ENOSYS || error == EOPNOTSUPP || error == ENOTSUP) {
      struct stat taken{};
      if (::fstatat(directory, to, &taken, AT_SYMLINK_NOFOLLOW) == 0)
        error = EEXIST;
      else if (errno != ENOENT)
        error = errno;
      else
        error = ::renameat(directory, from, directory, to) == 0 ? 0 : errno;
    }
  }
  // A rename that happened and whose reply was lost, for a test.
  if (error == 0 && injected_failure("rename-reply"))
    error = EIO;
  if (error == 0)
    return Named::kYes;
  const Named there = named(directory, to, moved);
  errno = error;
  return there;
}

// Whether a directory has any entry at all. Stops at the first one.
absl::StatusOr<bool> has_entries(int directory) {
  const int copy = ::fcntl(directory, F_DUPFD_CLOEXEC, 0);
  const std::unique_ptr<DIR, int (*)(DIR*)> stream(copy < 0 ? nullptr : ::fdopendir(copy), ::closedir);
  if (!stream) {
    if (copy >= 0)
      ::close(copy);
    return io_error("Cannot read the new experiment history");
  }
  ::rewinddir(stream.get());
  for (;;) {
    errno = 0;
    const dirent* entry = ::readdir(stream.get());
    if (!entry)
      return errno == 0 ? absl::StatusOr<bool>(false) : io_error("Cannot read the new experiment history");
    if (std::strcmp(entry->d_name, ".") != 0 && std::strcmp(entry->d_name, "..") != 0)
      return true;
  }
}

// An entry a replacement makes in its staged directory. attempted is set before
// the call that makes it, because the call can succeed and still report
// failure; the inode is known once the entry has been looked at.
struct StagedEntry {
  bool attempted{false};
  bool known{false};
  struct stat inode{};
};

// Creates name in directory with these contents, never over an existing entry.
absl::Status create_file(int directory, const char* name, const std::string& contents, StagedEntry* entry) {
  entry->attempted = true;
  Descriptor output;
  output.value = ::openat(directory, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (output.value < 0) {
    // Something else put it there. It is not this attempt's to remove.
    entry->attempted = errno != EEXIST;
    return io_error("Cannot create a new experiment catalog");
  }
  entry->known = ::fstat(output.value, &entry->inode) == 0;
  size_t offset = 0;
  while (offset < contents.size()) {
    const ssize_t written = ::write(output.value, contents.data() + offset, contents.size() - offset);
    if (written < 0 && errno == EINTR)
      continue;
    if (written <= 0)
      return io_error("Cannot write a new experiment catalog");
    offset += written;
  }
  return ::fsync(output.value) == 0 ? absl::OkStatus() : io_error("Cannot sync a new experiment catalog");
}

// A replacement in progress, and the way back from one that is not finished.
//
// Under game admission and the stable lock, which every cooperating opener
// takes, an empty store is written completely under a name made for the
// attempt, the saved history is renamed to its kept name, and the new store is
// renamed into place. A strict reader, such as a workflow task releasing its
// game, therefore never finds a store half made.
//
// Unless the new store was published, revert() puts the history back under the
// store's name and removes the staged store, so that no opener finds that name
// free or a staged store left to count in the game inventory. The destructor
// calls it on every way out, including an exception, and it allocates nothing:
// running out of memory is one of the ways to get there.
//
// Every rename and removal is of an entry that was, a moment before, still the
// inode this attempt judged or created. That is as far as the attempt can
// vouch for what it touches. Something that changes private state without the
// locks can still win the moment in between; the locks are what keep that from
// happening, not this class.
class Replacement {
 public:
  // state is the game's private state directory, open for as long as this
  // object lives. history is the entry under the store's name that was judged.
  Replacement(int state, const struct stat& history) : state_(state), history_(history) {}
  ~Replacement() {
    revert();
  }
  Replacement(const Replacement&) = delete;
  Replacement& operator=(const Replacement&) = delete;

  // Writes the empty store: files created exclusively, in a directory that was
  // seen empty.
  absl::Status stage(const StitchingExperimentStore& store) {
    std::string index;
    HM_ASSIGN_OR_RETURN(index, index_text(store, {}));
    const std::string owner = owner_text(store.game_directory);
    // A name that is not valid text does not survive being written to YAML.
    // The store published here would be rejected by the next open, and by the
    // one after it, each keeping another empty history aside.
    if (parse_owner(owner).game_directory != store.game_directory.generic_string())
      return absl::FailedPreconditionError(
          "the name of the game directory cannot be recorded in an experiment store, so no store can be opened "
          "for it until the directory is renamed");
    for (int attempt = 0; attempt < 16 && staged_name_.empty(); ++attempt) {
      std::string name = kStagedPrefix + std::to_string(::getpid()) + "-" + std::to_string(attempt);
      // A name that is taken is someone else's, or an earlier attempt's.
      struct stat taken{};
      if (::fstatat(state_, name.c_str(), &taken, AT_SYMLINK_NOFOLLOW) == 0)
        continue;
      if (errno != ENOENT)
        return io_error("Cannot inspect the game's private state");
      staged_name_ = std::move(name);
    }
    if (staged_name_.empty())
      return absl::ResourceExhaustedError("Cannot name a new experiment history");
    // The name was free a moment ago, under locks that every cooperating
    // writer takes, and is remembered from here on: NFS can make the directory
    // and lose the reply, so whatever this call reports, a directory under the
    // name now is the one it made, and the way back looks for it.
    if (::mkdirat(state_, staged_name_.c_str(), 0700) != 0 && errno != EEXIST)
      return io_error("Cannot create a new experiment history");
    staged_.value = ::openat(state_, staged_name_.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (staged_.value < 0 || ::fstat(staged_.value, &staged_inode_) != 0)
      return io_error("Cannot open the new experiment history");
    bool occupied = false;
    HM_ASSIGN_OR_RETURN(occupied, has_entries(staged_.value));
    if (occupied) {
      // Not the directory made above: that one is empty. Leave this one alone.
      staged_name_.clear();
      return absl::AbortedError("The new experiment history was replaced while it was being written");
    }
    staged_open_ = true;
    HM_RETURN_IF_ERROR(create_file(staged_.value, "index.yaml", index, &index_));
    HM_RETURN_IF_ERROR(create_file(staged_.value, "owner.yaml", owner, &owner_));
    sessions_.attempted = true;
    if (::mkdirat(staged_.value, "sessions", 0700) != 0) {
      sessions_.attempted = errno != EEXIST;
      return io_error("Cannot create experiment sessions");
    }
    sessions_.known = ::fstatat(staged_.value, "sessions", &sessions_.inode, AT_SYMLINK_NOFOLLOW) == 0;
    return ::fsync(staged_.value) == 0 ? absl::OkStatus() : io_error("Cannot sync the new experiment history");
  }

  // Renames the history to a kept name, unread and unmodified. The name is
  // chosen first, so that the way back has nothing left to allocate.
  absl::Status set_aside() {
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
    ::gmtime_r(&now, &utc);
    std::array<char, 32> stamp{};
    std::strftime(stamp.data(), stamp.size(), "%Y%m%dT%H%M%SZ", &utc);
    for (int attempt = 0; attempt < 100 && kept_name_.empty(); ++attempt) {
      std::string candidate =
          std::string(kUnusablePrefix) + stamp.data() + (attempt ? "-" + std::to_string(attempt) : std::string());
      struct stat taken{};
      if (::fstatat(state_, candidate.c_str(), &taken, AT_SYMLINK_NOFOLLOW) == 0)
        continue;
      if (errno != ENOENT)
        return io_error("Cannot inspect the game's private state");
      kept_name_ = std::move(candidate);
    }
    if (kept_name_.empty())
      return absl::ResourceExhaustedError("Too many unusable experiment histories are kept for this game");
    // Only the entry that was judged.
    switch (named(state_, kStoreName, history_)) {
      case Named::kNo:
        return absl::AbortedError("The saved experiments changed while they were being set aside");
      case Named::kUnknown:
        return io_error("Cannot inspect the saved experiments");
      case Named::kYes:
        break;
    }
    aside_ = rename_to_free_name(state_, kStoreName, kept_name_.c_str(), history_);
    if (aside_ == Named::kYes)
      return absl::OkStatus();
    return io_error(
        aside_ == Named::kNo ? "Cannot set the saved experiments aside"
                             : "Cannot tell whether the saved experiments were set aside");
  }

  // Renames the staged store into place.
  absl::Status publish() {
    // Only the directory stage() made, not something put under its name since.
    switch (named(state_, staged_name_.c_str(), staged_inode_)) {
      case Named::kNo:
        return absl::AbortedError("The new experiment history was replaced before it could be published");
      case Named::kUnknown:
        return io_error("Cannot inspect the new experiment history");
      case Named::kYes:
        break;
    }
    if (injected_failure("publish")) {
      errno = EIO;
      return io_error("Cannot publish a new experiment history");
    }
    const Named published = rename_to_free_name(state_, staged_name_.c_str(), kStoreName, staged_inode_);
    published_ = published == Named::kYes;
    if (published_)
      return absl::OkStatus();
    return io_error(
        published == Named::kNo ? "Cannot publish a new experiment history"
                                : "Cannot tell whether a new experiment history was published");
  }

  // Once: what it leaves is what the accessors below describe.
  void revert() noexcept {
    if (settled_ || published_)
      return;
    settled_ = true;
    // Also when it is not known whether the history moved: if it did not, it
    // is found under the store's name and there is nothing to do.
    if (aside_ != Named::kNo) {
      if (rename_to_free_name(state_, kept_name_.c_str(), kStoreName, history_) == Named::kYes) {
        aside_ = Named::kNo;
        sync();
      } else {
        back_error_ = errno;
      }
    }
    unstage();
  }

  // Whether the history was set aside, or may have been, and is not known to
  // be back.
  bool aside() const {
    return aside_ != Named::kNo;
  }
  int back_error() const {
    return back_error_;
  }
  const std::string& kept_name() const {
    return kept_name_;
  }
  // After revert(): nonzero if putting things back could not be made durable.
  int sync_error() const {
    return sync_error_;
  }
  // After revert(): whether the staged store is still there, or may be.
  bool staged_left() const {
    return unstage_error_ != 0;
  }
  bool staged_unknown() const {
    return unstage_unknown_;
  }
  int unstage_error() const {
    return unstage_error_;
  }
  const std::string& staged_name() const {
    return staged_name_;
  }

 private:
  void sync() noexcept {
    if (::fsync(state_) != 0 && sync_error_ == 0)
      sync_error_ = errno;
  }

  // The staged directory was empty when it was opened, and under the locks
  // nothing else writes into it. An entry this attempt tried to make there is
  // therefore its own even where the result of the call, or a look at the
  // entry, was lost. Where the inode is known, it has to be that one still.
  void remove_created(const char* name, const StagedEntry& entry, int flags) noexcept {
    if (entry.attempted && (!entry.known || named(staged_.value, name, entry.inode) == Named::kYes))
      ::unlinkat(staged_.value, name, flags);
  }

  // Removing the staged directory failed. NFS can remove it and lose the
  // reply, so look again before saying that it is still there.
  void left(int error) noexcept {
    struct stat entry{};
    if (::fstatat(state_, staged_name_.c_str(), &entry, AT_SYMLINK_NOFOLLOW) == 0) {
      unstage_error_ = error;
    } else if (errno == ENOENT) {
      staged_name_.clear();
      sync();
    } else {
      unstage_error_ = error;
      unstage_unknown_ = true;
    }
  }

  void unstage() noexcept {
    if (staged_name_.empty())
      return;
    if (!staged_open_) {
      // Made, or perhaps made, but never seen empty. Removing it only works
      // while it is empty, and one that is not empty is not the directory that
      // was made.
      if (::unlinkat(state_, staged_name_.c_str(), AT_REMOVEDIR) == 0) {
        staged_name_.clear();
        sync();
      } else if (errno == ENOENT || errno == ENOTEMPTY || errno == EEXIST) {
        staged_name_.clear();
      } else {
        left(errno);
      }
      return;
    }
    switch (named(state_, staged_name_.c_str(), staged_inode_)) {
      case Named::kNo:
        // Gone, or the name is something else's now.
        staged_name_.clear();
        return;
      case Named::kUnknown:
        unstage_error_ = errno;
        unstage_unknown_ = true;
        return;
      case Named::kYes:
        break;
    }
    remove_created("index.yaml", index_, 0);
    remove_created("owner.yaml", owner_, 0);
    remove_created("sessions", sessions_, AT_REMOVEDIR);
    if (injected_failure("unstage")) {
      unstage_error_ = ENOTEMPTY;
      return;
    }
    // Once more that it is still this directory under the name; then the
    // removal, which fails, and is reported, if anything is left in it.
    switch (named(state_, staged_name_.c_str(), staged_inode_)) {
      case Named::kNo:
        staged_name_.clear();
        return;
      case Named::kUnknown:
        unstage_error_ = errno;
        unstage_unknown_ = true;
        return;
      case Named::kYes:
        break;
    }
    if (::unlinkat(state_, staged_name_.c_str(), AT_REMOVEDIR) != 0 && errno != ENOENT) {
      left(errno);
      return;
    }
    staged_name_.clear();
    sync();
  }

  const int state_;
  const struct stat history_;
  std::string staged_name_;
  Descriptor staged_;
  struct stat staged_inode_{};
  bool staged_open_{false};
  StagedEntry index_;
  StagedEntry owner_;
  StagedEntry sessions_;
  std::string kept_name_;
  // Whether the history is under kept_name_.
  Named aside_{Named::kNo};
  bool published_{false};
  bool settled_{false};
  int back_error_{0};
  int unstage_error_{0};
  bool unstage_unknown_{false};
  int sync_error_{0};
};

// The replacement stands but the open that would have refreshed the inventory
// is not going to happen. Bring it up to date now; any later refresh would too.
void resettle(const fs::path& game) noexcept {
  try {
    (void)hm::game_storage::RefreshManifest(game, "stitching-experiments");
  } catch (...) {
  }
}

// Called after the strict open rejected the saved history. Judges it again
// under the lock and, if the saved data itself is unusable, keeps it aside and
// starts an empty history; the caller then opens again. Returns `rejected`,
// with the reason, when the history has to stay as it is. *state is the private
// state directory all of this happened in. expected, where known, is the one
// the rejected open found at this path: recovery is for that game, not for one
// put in its place since, whose own next open will see to it.
absl::Status recover(
    const fs::path& game,
    const absl::Status& rejected,
    const struct stat* expected,
    StitchingExperimentStoreOpening* opening,
    struct stat* state) {
  // The history stays as it is. Say why, with the status of what stopped this.
  const auto deferred = [&](absl::StatusCode code, const std::string& why) {
    return absl::Status(code, std::string(rejected.message()) + ". It was left as it is: " + why);
  };
  // The owner marker is read against this spelling of the game's directory,
  // and everything is done through the private state directory pinned below.
  // The spelling has to be the canonical name of that very directory when its
  // history is judged. A game moved away, with a link to another put in its
  // place, would otherwise have the other game's sound history taken for one
  // saved somewhere else. This is looked at before admission touches anything
  // at the path, and again once the directory is pinned.
  const auto still_named = [&](const struct stat* pinned) -> absl::Status {
    std::error_code error;
    const fs::path canonical = fs::canonical(game, error);
    if (error)
      return absl::InternalError("Cannot resolve the game directory: " + error.message());
    struct stat current{};
    if (pinned != nullptr && ::lstat(hm::game_storage::StateDirectory(game).c_str(), &current) != 0)
      return io_error("Cannot inspect the game's private state");
    if (canonical != game ||
        (pinned != nullptr && (current.st_dev != pinned->st_dev || current.st_ino != pinned->st_ino)))
      return absl::AbortedError("The game was replaced while its saved experiments were being opened");
    return absl::OkStatus();
  };
  HM_RETURN_IF_ERROR(still_named(nullptr));
  const StitchingExperimentStore store{game / "_hockeymon" / kStoreName, game};
  const RecordedName recorded = look_up_recorded_name(store);
  // Nothing else may be using these experiments, including an operation this
  // process owns. The dialog thread must not wait long on a busy game, but
  // another dialog recovering the same history holds admission only briefly,
  // and afterwards there is nothing left to recover.
  auto admission = hm::game_operation::Mutation(game, /*wait=*/false);
  for (int attempt = 0; attempt < 20 && absl::IsUnavailable(admission.status()); ++attempt) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    admission = hm::game_operation::Mutation(game, /*wait=*/false);
  }
  // Still busy: whatever has the game may be recovering this very history, so
  // all this open can say is that it did not.
  if (absl::IsUnavailable(admission.status()))
    return absl::UnavailableError(
        std::string(rejected.message()) + ". This open did not try to recover them, because something else is using " +
        "the game: " + std::string(admission.status().message()));
  if (!admission.ok())
    return deferred(admission.status().code(), std::string(admission.status().message()));
  const auto owner = (*admission)->Read();
  if (!owner.ok())
    return owner.status();
  if (owner->has_value())
    return deferred(absl::StatusCode::kFailedPrecondition, (**owner).kind + " " + (**owner).id + " owns this game");

  // The store lock is taken on the private state directory admission was
  // taken on, or not at all: a game put at this path in between may be owned.
  auto locked = lock_store(store, /*create=*/false, /*advisory=*/false, admission->get());
  if (!locked.ok())
    return locked.status();
  StoreLock& lock = **locked;
  if (::fstat(lock.state.descriptor(), state) != 0)
    return io_error("Cannot inspect the game's private state");
  if (expected != nullptr && (state->st_dev != expected->st_dev || state->st_ino != expected->st_ino))
    return absl::AbortedError("The game was replaced while its saved experiments were being opened");
  HM_RETURN_IF_ERROR(still_named(state));
  // The inventory checks below take the inventory's lock under admission and
  // the store lock. If it is one file with either of them, which a restored
  // backup that hard-links identical files can produce, that would wait for
  // ever, on the dialog's thread.
  Descriptor inventory_lock;
  inventory_lock.value =
      ::openat(lock.state.descriptor(), ".manifest.lock", O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  if (inventory_lock.value < 0 && errno != ENOENT)
    return io_error("Cannot inspect the game inventory lock");
  if (inventory_lock.value >= 0) {
    bool aliased = false;
    HM_ASSIGN_OR_RETURN(aliased, (*admission)->LockedOn(inventory_lock.value));
    struct stat inventory{}, held{};
    if (::fstat(inventory_lock.value, &inventory) != 0 || ::fstat(lock.descriptor.value, &held) != 0)
      return io_error("Cannot inspect the game inventory lock");
    if (aliased || (inventory.st_dev == held.st_dev && inventory.st_ino == held.st_ino))
      return absl::FailedPreconditionError(
          ".manifest.lock in " + hm::game_storage::StateDirectory(game).string() +
          " is one file with .game-operation.lock or .stitching-experiments.lock. Delete them while nothing is " +
          "using the game; they are made again when needed");
  }
  struct stat entry{};
  if (::fstatat(lock.state.descriptor(), kStoreName, &entry, AT_SYMLINK_NOFOLLOW) != 0)
    return errno == ENOENT ? absl::OkStatus() : io_error("Cannot inspect the saved experiments");
  absl::Status problem;
  if (S_ISDIR(entry.st_mode)) {
    auto directory = open_owned_directory(lock.state, kStoreName, "experiment store");
    if (!directory.ok())
      return absl::IsNotFound(directory.status()) ? absl::OkStatus() : directory.status();
    lock.directory = std::move(*directory);
    // What is judged is what is opened here, so that is what is set aside.
    if (::fstat(lock.directory.descriptor(), &entry) != 0)
      return io_error("Cannot inspect the saved experiments");
    try {
      problem = judge(lock, store, recorded);
    } catch (const std::bad_alloc&) {
      // Running out of memory or failing a system call says nothing about the
      // saved data.
      return absl::ResourceExhaustedError("Not enough memory to read the saved experiments");
    } catch (const std::system_error& error) {
      return absl::InternalError(std::string("Cannot read the saved experiments: ") + error.what());
    } catch (const std::exception& error) {
      problem = absl::InvalidArgumentError(std::string("they do not validate: ") + error.what());
    }
  } else {
    // A link or a file under the store's name can never be opened as a store.
    problem = absl::InvalidArgumentError(store.directory.string() + " is not a directory");
  }
  if (problem.ok())
    return absl::OkStatus();
  if (!history_unusable(problem))
    return problem;
  // The open that follows refreshes the game inventory, which rejects a FIFO,
  // socket or device anywhere in private state and has its own size limits. If
  // it could not be refreshed now, moving the history aside would not give the
  // dialog a store either, so leave everything where it is and say why.
  const auto inventory = hm::game_storage::CheckManifest(game, "stitching-experiments");
  if (!inventory.ok())
    return deferred(inventory.code(), std::string(inventory.message()));

  const fs::path state_directory = hm::game_storage::StateDirectory(game);
  Replacement replacement(lock.state.descriptor(), entry);
  // What the caller is told when the replacement does not happen: the reason,
  // and by path whatever could not be put back or removed.
  const auto reverted = [&](absl::StatusCode code, const std::string& why) {
    replacement.revert();
    absl::Status status = deferred(code, why);
    if (replacement.aside())
      status = absl::InternalError(
          std::string(rejected.message()) + ". " + why +
          ". The saved experiments could not be put back and may now be in " +
          (state_directory / replacement.kept_name()).string() + ": " + std::strerror(replacement.back_error()));
    if (replacement.staged_left())
      status = absl::Status(
          status.code(),
          std::string(status.message()) + ". The unfinished new history " +
              (state_directory / replacement.staged_name()).string() +
              (replacement.staged_unknown() ? " may have been left behind: " : " was left behind: ") +
              std::strerror(replacement.unstage_error()));
    if (replacement.sync_error() != 0)
      status = absl::Status(
          status.code(),
          std::string(status.message()) +
              ". Putting things back could not be made durable: " + std::strerror(replacement.sync_error()));
    return status;
  };
  auto step = replacement.stage(store);
  if (step.ok())
    step = replacement.set_aside();
  if (!step.ok())
    return reverted(step.code(), std::string(step.message()));
  // The kept name lengthens every path under the history, and the new store
  // adds entries. The check lists the staged store under the name it is about
  // to get, so it is of exactly what the open will find, with whatever the
  // inventory already records for those paths. An inventory that refuses that
  // would fail the open and every other operation on the game, so the history
  // goes back where it was. Nothing is published by the check: the inventory
  // never describes the game as it is between the two renames.
  if (injected_failure("inventory"))
    throw std::bad_alloc();
  step = hm::game_storage::CheckManifest(game, "stitching-experiments", replacement.staged_name(), kStoreName);
  if (!step.ok())
    return reverted(
        step.code(),
        "the game inventory does not accept a kept copy beside a new history: " + std::string(step.message()));
  // What the caller is told on success is put together before the new store is
  // published, so that nothing after that point can fail for want of memory.
  fs::path kept = state_directory / replacement.kept_name();
  std::string notice = "The saved stitching experiments could not be used: " + std::string(problem.message()) +
      ". They were kept in " + kept.string() +
      ", which nothing deletes automatically, and a new, empty history was started.";
  step = replacement.publish();
  if (!step.ok())
    return reverted(step.code(), std::string(step.message()));
  // Done. The caller has the notice from here on, whatever follows.
  opening->notice = std::move(notice);
  opening->kept = std::move(kept);
  // One sync for both renames. Whichever of them a crash keeps, the history is
  // under one of its two names and there is at most one store.
  if (::fsync(lock.state.descriptor()) != 0)
    return io_error("That could not be made durable");
  return absl::OkStatus();
}

} // namespace

absl::StatusOr<StitchingExperimentStore> OpenStitchingExperimentStore(const fs::path& game_directory) {
  try {
    const auto game = fs::canonical(game_directory);
    require(fs::is_directory(game), "Experiment game is not a directory");
    const fs::path directory = game / "_hockeymon" / kStoreName;
    StitchingExperimentStore store{directory, game};
    auto lock = acquire(store, false, true);
    if (!lock.ok())
      return lock.status();
    struct stat owner{};
    if (::fstatat((*lock)->directory.descriptor(), "owner.yaml", &owner, AT_SYMLINK_NOFOLLOW) != 0) {
      if (errno != ENOENT)
        return io_error("Cannot inspect experiment owner");
      // Never adopt an existing unrelated or interrupted directory as empty.
      for (const auto& entry : fs::directory_iterator((*lock)->directory.path()))
        require(entry.path().filename() == ".lock", "Experiment store has data but no valid ownership marker");
      HM_RETURN_IF_ERROR(write_index(**lock, store, {}));
      HM_RETURN_IF_ERROR(write_owner(**lock, game));
    } else {
      std::string text;
      HM_ASSIGN_OR_RETURN(
          text,
          hm::stitching::read_bounded_regular_file_no_follow(
              (*lock)->directory.path() / "owner.yaml", kMaximumOwnerBytes, "experiment store owner"));
      const auto marker = YAML::Load(text);
      keys(marker, {"version", "game_directory", "discard_pending"});
      require(
          uint_value(marker["version"]) == 1 &&
              string_value(marker["game_directory"], kMaximumOwnerBytes) == game.generic_string(),
          "Experiment store belongs to another game or schema");
      store.discard_pending = marker["discard_pending"].as<bool>(false);
      if (store.discard_pending)
        return store;
      auto index = read_index(**lock, store);
      if (!index.ok())
        return index.status();
    }
    HM_RETURN_IF_ERROR(make_private_directory(directory / "sessions"));
    HM_RETURN_IF_ERROR(hm::game_storage::RefreshManifest(store.game_directory, "stitching-experiments"));
    return store;
  } catch (const std::exception& error) {
    return invalid_catalog(error);
  }
}

absl::StatusOr<StitchingExperimentStoreOpening> OpenOrRecoverStitchingExperimentStore(const fs::path& game_directory) {
  StitchingExperimentStoreOpening opening;
  // The caller's path is resolved once. The first open, recovery and the open
  // after it all use that one directory, whatever a link in the path names
  // later.
  fs::path game;
  // The private state directory recovery worked in.
  struct stat recovered{};
  // The private state directory under a path, as itself: the strict open does
  // not follow a link there, so one is not the directory that was recovered.
  const auto still_recovered = [&](const fs::path& path) -> absl::Status {
    struct stat current{};
    if (::lstat(hm::game_storage::StateDirectory(path).c_str(), &current) != 0)
      return io_error("Cannot inspect the game's private state");
    return current.st_dev == recovered.st_dev && current.st_ino == recovered.st_ino
        ? absl::OkStatus()
        : absl::AbortedError("The game was replaced while its saved experiments were being opened");
  };
  // What went wrong after recovery, behind what recovery did. By then the
  // history is kept and the new store published, and the open that would have
  // refreshed the game inventory is not going to happen. Refresh it here, if
  // the path still names the game that was recovered.
  const auto after_recovery = [&](absl::StatusCode code, const std::string& what) {
    if (opening.notice.empty())
      return absl::Status(code, what);
    if (still_recovered(game).ok())
      resettle(game);
    return absl::Status(code, opening.notice + " " + what);
  };
  try {
    try {
      game = fs::canonical(game_directory);
    } catch (const std::exception& error) {
      // As the strict open reports a game it cannot resolve.
      return invalid_catalog(error);
    }
    // The private state directory that is at the path now, which is the one
    // the open below is about to look at. A new game has none yet.
    struct stat found{};
    const bool found_known = ::lstat(hm::game_storage::StateDirectory(game).c_str(), &found) == 0;
    if (!found_known && errno != ENOENT)
      return io_error("Cannot inspect the game's private state");
    auto opened = OpenStitchingExperimentStore(game);
    // These codes can mean saved data the strict open will never accept. recover
    // decides that for itself and changes nothing unless it finds such data.
    if (absl::IsInvalidArgument(opened.status()) || absl::IsNotFound(opened.status()) ||
        absl::IsFailedPrecondition(opened.status())) {
      const auto done = recover(game, opened.status(), found_known ? &found : nullptr, &opening, &recovered);
      if (!done.ok())
        return after_recovery(done.code(), std::string(done.message()));
      // Recovery worked in one directory, through descriptors. The open that
      // follows goes by path and creates a store where there is none, and the
      // caller goes on using the path it gave. Both must still name that
      // directory: a link to the game can be pointed elsewhere, and a game put
      // in another's place, at any moment.
      for (const auto& path : {game, game_directory}) {
        const auto same = still_recovered(path);
        if (!same.ok())
          return after_recovery(same.code(), std::string(same.message()));
      }
      opened = OpenStitchingExperimentStore(game);
      if (!opened.ok() && !opening.notice.empty())
        return after_recovery(
            opened.status().code(), "The new history then failed to open: " + std::string(opened.status().message()));
    }
    if (!opened.ok())
      return opened.status();
    opening.store = *opened;
    auto unusable = unusable_histories(opening.store.game_directory);
    if (!unusable.ok())
      return after_recovery(unusable.status().code(), std::string(unusable.status().message()));
    opening.unusable = std::move(*unusable);
    return opening;
  } catch (const std::bad_alloc&) {
    // What recovery had not finished it has undone on the way out. What it
    // finished is in the notice, if there is memory to say so.
    try {
      return after_recovery(
          absl::StatusCode::kResourceExhausted, "Not enough memory to open the saved stitching experiments");
    } catch (...) {
      return absl::Status(absl::StatusCode::kResourceExhausted, "");
    }
  } catch (const std::system_error& error) {
    return after_recovery(
        absl::StatusCode::kInternal, std::string("Cannot open the saved stitching experiments: ") + error.what());
  } catch (const std::exception& error) {
    return after_recovery(
        absl::StatusCode::kInvalidArgument, "Invalid saved stitching experiments: " + std::string(error.what()));
  }
}

absl::StatusOr<StitchingExperimentCatalog> LoadStitchingExperimentStore(
    const StitchingExperimentStore& store,
    bool advisory) {
  try {
    auto lock = acquire(store, /*validate_owner=*/true, /*create=*/false, /*allow_pending_discard=*/false, advisory);
    if (!lock.ok())
      return lock.status();
    Index index;
    HM_ASSIGN_OR_RETURN(index, read_index(**lock, store, advisory));
    return std::move(index.catalog);
  } catch (const std::exception& error) {
    return invalid_catalog(error);
  }
}

absl::Status RecordStitchingExperimentPreview(
    const StitchingExperimentStore& store,
    StoredStitchingExperiment& experiment,
    int64_t process_session_id,
    const std::string& process_token,
    bool stopped) {
  try {
    auto admission = hm::game_operation::Mutation(store.game_directory);
    if (!admission.ok())
      return admission.status();
    const auto owner = (*admission)->Read();
    if (!owner.ok())
      return owner.status();
    require(
        owner->has_value() && (**owner).kind == "experiment" && !(**owner).cancel_requested,
        "Completed workflow preview requires the local experiment supervisor");
    auto lock = acquire(store);
    if (!lock.ok())
      return lock.status();
    Index index;
    HM_ASSIGN_OR_RETURN(index, read_index(**lock, store));
    auto found = std::find_if(index.catalog.experiments.begin(), index.catalog.experiments.end(), [&](const auto& row) {
      return row.workspace.game_directory == experiment.workspace.game_directory;
    });
    if (found == index.catalog.experiments.end() || found->revision != experiment.revision ||
        found->revision == std::numeric_limits<uint64_t>::max() ||
        found->workspace.invalidation_id != experiment.workspace.invalidation_id)
      return absl::AbortedError("Saved experiment changed before preview ownership update");
    require(
        !found->workflow_id.empty() && !found->workflow_active && found->state == "complete" &&
            found->result_workspace && !found->artifact_generation_id.empty(),
        "Only a completed retired workflow result may be previewed locally");
    require(
        process_session_id >= 0 && process_session_id <= std::numeric_limits<int>::max() && !process_token.empty() &&
            process_token.size() <= 160 && process_token.find('\0') == std::string::npos,
        "Invalid local preview process identity");
    if (stopped) {
      require(
          found->process_session_id == process_session_id && found->process_token == process_token,
          "Preview ownership changed before shutdown reconciliation");
      found->process_session_id = 0;
      found->process_token.clear();
    } else {
      require(
          found->process_token.empty() ||
              (found->process_token == process_token &&
               (found->process_session_id == 0 || found->process_session_id == process_session_id)),
          "Another local preview already owns this completed result");
      found->process_session_id = process_session_id;
      found->process_token = process_token;
    }
    // Deliberately start from the stored record. A preview caller cannot replace
    // scientific state, adopted paths, workflow binding, failure or selections.
    ++found->revision;
    validate_record(store, *found);
    HM_RETURN_IF_ERROR(write_index(**lock, store, index));
    experiment = *found;
    return absl::OkStatus();
  } catch (const std::exception& error) {
    return invalid_catalog(error);
  }
}

absl::Status MarkStitchingExperimentProcessStopped(
    const StitchingExperimentStore& store,
    StoredStitchingExperiment& experiment,
    const std::string& failure) {
  try {
    auto admission = hm::game_operation::Mutation(store.game_directory);
    if (!admission.ok())
      return admission.status();
    auto lock = acquire(store);
    if (!lock.ok())
      return lock.status();
    Index index;
    HM_ASSIGN_OR_RETURN(index, read_index(**lock, store));
    const auto found =
        std::find_if(index.catalog.experiments.begin(), index.catalog.experiments.end(), [&](const auto& record) {
          return record.workspace.game_directory == experiment.workspace.game_directory;
        });
    if (found == index.catalog.experiments.end() || found->revision != experiment.revision ||
        found->revision == std::numeric_limits<uint64_t>::max() ||
        found->workspace.invalidation_id != experiment.workspace.invalidation_id ||
        found->process_session_id != experiment.process_session_id || found->process_token != experiment.process_token)
      return absl::AbortedError("Saved experiment process ownership changed before shutdown reconciliation");
    require(
        found->workflow_id.empty() && experiment.workflow_id.empty(),
        "Remote workflow ownership cannot be retired using local PID proof");
    // Process death is independent of calibration validity. Never require a
    // readable config merely to make an explicitly discarded cache removable.
    found->state = found->state == "complete" ? "complete" : "failed";
    found->process_session_id = 0;
    found->process_token.clear();
    found->failure = failure;
    ++found->revision;
    validate_record(store, *found);
    HM_RETURN_IF_ERROR(write_index(**lock, store, index));
    experiment = *found;
    return absl::OkStatus();
  } catch (const std::exception& error) {
    return invalid_catalog(error);
  }
}

absl::Status SaveStitchingExperiment(
    const StitchingExperimentStore& store,
    StoredStitchingExperiment& experiment,
    bool publish_selection,
    const std::string& authoritative_main_fingerprint) {
  try {
    auto admission = hm::game_operation::Mutation(store.game_directory);
    if (!admission.ok())
      return admission.status();
    validate_record(store, experiment);
    auto lock = acquire(store);
    if (!lock.ok())
      return lock.status();
    Index index;
    HM_ASSIGN_OR_RETURN(index, read_index(**lock, store));
    YAML::Node config;
    HM_ASSIGN_OR_RETURN(
        config, validate_workspace_config(**lock, store, ResolvedStitchingExperimentWorkspace(experiment)));
    if (!experiment.selection_fingerprint.empty()) {
      hm::stitching::PlayerFrameSelectionPlan plan;
      HM_ASSIGN_OR_RETURN(plan, selected_plan(config));
      require(
          plan.fingerprint == experiment.selection_fingerprint &&
              plan.selected.size() == static_cast<size_t>(experiment.workspace.settings.frame_count) &&
              plan_anchor(plan) == anchor(experiment.workspace.settings),
          "Saved experiment selection does not match its owned config");
    }
    const auto key = path_key(store, experiment.workspace.game_directory);
    for (const auto& dependency : {experiment.baseline_workspace_key, experiment.selection_owner_workspace_key}) {
      require(
          dependency.empty() || dependency == key ||
              std::any_of(
                  index.catalog.experiments.begin(),
                  index.catalog.experiments.end(),
                  [&](const auto& record) { return path_key(store, record.workspace.game_directory) == dependency; }),
          "Experiment dependency was not durably saved");
    }
    auto found =
        std::find_if(index.catalog.experiments.begin(), index.catalog.experiments.end(), [&](const auto& value) {
          return value.workspace.game_directory == experiment.workspace.game_directory;
        });
    const uint64_t previous = found == index.catalog.experiments.end() ? 0 : found->revision;
    if (previous != experiment.revision || previous == std::numeric_limits<uint64_t>::max())
      return absl::AbortedError("Saved experiment changed in another dialog; reload it before updating");
    if (found != index.catalog.experiments.end()) {
      require(
          found->workspace.invalidation_id == experiment.workspace.invalidation_id &&
              same_settings(found->workspace.settings, experiment.workspace.settings) &&
              found->sequence == experiment.sequence && found->baseline_sequence == experiment.baseline_sequence &&
              found->selection_owner_sequence == experiment.selection_owner_sequence &&
              found->baseline_workspace_key == experiment.baseline_workspace_key &&
              found->selection_owner_workspace_key == experiment.selection_owner_workspace_key &&
              found->saved_selection_fingerprint == experiment.saved_selection_fingerprint &&
              found->source_config_revision == experiment.source_config_revision &&
              found->scan_duration_seconds == experiment.scan_duration_seconds,
          "An experiment row cannot change its owner or solve settings");
      require(
          found->selection_fingerprint.empty() || found->selection_fingerprint == experiment.selection_fingerprint,
          "A frozen experiment row cannot replace or remove its selected frames");
    }
    if (!experiment.workflow_id.empty()) {
      const auto owner = (*admission)->Read();
      if (!owner.ok())
        return owner.status();
      require(
          owner->has_value() && (**owner).kind == "workflow" && (**owner).id == experiment.workflow_id &&
              (**owner).workflow_directory == experiment.workflow_directory,
          "Only the durable workflow supervisor may update its experiment row");
      require(
          !experiment.workflow_active || !(**owner).cancel_requested,
          "Cancelled workflows cannot bind or adopt experiment results");
    }
    if (found != index.catalog.experiments.end() && !found->workflow_id.empty()) {
      require(
          found->workflow_id == experiment.workflow_id && found->workflow_directory == experiment.workflow_directory,
          "Experiment workflow ownership cannot be replaced");
      if (found->result_workspace)
        require(
            experiment.result_workspace && found->result_attempt_id == experiment.result_attempt_id &&
                found->result_workspace->game_directory == experiment.result_workspace->game_directory &&
                found->result_workspace->invalidation_id == experiment.result_workspace->invalidation_id,
            "An adopted experiment result cannot be replaced");
    }
    if (found != index.catalog.experiments.end() && found->selection_workspace)
      require(
          experiment.selection_workspace && found->selection_attempt_id == experiment.selection_attempt_id &&
              found->selection_workspace->game_directory == experiment.selection_workspace->game_directory &&
              found->selection_workspace->invalidation_id == experiment.selection_workspace->invalidation_id,
          "Adopted selected frames cannot be replaced");
    bool main_authority = false;
    if (publish_selection) {
      require(
          !experiment.selection_fingerprint.empty() && experiment.state != "running" && experiment.state != "scan" &&
              experiment.state != "quarantined" && experiment.state != "queued",
          "Only a stopped frozen selection may become a count's owner");
      if (!authoritative_main_fingerprint.empty()) {
        require(
            authoritative_main_fingerprint == experiment.selection_fingerprint,
            "The requested main authority does not match the experiment selection");
        // A queued solve owns its frozen inputs even if main changes before it
        // finishes. A different main count leaves this count available, but a
        // newer same-count default/reservation must never be overwritten.
        publish_selection = false;
        const auto main = read_config(store.game_directory / "_hockeymon/config.yaml");
        if (main.ok()) {
          const auto plan = selected_plan(*main);
          const int count = experiment.workspace.settings.frame_count;
          const auto latest = std::find_if(
              index.catalog.experiments.rbegin(), index.catalog.experiments.rend(), [&](const auto& record) {
                return record.workspace.settings.frame_count == count && !record.saved_selection_fingerprint.empty() &&
                    record.saved_selection_fingerprint == record.selection_fingerprint;
              });
          const bool latest_snapshot = found == index.catalog.experiments.end() ||
              latest == index.catalog.experiments.rend() ||
              latest->selection_fingerprint == experiment.selection_fingerprint;
          main_authority = plan.ok() && plan->fingerprint == authoritative_main_fingerprint &&
              plan->selected.size() == static_cast<size_t>(count);
          publish_selection = main_authority ||
              (plan.ok() && plan->selected.size() != static_cast<size_t>(count) && latest_snapshot &&
               !index.catalog.selected_by_count.count(count) && !index.reservations.count(count));
        }
      }
    }
    if (publish_selection) {
      const int count = experiment.workspace.settings.frame_count;
      const auto selected = index.catalog.selected_by_count.find(count);
      if (selected != index.catalog.selected_by_count.end()) {
        const auto old =
            std::find_if(index.catalog.experiments.begin(), index.catalog.experiments.end(), [&](const auto& value) {
              return path_key(store, value.workspace.game_directory) == selected->second;
            });
        if (old->selection_fingerprint != experiment.selection_fingerprint && !main_authority)
          return absl::FailedPreconditionError("This frame count already has a different saved selection");
      }
      const auto reserved = index.reservations.find(count);
      if (reserved != index.reservations.end()) {
        if (reserved->second.key != key && !main_authority)
          return absl::FailedPreconditionError("Another experiment owns this count's unfinished selection");
        if (reserved->second.key == key) {
          require(
              reserved->second.anchor_ns == anchor(experiment.workspace.settings) &&
                  reserved->second.token == experiment.reservation_token,
              "Reserved selection reference or owner token changed");
          index.reservations.erase(reserved);
        }
      }
      index.catalog.selected_by_count[count] = key;
    }
    auto updated = experiment;
    updated.revision = previous + 1;
    if (found == index.catalog.experiments.end()) {
      if (index.catalog.experiments.size() >= kMaximumStoredStitchingExperiments)
        return absl::ResourceExhaustedError("Experiment history is full; no retained rows were removed");
      for (const auto& other : index.catalog.experiments) {
        require(
            other.workspace.root != experiment.workspace.root || other.sequence != experiment.sequence,
            "Another experiment already owns this session sequence");
      }
      index.catalog.experiments.push_back(updated);
    } else {
      *found = updated;
    }
    HM_RETURN_IF_ERROR(write_index(**lock, store, index));
    experiment.revision = updated.revision;
    return absl::OkStatus();
  } catch (const std::exception& error) {
    return invalid_catalog(error);
  }
}

absl::StatusOr<std::optional<StoredStitchingExperiment>> ReserveStitchingExperimentFrameCount(
    const StitchingExperimentStore& store,
    int frame_count,
    int64_t anchor_ns,
    const StitchingExperimentWorkspace& owner_workspace,
    const std::string& reservation_token) {
  try {
    auto admission = hm::game_operation::Mutation(store.game_directory);
    if (!admission.ok())
      return admission.status();
    require(
        frame_count > 0 && frame_count <= static_cast<int>(hm::stitching::kPlayerFrameMaximumPairs) &&
            owner_workspace.settings.frame_count == frame_count && anchor(owner_workspace.settings) == anchor_ns,
        "Count reservation does not match its workspace/reference");
    require(
        !reservation_token.empty() && reservation_token.size() <= 160 &&
            reservation_token.find('\0') == std::string::npos,
        "Invalid count reservation token");
    auto lock = acquire(store);
    if (!lock.ok())
      return lock.status();
    Index index;
    HM_ASSIGN_OR_RETURN(index, read_index(**lock, store));
    auto config = validate_workspace_config(**lock, store, owner_workspace);
    if (!config.ok())
      return config.status();
    const auto selected = index.catalog.selected_by_count.find(frame_count);
    const auto retained = index.catalog.retained_by_count.find(frame_count);
    const std::string selected_key = selected != index.catalog.selected_by_count.end() ? selected->second
        : retained != index.catalog.retained_by_count.end()                            ? retained->second
                                                                                       : std::string();
    // Recheck at Start under the same lock as reservation creation. A dialog
    // may have queued its scan before another saved this count's exact inputs.
    // Existing reservations already suppress the derived retained fallback.
    if (!selected_key.empty()) {
      const auto found =
          std::find_if(index.catalog.experiments.begin(), index.catalog.experiments.end(), [&](const auto& value) {
            return path_key(store, value.workspace.game_directory) == selected_key;
          });
      if (found->state == "quarantined" || found->state == "running" || found->state == "scan")
        return absl::FailedPreconditionError("Saved selected-frame owner has unconfirmed process ownership");
      if (anchor(found->workspace.settings) != anchor_ns)
        return absl::FailedPreconditionError("This frame count already fixes a different reference time");
      auto owner_config = validate_workspace_config(**lock, store, ResolvedStitchingExperimentWorkspace(*found));
      if (!owner_config.ok())
        return owner_config.status();
      hm::stitching::PlayerFrameSelectionPlan plan;
      HM_ASSIGN_OR_RETURN(plan, selected_plan(*owner_config));
      require(
          plan.fingerprint == found->selection_fingerprint && plan_anchor(plan) == anchor_ns,
          "The cached count's frozen plan changed");
      return std::optional<StoredStitchingExperiment>(*found);
    }
    const std::string key = path_key(store, owner_workspace.game_directory);
    const auto existing = index.reservations.find(frame_count);
    if (existing != index.reservations.end()) {
      if (existing->second.anchor_ns != anchor_ns || existing->second.key != key ||
          existing->second.token != reservation_token)
        return absl::FailedPreconditionError("This frame count is reserved by another unfinished selection");
      return std::nullopt;
    }
    index.reservations[frame_count] = Reservation{anchor_ns, key, reservation_token};
    HM_RETURN_IF_ERROR(write_index(**lock, store, index));
    return std::nullopt;
  } catch (const std::exception& error) {
    return invalid_catalog(error);
  }
}

absl::Status ReleaseStitchingExperimentFrameCount(
    const StitchingExperimentStore& store,
    int frame_count,
    const StitchingExperimentWorkspace& owner_workspace,
    const std::string& reservation_token) {
  try {
    auto admission = hm::game_operation::Mutation(store.game_directory);
    if (!admission.ok())
      return admission.status();
    auto lock = acquire(store);
    if (!lock.ok())
      return lock.status();
    Index index;
    HM_ASSIGN_OR_RETURN(index, read_index(**lock, store));
    const auto found = index.reservations.find(frame_count);
    if (found == index.reservations.end())
      return absl::OkStatus();
    if (found->second.key != path_key(store, owner_workspace.game_directory) ||
        found->second.token != reservation_token)
      return absl::FailedPreconditionError("Cannot release another experiment's frame-count reservation");
    index.reservations.erase(found);
    return write_index(**lock, store, index);
  } catch (const std::exception& error) {
    return invalid_catalog(error);
  }
}

absl::Status DiscardStitchingExperimentStore(const StitchingExperimentStore& store) {
  try {
    auto admission = hm::game_operation::Mutation(store.game_directory);
    if (!admission.ok())
      return admission.status();
    auto lock = acquire(store, true, false, true);
    if (!lock.ok())
      return lock.status();
    if (!(*lock)->discard_pending) {
      Index index;
      HM_ASSIGN_OR_RETURN(index, read_index(**lock, store));
      for (const auto& record : index.catalog.experiments) {
        if (record.state == "running" || record.state == "scan" || record.state == "quarantined" ||
            record.process_session_id != 0 || !record.process_token.empty() || record.workflow_active)
          return absl::FailedPreconditionError(
              "Confirm every experiment runner has stopped before discarding its retained data");
      }
      // Commit the explicit discard decision before any payload is removed.
      // The retained owner marker allows retries even after index.yaml or a
      // referenced workspace has gone; normal operations cannot revive it.
      YAML::Node marker;
      marker["version"] = 1;
      marker["game_directory"] = store.game_directory.generic_string();
      marker["discard_pending"] = true;
      HM_RETURN_IF_ERROR(atomic_write(**lock, "owner.yaml", YAML::Dump(marker) + '\n'));
    }
    auto parent = hm::stitching::PinnedDirectory::Open(
        hm::game_storage::StateDirectory(store.game_directory), "experiment game state");
    if (!parent.ok())
      return parent.status();
    const auto removed =
        hm::stitching::remove_pinned_directory(*parent, "stitching-experiments", (*lock)->directory, "owner.yaml");
    return removed.ok()
        ? hm::game_storage::RefreshManifest(store.game_directory, "stitching-experiments")
        : absl::InternalError(
              "Experiment discard started but file cleanup is incomplete. Use Discard results again to finish: " +
              removed.ToString());
  } catch (const std::exception& error) {
    return invalid_catalog(error);
  }
}

absl::Status RemoveStitchingExperiments(
    const StitchingExperimentStore& store,
    const std::vector<std::string>& workspace_keys,
    bool allow_completed) {
  try {
    auto admission = hm::game_operation::Mutation(store.game_directory);
    if (!admission.ok())
      return admission.status();
    require(
        !workspace_keys.empty() && workspace_keys.size() <= kMaximumStoredStitchingExperiments,
        "Experiment removal requires a bounded set of rows");
    std::set<std::string> removed;
    for (const auto& key : workspace_keys) {
      (void)key_path(store, key);
      require(removed.insert(key).second, "Experiment removal contains duplicate rows");
    }
    auto lock = acquire(store);
    if (!lock.ok())
      return lock.status();
    Index index;
    HM_ASSIGN_OR_RETURN(index, read_index(**lock, store));
    std::vector<StoredStitchingExperiment> records;
    std::set<std::string> stopped_owners;
    for (const auto& record : index.catalog.experiments) {
      const auto key = path_key(store, record.workspace.game_directory);
      if (!removed.count(key))
        continue;
      require(
          (record.state == "queued" || record.state == "failed" || record.state == "frozen" ||
           record.state == "complete") &&
              record.process_session_id == 0 && record.process_token.empty() && !record.workflow_active,
          "Only stopped experiments may be removed individually");
      require(
          record.state != "complete" || allow_completed,
          "An experiment has completed. Reload the results and confirm removal before deleting them");
      auto config = validate_workspace_config(**lock, store, record.workspace);
      if (!config.ok())
        return config.status();
      records.push_back(record);
      if (record.state != "queued")
        stopped_owners.insert(key);
    }
    require(records.size() == removed.size(), "An experiment row changed or disappeared before removal");
    for (const auto& [count, key] : index.catalog.selected_by_count) {
      (void)count;
      require(!removed.count(key) || stopped_owners.count(key), "Cannot remove a queued owner of retained frames");
    }
    for (const auto& [count, reservation] : index.reservations) {
      (void)count;
      require(
          !removed.count(reservation.key) || stopped_owners.count(reservation.key),
          "Release the unfinished count reservation before removing its queued owner");
    }
    for (const auto& survivor : index.catalog.experiments) {
      if (removed.count(path_key(store, survivor.workspace.game_directory)))
        continue;
      require(
          !removed.count(survivor.baseline_workspace_key) && !removed.count(survivor.selection_owner_workspace_key),
          "Remove dependent experiments before their input owner");
      for (const auto& record : records) {
        if (survivor.workspace.root != record.workspace.root)
          continue;
        require(
            survivor.baseline_sequence != record.sequence && survivor.selection_owner_sequence != record.sequence,
            "Remove dependent experiments before their session-local input owner");
      }
    }
    struct Removal {
      hm::stitching::PinnedDirectory parent;
      hm::stitching::PinnedDirectory candidate;
      std::string name;
    };
    std::vector<Removal> removals;
    for (const auto& record : records) {
      auto candidate = open_workspace(**lock, store, record.workspace.game_directory);
      if (!candidate.ok())
        return candidate.status();
      auto parent = hm::stitching::PinnedDirectory::Open(record.workspace.root, "experiment session");
      if (!parent.ok())
        return parent.status();
      removals.push_back({std::move(*parent), std::move(*candidate), record.workspace.game_id});
    }
    auto& experiments = index.catalog.experiments;
    for (auto it = index.catalog.selected_by_count.begin(); it != index.catalog.selected_by_count.end();) {
      if (stopped_owners.count(it->second))
        it = index.catalog.selected_by_count.erase(it);
      else
        ++it;
    }
    for (auto it = index.reservations.begin(); it != index.reservations.end();) {
      if (stopped_owners.count(it->second.key))
        it = index.reservations.erase(it);
      else
        ++it;
    }
    experiments.erase(
        std::remove_if(
            experiments.begin(),
            experiments.end(),
            [&](const auto& record) { return removed.count(path_key(store, record.workspace.game_directory)); }),
        experiments.end());
    HM_RETURN_IF_ERROR(write_index(**lock, store, index));
    for (const auto& removal : removals) {
      const auto status = hm::stitching::remove_pinned_directory(
          removal.parent, removal.name, removal.candidate, "_hockeymon/config.yaml");
      if (!status.ok())
        return absl::InternalError(
            "Experiment records were removed from history, but private files remain in " + store.directory.string() +
            ". Reload the saved rows; use Discard results or remove the leftover files manually: " + status.ToString());
    }
    return hm::game_storage::RefreshManifest(store.game_directory, "stitching-experiments");
  } catch (const std::exception& error) {
    return invalid_catalog(error);
  }
}
