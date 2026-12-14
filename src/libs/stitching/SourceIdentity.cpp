#include "hstream/src/libs/stitching/SourceIdentity.h"

#include <algorithm>
#include <charconv>

#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"

namespace hm::stitching {
namespace {
namespace fs = std::filesystem;

// Raised when the same recordings would give other roles or other offsets, so
// that records written before the change stop vouching for what the new code
// would not arrive at. The roles come from configure_game_orientation in
// Orientation.cpp: the frame it reads, how that frame is oriented, the rink
// mask RinkSegmentation makes of it and how that mask names a side. The
// offsets come from calculate_stitching_synchronization in
// ConfigureStitching.cpp, for each method.
constexpr int kVersion = 1;

std::string normalized(const std::string& path) {
  return fs::path(path).lexically_normal().generic_string();
}

fs::path absolute_chapter(const fs::path& game, const std::string& path) {
  return (game / path).lexically_normal();
}

absl::StatusOr<SourceIdentityCamera> current_camera(
    const fs::path& game,
    const std::vector<std::string>& playlist,
    const CameraSourceStarts& starts,
    const CameraFrameFlips& flips) {
  if (playlist.empty())
    return absl::InvalidArgumentError("A camera needs at least one chapter for its source identity");
  SourceIdentityCamera camera;
  for (const auto& path : playlist) {
    // The size and modification time a saved frame selection binds its sources
    // by. Its path is where the file is now; the record keeps the game's own.
    const auto bound = BindPlayerFrameSource(absolute_chapter(game, path));
    if (!bound.ok())
      return absl::NotFoundError("Camera chapter is not a nonempty regular recording: " + path);
    camera.chapters.push_back({normalized(path), bound->size, bound->modification_time_ns});
  }
  camera.start_seconds = CameraSourceStart(starts, game, playlist.front());
  HM_ASSIGN_OR_RETURN(camera.flip, SourceFrameFlip(flips, game, playlist));
  return camera;
}

// The shortest text that reads back as the same number: 1.062687 for an
// offset saved as "1.062687", where every digit of the double is
// 1.0626869999999999.
std::string shortest(double value) {
  char text[32];
  const auto end = std::to_chars(text, text + sizeof(text), value).ptr;
  return std::string(text, end);
}

YAML::Node write_camera(const SourceIdentityCamera& camera) {
  YAML::Node node(YAML::NodeType::Map);
  node["start"] = camera.start_seconds;
  node["flip_horizontal"] = camera.flip.horizontal;
  node["flip_vertical"] = camera.flip.vertical;
  YAML::Node chapters(YAML::NodeType::Sequence);
  for (const auto& chapter : camera.chapters) {
    YAML::Node entry(YAML::NodeType::Map);
    entry["path"] = chapter.path;
    entry["size"] = chapter.size;
    entry["mtime_ns"] = chapter.modification_time_ns;
    // One line a chapter. A saved game keeps the style of a sequence's
    // entries; it writes every map outside a sequence as a block.
    entry.SetStyle(YAML::EmitterStyle::Flow);
    chapters.push_back(entry);
  }
  node["chapters"] = chapters;
  return node;
}

SourceIdentityCamera parse_camera(const YAML::Node& node) {
  SourceIdentityCamera camera;
  camera.start_seconds = node["start"].as<double>();
  camera.flip.horizontal = node["flip_horizontal"].as<bool>();
  camera.flip.vertical = node["flip_vertical"].as<bool>();
  const auto chapters = node["chapters"];
  if (!chapters.IsSequence() || chapters.size() == 0)
    throw YAML::Exception(YAML::Mark::null_mark(), "source identity camera has no chapters");
  for (const auto& entry : chapters)
    camera.chapters.push_back(
        {normalized(entry["path"].as<std::string>()), entry["size"].as<uint64_t>(), entry["mtime_ns"].as<int64_t>()});
  return camera;
}

} // namespace

absl::StatusOr<SourceIdentity> CurrentSourceIdentity(
    const fs::path& game,
    const std::vector<std::string>& left,
    const std::vector<std::string>& right,
    const CameraSourceStarts& starts,
    const CameraFrameFlips& flips,
    const std::string& sync_method,
    const std::string& rink_model,
    const std::array<double, 2>& frame_offsets) {
  if (sync_method.empty() || rink_model.empty())
    return absl::InvalidArgumentError("A source identity names its synchronization method and rink model");
  SourceIdentity identity;
  HM_ASSIGN_OR_RETURN(identity.left, current_camera(game, left, starts, flips));
  HM_ASSIGN_OR_RETURN(identity.right, current_camera(game, right, starts, flips));
  identity.sync_method = sync_method;
  identity.rink_model = rink_model;
  identity.frame_offsets = frame_offsets;
  return identity;
}

YAML::Node WriteSourceIdentity(const SourceIdentity& identity) {
  YAML::Node node(YAML::NodeType::Map);
  node["version"] = kVersion;
  node["sync_method"] = identity.sync_method;
  node["rink_model"] = identity.rink_model;
  YAML::Node offsets(YAML::NodeType::Map);
  offsets["left"] = shortest(identity.frame_offsets[0]);
  offsets["right"] = shortest(identity.frame_offsets[1]);
  node["frame_offsets"] = offsets;
  node["left"] = write_camera(identity.left);
  node["right"] = write_camera(identity.right);
  return node;
}

std::optional<SourceIdentity> ParseSourceIdentity(const YAML::Node& node) {
  try {
    if (!node || !node.IsMap() || node["version"].as<int>() != kVersion)
      return std::nullopt;
    SourceIdentity identity;
    identity.sync_method = node["sync_method"].as<std::string>();
    identity.rink_model = node["rink_model"].as<std::string>();
    identity.frame_offsets = {node["frame_offsets"]["left"].as<double>(), node["frame_offsets"]["right"].as<double>()};
    identity.left = parse_camera(node["left"]);
    identity.right = parse_camera(node["right"]);
    if (identity.sync_method.empty() || identity.rink_model.empty())
      return std::nullopt;
    return identity;
  } catch (const YAML::Exception&) {
    return std::nullopt;
  }
}

bool SameCameraPlaylists(
    const fs::path& game,
    const std::vector<std::vector<std::string>>& discovered,
    const std::vector<std::string>& left,
    const std::vector<std::string>& right) {
  if (discovered.size() != 2 || left.empty() || right.empty())
    return false;
  const auto resolve = [&](const std::vector<std::string>& playlist) {
    std::vector<fs::path> result;
    for (const auto& path : playlist)
      result.push_back(absolute_chapter(game, path));
    return result;
  };
  const auto saved_left = resolve(left), saved_right = resolve(right);
  const auto first = resolve(discovered[0]), second = resolve(discovered[1]);
  return (first == saved_left && second == saved_right) || (first == saved_right && second == saved_left);
}

std::vector<SourceIdentityChapter> BindSourceChapters(
    const fs::path& game,
    const std::vector<std::vector<std::string>>& cameras) {
  std::vector<SourceIdentityChapter> bound;
  for (const auto& playlist : cameras)
    for (const auto& path : playlist) {
      const auto source = BindPlayerFrameSource(absolute_chapter(game, path));
      if (source.ok())
        bound.push_back({source->path, source->size, source->modification_time_ns});
    }
  return bound;
}

bool RecordedSourcesAre(
    const fs::path& game,
    const SourceIdentity& identity,
    const std::vector<SourceIdentityChapter>& bound) {
  for (const auto* camera : {&identity.left, &identity.right})
    for (const auto& chapter : camera->chapters) {
      std::error_code error;
      const fs::path resolved = fs::canonical(absolute_chapter(game, chapter.path), error);
      if (error)
        return false;
      const SourceIdentityChapter read{resolved.string(), chapter.size, chapter.modification_time_ns};
      if (std::find(bound.begin(), bound.end(), read) == bound.end())
        return false;
    }
  return true;
}

} // namespace hm::stitching
