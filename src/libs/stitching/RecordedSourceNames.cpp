#include "hstream/src/libs/stitching/RecordedSourceNames.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#include "hstream/src/libs/common/GameStorage.h"

namespace hm::stitching {
namespace {
namespace fs = std::filesystem;

// The recording a source name leads to when the name is an input link of the
// game: a symbolic link, below directories that are the game's own, that the
// game's inventory lists as an input reference. The inventory says who made
// the name, not where it leads now, so the link is inspected here.
std::optional<fs::path> registered_input_recording(const fs::path& game, const std::string& source) {
  const fs::path relative(source);
  if (relative.empty() || relative.is_absolute() || relative.lexically_normal() != relative ||
      *relative.begin() == "..")
    return std::nullopt;
  std::error_code error;
  fs::path directory = game;
  for (auto component = relative.begin(); std::next(component) != relative.end(); ++component) {
    directory /= *component;
    if (fs::symlink_status(directory, error).type() != fs::file_type::directory || error)
      return std::nullopt;
  }
  if (fs::symlink_status(game / relative, error).type() != fs::file_type::symlink || error)
    return std::nullopt;
  const auto registered = game_storage::RegisteredInputLinkProducer(game, relative);
  if (!registered.ok() || !registered->has_value())
    return std::nullopt;
  const fs::path recording = fs::canonical(game / relative, error);
  if (error || !fs::is_regular_file(recording, error) || error)
    return std::nullopt;
  return recording;
}

// Where `recording` goes by the recorded name. An absolute name is the file
// itself, by whatever path the calibration's game reached it, and asks for no
// directory. A relative name is a path in the game the calibration was made
// in: the recording's own, or that of a link the game keeps to it, as the
// main window's import does. The directories above the recording in which
// the name leads to it are the ones that game can have been.
struct RecordedName {
  bool anywhere{false};
  std::vector<fs::path> directories;
  bool named() const {
    return anywhere || !directories.empty();
  }
};

RecordedName recorded_name_of(const fs::path& recording, const std::string& recorded) {
  const fs::path name(recorded);
  RecordedName result;
  if (name.empty() || name.lexically_normal() != name)
    return result;
  std::error_code error;
  if (name.is_absolute()) {
    const fs::path file = fs::canonical(name, error);
    result.anywhere = !error && file == recording;
    return result;
  }
  if (*name.begin() == "..")
    return result;
  for (fs::path directory = recording.parent_path();; directory = directory.parent_path()) {
    const fs::path file = fs::canonical(directory / name, error);
    if (!error && file == recording)
      result.directories.push_back(directory);
    if (!directory.has_relative_path())
      break;
  }
  return result;
}
} // namespace

std::optional<StitchCameraSelection> stitch_cameras_under_recorded_names(
    const fs::path& game,
    const StitchCameraSelection& recorded,
    const StitchCameraSelection& configured) {
  // A calibration that records its sources separately records exactly two.
  if (recorded.input_cameras.size() != 2 || configured.input_cameras.size() != 2)
    return std::nullopt;
  std::error_code error;
  const fs::path root = fs::canonical(game, error);
  if (error)
    return std::nullopt;
  std::array<std::string, 2> sources, names;
  std::array<fs::path, 2> recordings;
  size_t index = 0;
  for (const auto& [source, optics] : configured.input_cameras) {
    const auto recording = registered_input_recording(root, source);
    if (!recording.has_value())
      return std::nullopt;
    sources[index] = source;
    recordings[index++] = *recording;
  }
  // One file under two names, a second link or a hard link, is one recording.
  if (recordings[0] == recordings[1] || fs::equivalent(recordings[0], recordings[1], error) || error)
    return std::nullopt;
  index = 0;
  for (const auto& [name, optics] : recorded.input_cameras)
    names[index++] = name;
  // Each source its own name, and one directory in which every relative name
  // leads to its recording. Two different recordings fit one way round at most.
  for (const std::array<size_t, 2>& order : {std::array<size_t, 2>{0, 1}, std::array<size_t, 2>{1, 0}}) {
    const auto first = recorded_name_of(recordings[0], names[order[0]]);
    const auto second = recorded_name_of(recordings[1], names[order[1]]);
    if (!first.named() || !second.named())
      continue;
    if (!first.anywhere && !second.anywhere &&
        std::none_of(first.directories.begin(), first.directories.end(), [&](const fs::path& directory) {
          return std::find(second.directories.begin(), second.directories.end(), directory) != second.directories.end();
        }))
      continue;
    StitchCameraSelection result = configured;
    result.input_cameras.clear();
    for (size_t source = 0; source < 2; ++source)
      result.input_cameras.emplace(names[order[source]], configured.input_cameras.at(sources[source]));
    return result;
  }
  return std::nullopt;
}

} // namespace hm::stitching
