#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"

// Where a scan builds its evidence. A scan writes an SQLite work file for a quarter of an hour and more, and
// one that is stopped is continued from that file: so the file stands on a local disk that stays, never in
// the game and never where it goes away with the launch. docs/shift-detection.md, "Where the work is
// written".
namespace hm::shifts {

// What the system says of the file system a directory lies on.
struct FilesystemAnswer {
  uint64_t type = 0; // statfs's f_type
  uint64_t free_bytes = 0; // what this user may still write there
};
// Asks the system; a test hands in its own answers. nullopt where it cannot say.
using FilesystemProbe = std::function<std::optional<FilesystemAnswer>(const std::filesystem::path&)>;
std::optional<FilesystemAnswer> ProbeFilesystem(const std::filesystem::path& directory);

// Why a file system of that type is no place for a scan's work: a network file system, one served by a
// program, or memory. Empty for any other, which is taken for a local disk.
std::string NotALocalDisk(uint64_t type);

struct WorkDirectoryRequest {
  // The directory a person named. It is taken as given, with a warning where it is no local disk.
  std::optional<std::filesystem::path> named;
  // Where to look otherwise, in this order: DefaultWorkCandidates().
  std::vector<std::filesystem::path> candidates;
  // The evidence's estimated size: a candidate needs room for twice that.
  uint64_t needed_bytes = 0;
  // Empty: ProbeFilesystem.
  FilesystemProbe probe;
};

struct WorkDirectory {
  // The directory the work file goes into: `hstream-shifts-<user id>-<host key>` under the chosen place,
  // made where it was not there, this user's alone.
  std::filesystem::path directory;
  // What a person should know: a named directory on a network file system or in memory.
  std::vector<std::string> warnings;
};

// The first candidate that qualifies: an absolute path of a directory that is there, on a local disk, with
// room for twice the evidence, in which the per-user directory can be made or is this user's alone already
// (a directory, no link, owned by the user, closed to everybody else). FailedPrecondition where none does,
// with why each was passed over and that `--work-dir` names one. A named directory skips the file system's
// test and the room's, and is refused only where it is not an absolute directory or its per-user directory
// is somebody else's.
absl::StatusOr<WorkDirectory> ChooseWorkDirectory(const WorkDirectoryRequest& request);

// Whether a directory a person names can be taken: FailedPrecondition, in ChooseWorkDirectory's words, where
// it is not the full path of a directory that is there. It makes nothing and asks no file system for room: a
// command asks it before its long work, so that a mistyped directory is named at once.
absl::Status CheckNamedWorkDirectory(const std::filesystem::path& place);

// `$HOME/.hstream`, the product's own home, then `/var/tmp`.
std::vector<std::filesystem::path> DefaultWorkCandidates();

// The per-user directory's name on this host: `hstream-shifts-<user id>-<16 hexadecimal digits of the
// SHA-256 of the host's name>`. A work file is one host's: the host is in the name, so a scan begun on one
// host is not continued on another that shares the directory.
std::string WorkDirectoryName();

} // namespace hm::shifts
