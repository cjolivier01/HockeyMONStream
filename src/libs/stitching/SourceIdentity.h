#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "yaml-cpp/yaml.h"

#include "hstream/src/libs/media/FrameFlip.h"
#include "hstream/src/libs/stitching/CameraSourceStart.h"
#include "hstream/src/libs/stitching/InputLens.h"

namespace hm::stitching {

// What a game's generated Left/Right camera roles were inferred from, and the
// frame offsets synchronization gave those sources. The configurator saves it
// as `game.stitching.source_identity` in the game's private config when it has
// inferred the roles and synchronized the cameras in one start. While the
// record still describes the game's sources and its saved offsets, a later
// start keeps the saved roles and offsets where it would otherwise infer and
// synchronize again. It is generated state, not a setting: no configuration
// layer supplies it.
struct SourceIdentityChapter {
  // As saved under game.videos, normalized: relative to the game unless the
  // recording lies outside it.
  std::string path;
  uint64_t size{0};
  int64_t modification_time_ns{0};

  bool operator==(const SourceIdentityChapter& other) const {
    return path == other.path && size == other.size && modification_time_ns == other.modification_time_ns;
  }
};

struct SourceIdentityCamera {
  std::vector<SourceIdentityChapter> chapters;
  // The camera's source start and flips: both change the frame its role is inferred from.
  double start_seconds{0};
  media::FrameFlip flip;

  bool operator==(const SourceIdentityCamera& other) const {
    return chapters == other.chapters && start_seconds == other.start_seconds && flip == other.flip;
  }
};

struct SourceIdentity {
  SourceIdentityCamera left;
  SourceIdentityCamera right;
  std::string sync_method;
  // File name of the rink model that classifies each camera's side, as the
  // model store names it: that name carries the content hash. A model named by
  // hand has no such name, and its caller writes no record.
  std::string rink_model;
  // What synchronization gave these sources: the saved frame offsets, Left then
  // Right. The record vouches for saved offsets only while they are these.
  std::array<double, 2> frame_offsets{};

  bool operator==(const SourceIdentity& other) const {
    return left == other.left && right == other.right && sync_method == other.sync_method &&
        rink_model == other.rink_model && frame_offsets == other.frame_offsets;
  }
};

// The record for the given Left and Right playlists as the files are now, with
// the frame offsets the caller holds for them. Every chapter is read with
// stat(): size and modification time, never its content. Fails when a chapter
// is missing or is not a regular nonempty file.
absl::StatusOr<SourceIdentity> CurrentSourceIdentity(
    const std::filesystem::path& game,
    const std::vector<std::string>& left,
    const std::vector<std::string>& right,
    const CameraSourceStarts& starts,
    const CameraFrameFlips& flips,
    const std::string& sync_method,
    const std::string& rink_model,
    const std::array<double, 2>& frame_offsets);

YAML::Node WriteSourceIdentity(const SourceIdentity& identity);
// Nothing for an absent record, one written by another version of the
// inference, or one that cannot be read: such a game is treated as having none.
std::optional<SourceIdentity> ParseSourceIdentity(const YAML::Node& node);

// Whether the cameras found in the game are exactly the two given playlists, in
// either order. A camera that gained or lost a chapter is another camera set.
bool SameCameraPlaylists(
    const std::filesystem::path& game,
    const std::vector<std::vector<std::string>>& discovered,
    const std::vector<std::string>& left,
    const std::vector<std::string>& right);

// Every chapter of the given cameras as the files are now, each under its
// resolved location. A start that is about to infer roles takes this before it
// reads a frame, and writes its record only if RecordedSourcesAre still holds
// once it has synchronized. The record then describes the recordings that were
// read, not files that replaced them in between. A chapter that cannot be read
// is left out, and no record that names it holds.
std::vector<SourceIdentityChapter> BindSourceChapters(
    const std::filesystem::path& game,
    const std::vector<std::vector<std::string>>& cameras);
bool RecordedSourcesAre(
    const std::filesystem::path& game,
    const SourceIdentity& identity,
    const std::vector<SourceIdentityChapter>& bound);

} // namespace hm::stitching
