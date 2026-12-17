#include "hstream/src/libs/stitching/AutoInputLens.h"

#include <algorithm>
#include <cctype>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/stitching/Orientation.h"

namespace hm::stitching {
namespace {
YAML::Node child(const YAML::Node& node, const char* key) {
  if (!node || !node.IsMap())
    return YAML::Node();
  const auto value = node[key];
  return value ? value : YAML::Node();
}
std::vector<std::filesystem::path> paths(const YAML::Node& node, const std::filesystem::path& game) {
  std::vector<std::filesystem::path> result;
  if (!node || node.IsNull())
    return result;
  if (!node.IsSequence())
    throw std::runtime_error("Source playlist must be a sequence");
  for (const auto& item : node) {
    if (!item.IsScalar())
      throw std::runtime_error("Source playlist must contain paths");
    std::filesystem::path path(item.as<std::string>());
    result.push_back(path.is_absolute() ? path : game / path);
  }
  return result;
}
} // namespace
bool HasManualInputLensOverrides(const YAML::Node& config) {
  const auto stitching = child(config, "stitching");
  const auto fov = child(stitching, "camera_fov");
  const auto lens = child(stitching, "input_lens");
  for (const char* key : {"horizontal_fov", "vertical_fov"}) {
    const auto value = child(fov, key);
    if (value && !value.IsNull())
      return true;
  }
  for (const char* key : {"projection", "optimization", "distortion", "center_offset"}) {
    const auto value = child(lens, key);
    if (value && !value.IsNull())
      return true;
  }
  return false;
}

void PreserveLegacyInputLensSelection(YAML::Node& effective, const YAML::Node& layer) {
  const auto stitching = child(layer, "stitching");
  const auto selected = child(stitching, "camera_config");
  const auto automation = child(stitching, "camera_automation");
  if (selected && selected.IsScalar()) {
    if (!child(stitching, "input_cameras").IsMap())
      effective["stitching"]["input_cameras"] = YAML::Node(YAML::NodeType::Map);
    // A higher-layer selector replaces inherited policies, just as it does in
    // the CLI. Explicit independent choices in this layer still take priority.
    for (const char* key : {"fov", "lens"})
      if (!child(automation, key).IsScalar())
        effective["stitching"]["camera_automation"][key] = YAML::Node(YAML::NodeType::Null);
    return;
  }
  if (!HasManualInputLensOverrides(layer))
    return;
  const auto camera = read_stitch_camera_selection(effective);
  if (!camera.ok())
    return;
  auto manual = *camera;
  const bool independent = camera->auto_fov.has_value() || camera->auto_lens.has_value();
  if (!independent && camera->configuration == "auto") {
    manual.configuration = "manual"; // Existing configs retain their historical meaning.
  } else {
    const auto fov = child(stitching, "camera_fov"), lens = child(stitching, "input_lens");
    if (!child(automation, "fov").IsScalar() &&
        (child(fov, "horizontal_fov").IsScalar() || child(fov, "vertical_fov").IsScalar()))
      manual.auto_fov = false;
    if (!child(automation, "lens").IsScalar())
      for (const char* key : {"projection", "optimization", "distortion", "center_offset"}) {
        const auto value = child(lens, key);
        if (value && !value.IsNull())
          manual.auto_lens = false;
      }
  }
  if (!child(stitching, "input_cameras").IsMap()) {
    const auto fov = child(stitching, "camera_fov"), lens = child(stitching, "input_lens");
    for (auto& [source, value] : manual.input_cameras) {
      if (child(fov, "horizontal_fov").IsScalar())
        value.horizontal_fov = manual.horizontal_fov;
      if (child(fov, "vertical_fov").IsScalar())
        value.vertical_fov = manual.vertical_fov;
      const auto updated = ReadStitchInputLens(lens, value.input_lens);
      if (updated.ok())
        value.input_lens = *updated;
    }
  }
  write_stitch_camera_selection(effective, manual);
}

static AutoInputLensResult read_auto_input_lens_for_game(
    const std::filesystem::path& game,
    const YAML::Node& config,
    const StitchCameraSelection& selection,
    bool force_video_discovery,
    bool live_sources) {
  AutoInputLensResult result{selection, ""};
  result.fov_message = "Manual / selected profile (MP4 import off)";
  result.lens_message = "Manual / selected profile (MP4 import off)";
  result.recording_message = "Not checked: automatic camera settings are off.";
  try {
    const auto stitching = child(config, "stitching");
    auto selected_roles = child(child(config, "hstream_ui"), "video_roles");
    if (!child(selected_roles, "center").IsSequence())
      selected_roles.reset(child(child(config, "game"), "videos"));
    if (!paths(child(selected_roles, "center"), game).empty() && paths(child(selected_roles, "left"), game).empty() &&
        paths(child(selected_roles, "right"), game).empty()) {
      result.camera.input_cameras.clear();
      result.panorama = true;
      result.recording_message = "Panorama input: source-camera optics are not applied.";
      return result;
    }
    const auto frozen = child(stitching, "auto_input_lens_frozen");
    const bool frozen_default = frozen && frozen.IsScalar() && frozen.as<bool>();
    if (frozen_default && !selection.input_cameras.empty()) {
      for (auto& [source, camera] : result.camera.input_cameras)
        camera.frozen = true;
      result.message = "Auto: using the saved experiment optics snapshot.";
      result.fov_message = "Saved experiment snapshot";
      result.lens_message = "Saved experiment snapshot";
      result.recording_message = "Not checked: using saved experiment values, without rereading the MP4 files.";
      return result;
    }
    auto fallback = selection;
    std::string profile_name = selection.configuration;
    const auto profiles = read_stitch_camera_configurations(config);
    if (!profiles.ok())
      throw std::runtime_error(profiles.status().ToString());
    for (const auto& profile : *profiles)
      if (!frozen_default && profile.id == selection.configuration) {
        profile_name = profile.display_name;
        if (selection.automatic_fov()) {
          fallback.horizontal_fov = profile.horizontal_fov;
          fallback.vertical_fov = profile.vertical_fov;
        }
        if (selection.automatic_lens())
          fallback.input_lens = profile.input_lens;
      }
    result.camera = fallback;
    result.camera.input_cameras.clear();
    const std::string baseline_source = "Fallback defaults: " + profile_name + " (not from MP4)";
    if (selection.automatic_fov())
      result.fov_message = baseline_source;
    if (selection.automatic_lens())
      result.lens_message = baseline_source;
    if (live_sources) {
      result.message =
          "Auto unavailable: live cameras have no original-video lens metadata. Using baseline defaults for automatic components.";
      result.recording_message = "Unavailable: live cameras have no original MP4 recording metadata.";
      if (selection.automatic_fov())
        result.fov_message = result.message;
      if (selection.automatic_lens())
        result.lens_message = result.message;
      return result;
    }
    const auto roles = child(child(config, "hstream_ui"), "video_roles");
    auto left = paths(child(roles, "left"), game), right = paths(child(roles, "right"), game);
    if (frozen_default) {
      if (left.empty())
        left = paths(child(child(child(config, "game"), "videos"), "left"), game);
      if (right.empty())
        right = paths(child(child(child(config, "game"), "videos"), "right"), game);
    }
    if (!left.empty() && !right.empty()) {
      return ResolveAutoInputLensForCameras(left, right, fallback, *profiles, true, game, frozen_default);
    }
    auto discovered = get_available_videos(game.string(), false, &config);
    if (!discovered.ok()) {
      if (!left.empty() || !right.empty())
        return ResolveAutoInputLensForCameras(left, right, fallback, *profiles, true, game, frozen_default);
      throw std::runtime_error(discovered.status().ToString());
    }
    if (discovered->count("stitched") && left.empty() && right.empty()) {
      result.camera.input_cameras.clear();
      result.panorama = true;
      result.recording_message = "Panorama input: source-camera optics are not applied.";
      return result;
    }
    const bool explicit_roles = !left.empty() || !right.empty();
    const bool cam_dirs = std::any_of(discovered->begin(), discovered->end(), [](const auto& v) {
      std::string key = v.first;
      std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return std::tolower(c); });
      return key.rfind("cam", 0) == 0;
    });
    if (!explicit_roles && !cam_dirs && !force_video_discovery) {
      const auto videos = child(child(config, "game"), "videos");
      left = paths(child(videos, "left"), game);
      right = paths(child(videos, "right"), game);
    }
    auto append = [&](const VideoChapter& chapters, std::vector<std::filesystem::path>& target) {
      for (const auto& [_, path] : chapters)
        target.emplace_back(path);
    };
    if (!left.empty() || !right.empty() || discovered->count("left") || discovered->count("right")) {
      if (left.empty() && discovered->count("left"))
        append(discovered->at("left"), left);
      if (right.empty() && discovered->count("right"))
        append(discovered->at("right"), right);
    } else {
      size_t cameras = 0;
      for (const auto& [key, chapters] : *discovered) {
        if (key == "stitched" || chapters.empty())
          continue;
        append(chapters, cameras == 0 ? left : right);
        ++cameras;
      }
      if (cameras > 2)
        throw std::runtime_error("Camera optics support at most two source cameras");
      if (cameras == 0)
        return result;
      // Discovery groups chapters before orientation is known. Preserve those
      // groups and identify choices by filename instead of guessing Left/Right.
      return ResolveAutoInputLensForCameras(left, right, fallback, *profiles, false, game, frozen_default);
    }
    return ResolveAutoInputLensForCameras(left, right, fallback, *profiles, true, game, frozen_default);
  } catch (const std::exception& error) {
    result.message = "Auto unavailable: " + std::string(error.what()) + ". Using baseline defaults.";
    result.recording_message = "Not read: " + std::string(error.what());
    if (selection.automatic_fov())
      result.fov_message = result.message;
    if (selection.automatic_lens())
      result.lens_message = result.message;
    return result;
  }
}
AutoInputLensResult ReadAutoInputLensForGame(
    const std::filesystem::path& game,
    const YAML::Node& config,
    const StitchCameraSelection& selection,
    bool force_video_discovery,
    bool live_sources) {
  auto result = read_auto_input_lens_for_game(game, config, selection, force_video_discovery, live_sources);
  if (!result.camera.input_cameras.empty()) {
    std::ostringstream description;
    description << "Each source camera uses its own optics.\n" << std::setprecision(10);
    size_t index = 0;
    for (const auto& [source, values] : result.camera.input_cameras) {
      auto& metadata = result.source_metadata[source];
      if (metadata.message.empty()) {
        metadata.message = result.message;
        metadata.fov_message = result.fov_message;
        metadata.lens_message = result.lens_message;
        metadata.recording_message = result.recording_message;
        metadata.role = "auto";
        for (const char* role : {"left", "right"}) {
          auto selected = paths(child(child(child(config, "hstream_ui"), "video_roles"), role), game);
          if (selected.empty())
            selected = paths(child(child(child(config, "game"), "videos"), role), game);
          if (!selected.empty() && stitch_input_camera_key(game, selected.front()) == source)
            metadata.role = role;
        }
      }
      // Saved orientation can label a discovered source only when it names this
      // exact chapter. It never changes the source-bound prescription.
      if (metadata.role == "auto" && !force_video_discovery) {
        for (const char* role : {"left", "right"}) {
          const auto chapters = paths(child(child(child(config, "game"), "videos"), role), game);
          if (!chapters.empty() && stitch_input_camera_key(game, chapters.front()) == source)
            metadata.role = role;
        }
      }
      description << "Camera " << ++index << " (" << source << "): horizontal FOV " << values.horizontal_fov
                  << "°, vertical FOV " << values.vertical_fov << "°.\n"
                  << values.input_lens.projection << "; " << values.input_lens.optimization << " correction. "
                  << "Distortion a/b/c: " << values.input_lens.distortion[0] << ", " << values.input_lens.distortion[1]
                  << ", " << values.input_lens.distortion[2]
                  << ". Center X/Y: " << values.input_lens.center_offset[0] * 100 << "%, "
                  << values.input_lens.center_offset[1] * 100 << "%.\n";
    }
    result.camera_details = description.str();
  }
  return result;
}
absl::Status ResolveCalibrationCamera(
    const std::filesystem::path& game,
    YAML::Node& effective,
    const hm::config::LeafRanks& ranks,
    bool force_video_discovery,
    bool live_sources) {
  stitching::StitchCameraSelection camera;
  HM_ASSIGN_OR_RETURN(camera, stitching::read_stitch_camera_selection(effective));
  auto rank = [&](const char* key) {
    const auto value = get_node(effective, key);
    const auto found = ranks.find(key);
    return value.has_value() && !value->IsNull() && found != ranks.end() ? found->second : -1;
  };
  const int fov_rank = std::max(rank("stitching.camera_fov.horizontal_fov"), rank("stitching.camera_fov.vertical_fov"));
  const int lens_rank = std::max(
      {rank("stitching.input_lens.projection"),
       rank("stitching.input_lens.optimization"),
       rank("stitching.input_lens.distortion"),
       rank("stitching.input_lens.center_offset")});
  const int camera_rank = rank("stitching.camera_config");
  const int auto_fov_rank = rank("stitching.camera_automation.fov"),
            auto_lens_rank = rank("stitching.camera_automation.lens");
  if (auto_fov_rank >= 0 && camera_rank > auto_fov_rank)
    camera.auto_fov = camera.configuration == "auto";
  if (auto_lens_rank >= 0 && camera_rank > auto_lens_rank)
    camera.auto_lens = camera.configuration == "auto";
  if (auto_fov_rank < 0 && auto_lens_rank < 0 && camera.configuration == "auto" &&
      (std::max(fov_rank, lens_rank) > camera_rank || std::max(fov_rank, lens_rank) >= 3)) {
    camera.configuration = "manual"; // Preserve older explicit optics.
    camera.auto_fov = false;
    camera.auto_lens = false;
  } else {
    if (fov_rank > auto_fov_rank && (fov_rank > camera_rank || fov_rank >= 3))
      camera.auto_fov = false;
    if (lens_rank > auto_lens_rank && (lens_rank > camera_rank || lens_rank >= 3))
      camera.auto_lens = false;
  }
  const int input_cameras_rank = rank("stitching.input_cameras");
  if (camera_rank > input_cameras_rank)
    camera.input_cameras.clear();
  for (auto& [source, values] : camera.input_cameras) {
    if (rank("stitching.camera_fov.horizontal_fov") > input_cameras_rank)
      values.horizontal_fov = camera.horizontal_fov;
    if (rank("stitching.camera_fov.vertical_fov") > input_cameras_rank)
      values.vertical_fov = camera.vertical_fov;
    YAML::Node lens;
    for (const char* key : {"projection", "optimization", "distortion", "center_offset"}) {
      const auto path = std::string("stitching.input_lens.") + key;
      if (rank(path.c_str()) > input_cameras_rank)
        lens[key] = YAML::Clone(effective["stitching"]["input_lens"][key]);
    }
    HM_ASSIGN_OR_RETURN(values.input_lens, stitching::ReadStitchInputLens(lens, values.input_lens));
  }
  // Re-selecting an automatic source explicitly releases an older snapshot.
  const int auto_rank = std::max(
      {camera_rank, camera.automatic_fov() ? auto_fov_rank : -1, camera.automatic_lens() ? auto_lens_rank : -1});
  if ((camera.automatic_fov() || camera.automatic_lens()) && auto_rank > rank("stitching.auto_input_lens_frozen"))
    effective["stitching"]["auto_input_lens_frozen"] = false;
  const auto optics = ReadAutoInputLensForGame(game, effective, camera, force_video_discovery, live_sources);
  write_stitch_camera_selection(effective, optics.camera);
  if (!optics.message.empty())
    std::cerr << optics.message << '\n';
  return absl::OkStatus();
}
} // namespace hm::stitching
