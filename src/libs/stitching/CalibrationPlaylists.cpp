#include "hstream/src/libs/stitching/CalibrationPlaylists.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <future>
#include <iostream>
#include <optional>
#include <regex>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/RunAhead.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/common/StepTiming.h"
#include "hstream/src/libs/stitching/CalibrationModels.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/SourceIdentity.h"
#include "hstream/src/libs/stitching/Synchronization.h"

namespace hm::stitching {
namespace fs = std::filesystem;
namespace {
bool is_cam_video_key(const std::string& key) {
  static const std::regex cam_pattern(R"(cam[0-9]+)", std::regex::icase);
  return std::regex_match(key, cam_pattern);
}

// The record of what the given Left and Right playlists would be inferred and
// synchronized from, with the starts, flips and method the configuration has,
// and of the frame offsets given, Left then Right.
absl::StatusOr<SourceIdentity> current_source_identity(
    const YAML::Node& config,
    const fs::path& game_dir,
    const std::vector<std::string>& left,
    const std::vector<std::string>& right,
    const std::string& rink_model,
    const std::array<double, 2>& frame_offsets) {
  try {
    CameraSourceStarts starts;
    HM_ASSIGN_OR_RETURN(
        starts, ReadCameraSourceStarts(get_node(config, "stitching.input_start_times").value_or(YAML::Node())));
    CameraFrameFlips flips;
    HM_ASSIGN_OR_RETURN(
        flips, ReadCameraFrameFlips(get_node(config, "stitching.input_cameras").value_or(YAML::Node())));
    const auto method = get_node(config, "stitching.sync_method");
    if (!method.has_value() || !method->IsScalar())
      return absl::InvalidArgumentError("stitching.sync_method is not set");
    return CurrentSourceIdentity(
        game_dir, left, right, starts, flips, method->as<std::string>(), rink_model, frame_offsets);
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Cannot read the game's source identity inputs: " + std::string(error.what()));
  }
}

// Saved frame offsets, Left then Right, as they read back; nothing unless both are numbers.
std::optional<std::array<double, 2>> read_frame_offsets(const YAML::Node& offsets) {
  try {
    return std::array<double, 2>{offsets["left"].as<double>(), offsets["right"].as<double>()};
  } catch (const YAML::Exception&) {
    return std::nullopt;
  }
}

// One playlist for each camera found in the game. A pre-stitched recording is
// not a camera.
std::vector<std::vector<std::string>> camera_playlists(const VideosDict& discovered) {
  std::vector<std::vector<std::string>> cameras;
  for (const auto& [camera, chapters] : discovered) {
    if (camera == "stitched")
      continue;
    auto& playlist = cameras.emplace_back();
    for (const auto& [number, file] : chapters)
      playlist.push_back(file);
  }
  return cameras;
}

// The name a record gives the rink model. The model store names the model by
// its content hash, so that name stands for the model. A model a developer
// names in HM_RINK_ONNX_MODEL is called whatever its file is called, and a
// start that cannot find the model cannot name it: neither has a name here,
// which means no record, and roles that are inferred as before.
std::string recorded_rink_model() {
  const char* named_by_hand = std::getenv("HM_RINK_ONNX_MODEL");
  if (named_by_hand && *named_by_hand)
    return {};
  const auto file = rink_model_path();
  return file.ok() ? file->filename().string() : std::string();
}

} // namespace

bool saved_camera_roles_are_current(
    const YAML::Node& config,
    const ExplicitStitchingVideoSelection& selection,
    const VideosDict& discovered,
    const fs::path& game_dir,
    const std::string& rink_model) {
  // Only generated roles are inferred, and only an inference leaves a record.
  if (selection.ui_roles_are_authoritative || selection.left.empty() || selection.right.empty() ||
      discovered.count("left") || discovered.count("right") || rink_model.empty())
    return false;
  const auto saved = ParseSourceIdentity(get_node(config, "game.stitching.source_identity").value_or(YAML::Node()));
  if (!saved.has_value())
    return false;
  // A camera that gained or lost a chapter, or a third camera, is another set of sources.
  if (!SameCameraPlaylists(game_dir, camera_playlists(discovered), selection.left, selection.right))
    return false;
  // The record vouches for the offsets it holds and for no others: offsets
  // that another writer saved are not the recorded synchronization's. A game
  // without both offsets, after a cleanup that removed them, has none to
  // differ: its roles are kept and gather_stitching_videos synchronizes again.
  const bool has_offsets = has_node(config, "game.stitching.frame_offsets.left", /*non_null=*/true) &&
      has_node(config, "game.stitching.frame_offsets.right", /*non_null=*/true);
  const auto offsets = has_offsets
      ? read_frame_offsets(get_node(config, "game.stitching.frame_offsets").value_or(YAML::Node()))
      : std::optional<std::array<double, 2>>(saved->frame_offsets);
  if (!offsets)
    return false;
  const auto current = current_source_identity(config, game_dir, selection.left, selection.right, rink_model, *offsets);
  return current.ok() && *current == *saved;
}

bool generated_camera_roles_expired(
    const YAML::Node& config,
    const ExplicitStitchingVideoSelection& selection,
    const VideosDict& discovered,
    const fs::path& game_dir,
    const std::string& rink_model) {
  // The record is read only for roles that would expire: its answer costs a
  // stat() of every chapter.
  return refresh_generated_camera_roles(config, selection, discovered) &&
      !saved_camera_roles_are_current(config, selection, discovered, game_dir, rink_model);
}

YAML::Node ensure_game_frame_offsets_node(YAML::Node& config) {
  std::optional<YAML::Node> game_offsets = get_node(config, "game.stitching.frame_offsets");
  if (!game_offsets.has_value() || !game_offsets->IsMap()) {
    std::optional<YAML::Node> legacy_offsets = get_node(config, "stitching.frame_offsets");
    config["game"]["stitching"]["frame_offsets"] =
        legacy_offsets.has_value() && legacy_offsets->IsMap() ? *legacy_offsets : YAML::Node(YAML::NodeType::Map);
  }
  return config["game"]["stitching"]["frame_offsets"];
}

absl::Status ImportCalibrationOrientation(
    const fs::path& game_dir,
    const std::string& generation,
    YAML::Node& effective,
    YAML::Node& saved_game) {
  const fs::path config_path = hm::game_storage::StatePath(game_dir, "config.yaml");
  auto saved = load_game_config_file(config_path);
  if (!saved.ok())
    return saved.status();
  if (!saved->has_value())
    return absl::NotFoundError("Missing camera orientation config: " + config_path.string());
  HM_RETURN_IF_ERROR(validate_stitching_generation_owner(**saved, generation));

  std::vector<std::string> left;
  std::vector<std::string> right;
  try {
    const YAML::Node& persisted = **saved;
    left = persisted["game"]["videos"]["left"].as<std::vector<std::string>>();
    right = persisted["game"]["videos"]["right"].as<std::vector<std::string>>();
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Invalid camera orientation in " + config_path.string() + ": " + error.what());
  }
  if (left.empty() || right.empty())
    return absl::InvalidArgumentError("Both camera orientations need at least one chapter in " + config_path.string());

  // Orientation publishes only these assignments. Re-overlaying the entire game
  // here would undo CLI overrides and already-materialized runtime paths, notably
  // ds-playtracker.config-file, whose saved relative path cannot reach the plugin.
  effective["game"]["videos"]["left"] = left;
  effective["game"]["videos"]["right"] = right;
  saved_game["game"]["videos"]["left"] = left;
  saved_game["game"]["videos"]["right"] = right;
  return absl::OkStatus();
}

absl::Status GatherCalibrationPlaylists(
    const fs::path& game_dir,
    bool force,
    const CalibrationPlaylistConfig& context,
    std::vector<std::string>& left_files,
    std::vector<std::string>& right_files,
    YAML::Node& offsets) {
  if (context.cancelled && context.cancelled())
    return absl::CancelledError("Camera preparation cancelled");
  SynchronizationMethod sync_method;
  std::string sync_method_name;
  try {
    const auto method = get_node(context.effective, "stitching.sync_method");
    if (!method || !method->IsScalar())
      return absl::InvalidArgumentError("stitching.sync_method is not set");
    sync_method_name = method->as<std::string>();
    HM_ASSIGN_OR_RETURN(sync_method, parse_synchronization_method(sync_method_name));
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Invalid stitching.sync_method: " + std::string(error.what()));
  }
  const auto saved_chapters = [&](const char* path) {
    if (!context.require_pending)
      return std::vector<std::string>{};
    const auto entries = get_node(context.saved, path);
    return entries && entries->IsSequence() ? entries->as<std::vector<std::string>>() : std::vector<std::string>{};
  };
  const auto original_left = saved_chapters("game.videos.left");
  const auto original_right = saved_chapters("game.videos.right");
  const bool frozen = context.require_pending && has_node(context.saved, "stitching.calibration_frame_selection", true);
  auto explicit_selection = select_explicit_stitching_videos(context.effective, force && !frozen);
  if (!explicit_selection.error.empty())
    return absl::InvalidArgumentError(explicit_selection.error);
  if (frozen && (explicit_selection.left.empty() || explicit_selection.right.empty()))
    return absl::FailedPreconditionError("Selected calibration frames require their saved camera playlists");
  if (context.require_pending && explicit_selection.left_is_explicit && explicit_selection.right_is_explicit) {
    // A launch may supply its ordered playlists without changing the UI roles.
    // Only assignments actually loaded from the game can be expired as old inference.
    if (frozen || original_left != explicit_selection.left || original_right != explicit_selection.right)
      explicit_selection.ui_roles_are_authoritative = true;
  }
  left_files = explicit_selection.left;
  right_files = explicit_selection.right;
  bool explicit_left = explicit_selection.left_is_explicit;
  bool explicit_right = explicit_selection.right_is_explicit;
  hm::ScopedStepTimer roles_timer("startup", "roles", explicit_left || explicit_right ? "explicit" : "reused");

  CameraSourceStarts source_starts;
  HM_ASSIGN_OR_RETURN(
      source_starts,
      ReadCameraSourceStarts(get_node(context.effective, "stitching.input_start_times").value_or(YAML::Node())));
  VideosDict videos;
  HM_ASSIGN_OR_RETURN(videos, get_available_videos(game_dir, false, &context.effective));
  const bool has_cam_auto =
      std::any_of(videos.begin(), videos.end(), [](const auto& item) { return is_cam_video_key(item.first); });
  // Roles the operator chose are explicit. Saved ones that a start keeps are reused.
  if (!explicit_selection.ui_roles_are_authoritative && explicit_left && explicit_right)
    roles_timer.set_detail("reused");
  const std::string rink_model = recorded_rink_model();
  bool roles_inferred = false;
  // Generated roles expire when the frames they were inferred from may have
  // changed. A record that still describes these sources says they did not.
  if (generated_camera_roles_expired(context.effective, explicit_selection, videos, game_dir, rink_model)) {
    std::cerr << "Redetecting generated Left/Right assignments from the Auto camera recordings" << std::endl;
    left_files.clear();
    right_files.clear();
    explicit_left = false;
    explicit_right = false;
    remove_yaml_key_path(context.effective, {"game", "videos", "left"});
    remove_yaml_key_path(context.effective, {"game", "videos", "right"});
    if (!context.launch_frame_offsets) {
      remove_yaml_key_path(context.effective, {"game", "stitching", "frame_offsets"});
      remove_yaml_key_path(context.effective, {"stitching", "frame_offsets"});
    }
    // The record vouched for the roles and offsets being dropped.
    remove_yaml_key_path(context.effective, {"game", "stitching", "source_identity"});
    bool private_changed = remove_yaml_key_path(context.saved, {"game", "videos", "left"});
    private_changed = remove_yaml_key_path(context.saved, {"game", "videos", "right"}) || private_changed;
    private_changed = remove_yaml_key_path(context.saved, {"game", "stitching", "frame_offsets"}) || private_changed;
    private_changed = remove_yaml_key_path(context.saved, {"stitching", "frame_offsets"}) || private_changed;
    private_changed = remove_yaml_key_path(context.saved, {"game", "stitching", "source_identity"}) || private_changed;
    if (private_changed) {
      auto spp_status = context.persist();
      if (!spp_status.ok()) {
        if (!context.generation.empty())
          return spp_status;
        std::cerr << "Warnings: failed to save private config: " << spp_status << std::endl;
      }
    }
  }

  HM_RETURN_IF_ERROR(validate_mixed_explicit_auto_playlists(
      explicit_left,
      explicit_right,
      videos.count("left") ? videos.at("left").size() : 0,
      videos.count("right") ? videos.at("right").size() : 0));

  auto append_chapters = [](const VideoChapter& chapters, std::vector<std::string>& files) {
    for (const auto& item : chapters) {
      files.emplace_back(item.second);
    }
  };

  if ((explicit_left || explicit_right) && left_files.empty() && videos.count("left")) {
    // Preserve the complete independently segmented camera playlist. The lossless mux pairs decoded sequence numbers,
    // not physical filenames, after both playlists have been constructed.
    append_chapters(videos.at("left"), left_files);
  }
  if ((explicit_left || explicit_right) && right_files.empty() && videos.count("right")) {
    append_chapters(videos.at("right"), right_files);
  }

  if ((explicit_left || explicit_right) && (left_files.empty() || right_files.empty())) {
    if (has_cam_auto && !videos.count("left") && !videos.count("right")) {
      return absl::InvalidArgumentError(
          "Mixed explicit/Auto video selection cannot infer Left/Right sides from camN Auto video sets. Select both Left and Right explicitly, or use Auto for all video sets.");
    }
    return absl::InvalidArgumentError(
        "Mixed explicit/Auto video selection could not resolve both sides. Select both Left and Right explicitly, or use Auto for all video sets.");
  }

  const auto chapter_warning = !left_files.empty() && !right_files.empty()
      ? ValidateCameraChapters({{"left", left_files}, {"right", right_files}})
      : ValidateDiscoveredCameraChapters(videos);
  if (!chapter_warning.ok())
    std::cerr << "Warning: " << chapter_warning.message() << " Continuing with the selected inputs.\n";

  if ((explicit_left || explicit_right) && !left_files.empty() && !right_files.empty()) {
    context.saved["game"]["videos"]["left"] = left_files;
    context.saved["game"]["videos"]["right"] = right_files;
    auto spp_status = context.persist();
    if (!spp_status.ok()) {
      if (!context.generation.empty())
        return spp_status;
      std::cerr << "Warnings: failed to save private config: " << spp_status << std::endl;
    }
  }

  // What each recording is before the inference reads a frame of it.
  std::vector<SourceIdentityChapter> sources_read;
  // The cameras' audio for synchronization, read while their roles are inferred.
  SynchronizationAudioAhead audio_ahead;
  // Every chapter's track format, read meanwhile too.
  std::future<void> formats_ahead;
  if (left_files.empty() && right_files.empty() && !videos.count("left") && !videos.count("right")) {
    roles_timer.set_detail("inferred");
    // A record is the product of the inference that gave the saved roles.
    // Roles that expired lost theirs above. A game without saved roles and a
    // forced start come here with an earlier one and lose it now, so that
    // none is left beside roles it was not written for when this start
    // writes no record of its own.
    remove_yaml_key_path(context.effective, {"game", "stitching", "source_identity"});
    if (remove_yaml_key_path(context.saved, {"game", "stitching", "source_identity"})) {
      auto spp_status = context.persist();
      if (!spp_status.ok()) {
        if (!context.generation.empty())
          return spp_status;
        std::cerr << "Warnings: failed to save private config: " << spp_status << std::endl;
      }
    }
    const auto cameras = camera_playlists(videos);
    sources_read = BindSourceChapters(game_dir, cameras);
    // Read before anything is begun on a thread, like the save above: a map
    // that cannot be read ends the start with nothing of the cameras read.
    CameraFrameFlips flips;
    HM_ASSIGN_OR_RETURN(
        flips, ReadCameraFrameFlips(get_node(context.effective, "stitching.input_cameras").value_or(YAML::Node())));
    // Only a pair of cameras can be given roles, and only a pair is read
    // ahead of them: a folder of any other number of recordings fails at the
    // inference, and nothing more of it is read than the inference reads.
    const bool read_ahead = cameras.size() == 2;
    // Two cameras whose roles are inferred are synchronized next, unless the
    // game holds offsets for them. What audio synchronization reads of a
    // camera does not depend on its side, so both are read meanwhile.
    if (read_ahead && sync_method == SynchronizationMethod::kAudio &&
        (force || !has_node(context.effective, "game.stitching.frame_offsets.left", /*non_null=*/true) ||
         !has_node(context.effective, "game.stitching.frame_offsets.right", /*non_null=*/true))) {
      for (const auto& playlist : cameras) {
        std::vector<std::string> paths;
        for (const auto& file : playlist)
          paths.push_back((game_dir / file).string());
        audio_ahead.Begin(std::move(paths), CameraSourceStart(source_starts, game_dir, playlist.front()));
      }
    }
    if (read_ahead) {
      // The start reads every chapter's track format next, and a chapter read
      // once is remembered for the process (ReadCameraTrackFormat). Whatever a
      // chapter's read fails on is found again, and reported, by that pass.
      std::vector<std::string> chapters;
      for (const auto& playlist : cameras)
        for (const auto& file : playlist)
          chapters.push_back((game_dir / file).string());
      formats_ahead = hm::RunAhead([chapters = std::move(chapters)] {
        hm::ScopedStepTimer timer("startup", "source-format-ahead");
        for (const auto& chapter : chapters)
          (void)ReadCameraTrackFormat(chapter);
      });
    }
    YAML::Node* staged = context.require_pending ? &context.saved : nullptr;
    HM_RETURN_IF_ERROR(
        context.create_rink_inference ? configure_game_orientation(
                                            game_dir,
                                            context.create_rink_inference,
                                            context.generation,
                                            context.cancelled,
                                            source_starts,
                                            flips,
                                            &context.effective,
                                            context.require_pending,
                                            staged)
                                      : configure_orientation(
                                            game_dir,
                                            context.generation,
                                            context.cancelled,
                                            source_starts,
                                            flips,
                                            &context.effective,
                                            context.require_pending,
                                            staged));
    if (staged) {
      for (const char* side : {"left", "right"})
        context.effective["game"]["videos"][side] = YAML::Clone(context.saved["game"]["videos"][side]);
    } else {
      HM_RETURN_IF_ERROR(ImportCalibrationOrientation(game_dir, context.generation, context.effective, context.saved));
    }
    left_files = context.effective["game"]["videos"]["left"].as<std::vector<std::string>>();
    right_files = context.effective["game"]["videos"]["right"].as<std::vector<std::string>>();
    roles_inferred = true;
  }

  if (left_files.empty() && right_files.empty() && videos.count("left") && videos.count("right")) {
    roles_timer.set_detail("named");
    const VideoChapter& left_chapter = videos.at("left");
    const VideoChapter& right_chapter = videos.at("right");
    // Never intersect chapter-number keys here. Doing so drops whole files when camera chapter boundaries differ.
    append_chapters(left_chapter, left_files);
    append_chapters(right_chapter, right_files);
    if (!left_files.empty() && !right_files.empty()) {
      context.saved["game"]["videos"]["left"] = left_files;
      context.saved["game"]["videos"]["right"] = right_files;
      auto spp_status = context.persist();
      if (!spp_status.ok()) {
        if (!context.generation.empty())
          return spp_status;
        std::cerr << "Warnings: failed to save private config: " << spp_status << std::endl;
      }
    }
  }

  roles_timer.Stop();
  hm::ScopedStepTimer sync_timer("startup", "sync", "reused");
  if (!left_files.empty() && !right_files.empty()) {
    HM_RETURN_IF_ERROR(ValidateCameraSourceStarts(source_starts, game_dir, {left_files.front(), right_files.front()}));
    CameraSourceStarts synchronized_starts;
    HM_ASSIGN_OR_RETURN(
        synchronized_starts,
        ReadCameraSourceStarts(get_node(context.effective, "game.stitching.input_start_times").value_or(YAML::Node())));
    const bool playlists_changed =
        context.require_pending && (left_files != original_left || right_files != original_right);
    const bool resynchronize = playlists_changed || source_starts != synchronized_starts ||
        !has_node(context.effective, "game.stitching.frame_offsets.left", /*non_null=*/true) ||
        !has_node(context.effective, "game.stitching.frame_offsets.right", /*non_null=*/true);
    if (force || (!context.launch_frame_offsets && resynchronize)) {
      sync_timer.set_detail(sync_method_name);
      std::vector<std::string> left_paths, right_paths;
      for (const auto& file : left_files)
        left_paths.push_back((game_dir / file).string());
      for (const auto& file : right_files)
        right_paths.push_back((game_dir / file).string());
      if (context.cancelled && context.cancelled())
        return absl::CancelledError("Camera synchronization cancelled");
      Synchronization sync;
      HM_ASSIGN_OR_RETURN(
          sync,
          calculate_stitching_synchronization(
              left_paths,
              right_paths,
              {CameraSourceStart(source_starts, game_dir, left_files.front()),
               CameraSourceStart(source_starts, game_dir, right_files.front())},
              sync_method,
              &audio_ahead));
      if (context.cancelled && context.cancelled())
        return absl::CancelledError("Camera synchronization cancelled");
      context.saved["game"]["stitching"]["input_start_times"] = WriteCameraSourceStarts(source_starts);
      context.effective["game"]["stitching"]["input_start_times"] = WriteCameraSourceStarts(source_starts);
      offsets["left"] = std::to_string(sync.video1_frame_offset);
      offsets["right"] = std::to_string(sync.video2_frame_offset);
      // ensure_game_frame_offsets_node made the offsets a map in config_ only.
      // Saved offsets that are anything else, which only an edit by hand
      // leaves, are replaced here: yaml-cpp throws on a key of a scalar, and
      // nothing catches that before the process ends with the game claimed.
      YAML::Node private_stitching = context.saved["game"]["stitching"];
      if (!private_stitching["frame_offsets"].IsMap())
        private_stitching["frame_offsets"] = YAML::Node(YAML::NodeType::Map);
      private_stitching["frame_offsets"]["left"] = std::to_string(sync.video1_frame_offset);
      private_stitching["frame_offsets"]["right"] = std::to_string(sync.video2_frame_offset);
      // The offsets just saved, as their saved text reads back.
      const auto saved_offsets = read_frame_offsets(offsets);
      if (roles_inferred && !rink_model.empty() && saved_offsets) {
        // This start inferred the roles and synchronized the cameras. Record
        // from which sources, with those offsets, so that a later start whose
        // sources and offsets are the same keeps both. The record names the
        // files as they are now, so it is written only if they still are what
        // they were before the first frame was read.
        const auto identity =
            current_source_identity(context.effective, game_dir, left_files, right_files, rink_model, *saved_offsets);
        if (!identity.ok()) {
          std::cerr << "Camera roles will be inferred again next time: " << identity.status() << std::endl;
        } else if (!RecordedSourcesAre(game_dir, *identity, sources_read)) {
          std::cerr << "Camera roles will be inferred again next time: a recording changed while this start read it"
                    << std::endl;
        } else {
          const YAML::Node record = WriteSourceIdentity(*identity);
          context.saved["game"]["stitching"]["source_identity"] = record;
          context.effective["game"]["stitching"]["source_identity"] = YAML::Clone(record);
        }
      }
      auto spp_status = context.persist();
      if (!spp_status.ok()) {
        if (!context.generation.empty())
          return spp_status;
        std::cerr << "Warnings: failed to save private config: " << spp_status << std::endl;
      }
    } else if (context.launch_frame_offsets) {
      context.effective["game"]["stitching"]["input_start_times"] = WriteCameraSourceStarts(source_starts);
    }
    if (const auto identity = get_node(context.saved, "game.stitching.source_identity");
        context.require_pending && identity && !roles_inferred) {
      // Supplied offsets or playlists can replace a recorded inference. Never
      // leave its identity beside a pair that it did not synchronize.
      const auto record = ParseSourceIdentity(*identity);
      const auto pair = read_frame_offsets(offsets);
      if (record && pair) {
        const auto current =
            current_source_identity(context.effective, game_dir, left_files, right_files, record->rink_model, *pair);
        if (!current.ok() || !(*current == *record))
          remove_yaml_key_path(context.saved, {"game", "stitching", "source_identity"});
      } else {
        remove_yaml_key_path(context.saved, {"game", "stitching", "source_identity"});
      }
    }
  }
  return absl::OkStatus();
}

} // namespace hm::stitching
