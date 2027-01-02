#include "hstream/src/libs/shifts/ShiftWorkDirectory.h"

#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>

#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"

namespace hm::shifts {
namespace {
namespace fs = std::filesystem;

// The kernel's numbers for the file systems a scan's work does not go on.
constexpr uint64_t kNfs = 0x6969, kSmb = 0x517b, kCifs = 0xff534d42, kSmb2 = 0xfe534d42;
constexpr uint64_t kFuse = 0x65735546, kTmpfs = 0x01021994, kRamfs = 0x858458f6;

// Makes the per-user directory in `place` where it is not there and says why it cannot be used, or nothing.
std::string PerUserDirectory(const fs::path& place, fs::path* directory) {
  *directory = place / WorkDirectoryName();
  if (::mkdir(directory->c_str(), 0700) != 0 && errno != EEXIST)
    return std::string("its per-user directory cannot be made: ") + std::strerror(errno);
  struct stat status {};
  if (::lstat(directory->c_str(), &status) != 0)
    return std::string("its per-user directory cannot be looked at: ") + std::strerror(errno);
  if (!S_ISDIR(status.st_mode))
    return "its per-user directory is no directory";
  if (status.st_uid != ::geteuid())
    return "its per-user directory is another user's";
  if ((status.st_mode & 077) != 0)
    return "its per-user directory is open to other users";
  return {};
}

bool IsDirectory(const fs::path& path) {
  struct stat status {};
  return ::stat(path.c_str(), &status) == 0 && S_ISDIR(status.st_mode);
}
} // namespace

std::optional<FilesystemAnswer> ProbeFilesystem(const fs::path& directory) {
  struct statfs answer {};
  if (::statfs(directory.c_str(), &answer) != 0)
    return std::nullopt;
  FilesystemAnswer filesystem;
  // f_type is signed on some platforms and its upper bits are then the sign's.
  filesystem.type = static_cast<uint64_t>(answer.f_type) & 0xffffffffULL;
  filesystem.free_bytes = static_cast<uint64_t>(answer.f_bavail) * static_cast<uint64_t>(answer.f_bsize);
  return filesystem;
}

std::string NotALocalDisk(uint64_t type) {
  switch (type) {
    case kNfs:
      return "a network file system (NFS)";
    case kSmb:
    case kCifs:
    case kSmb2:
      return "a network file system (SMB)";
    case kFuse:
      return "a file system served by a program (FUSE)";
    case kTmpfs:
    case kRamfs:
      return "memory, not a disk";
    default:
      return {};
  }
}

std::string WorkDirectoryName() {
  char host[256] = {};
  const std::string name = ::gethostname(host, sizeof(host) - 1) == 0 ? host : "localhost";
  return "hstream-shifts-" + std::to_string(::geteuid()) + "-" + json::Sha256Hex(name).substr(0, 16);
}

std::vector<fs::path> DefaultWorkCandidates() {
  std::vector<fs::path> candidates;
  if (const char* home = std::getenv("HOME"); home != nullptr && *home == '/')
    candidates.push_back(fs::path(home) / ".hstream");
  candidates.emplace_back("/var/tmp");
  return candidates;
}

absl::Status CheckNamedWorkDirectory(const fs::path& place) {
  if (!place.is_absolute() || !IsDirectory(place))
    return Refused(
        Refusal::kNoWorkDirectory,
        absl::FailedPreconditionError(place.string() + " is not the full path of a directory that is there"));
  return absl::OkStatus();
}

absl::StatusOr<WorkDirectory> ChooseWorkDirectory(const WorkDirectoryRequest& request) {
  const FilesystemProbe probe = request.probe ? request.probe : FilesystemProbe(ProbeFilesystem);
  WorkDirectory chosen;
  if (request.named) {
    const fs::path& place = *request.named;
    if (const absl::Status there = CheckNamedWorkDirectory(place); !there.ok())
      return there;
    if (const std::string fault = PerUserDirectory(place, &chosen.directory); !fault.empty())
      return Refused(
          Refusal::kNoWorkDirectory,
          absl::FailedPreconditionError(place.string() + " cannot hold a scan's work: " + fault));
    const auto filesystem = probe(place);
    if (const std::string why = filesystem ? NotALocalDisk(filesystem->type) : std::string(); !why.empty())
      chosen.warnings.push_back(
          place.string() + " is " + why +
          ": a scan writes its work there all the same, as it was named, and is "
          "slower for it or does not outlast this host's next start");
    return chosen;
  }
  std::string passed;
  for (const fs::path& place : request.candidates) {
    std::string why;
    const auto filesystem = place.is_absolute() && IsDirectory(place) ? probe(place) : std::nullopt;
    if (!place.is_absolute() || !IsDirectory(place)) {
      why = "is not a directory that is there";
    } else if (!filesystem) {
      why = "cannot be asked what file system it is on";
    } else if (const std::string kind = NotALocalDisk(filesystem->type); !kind.empty()) {
      why = "is " + kind;
    } else if (filesystem->free_bytes / 2 < request.needed_bytes) {
      why = "has no room for twice the evidence (" + std::to_string(request.needed_bytes * 2 / 1000000) +
          " MB are needed, " + std::to_string(filesystem->free_bytes / 1000000) + " MB are free)";
    } else if (const std::string fault = PerUserDirectory(place, &chosen.directory); !fault.empty()) {
      why = fault;
    } else {
      return chosen;
    }
    passed += (passed.empty() ? "" : "; ") + place.string() + " " + why;
  }
  return Refused(
      Refusal::kNoWorkDirectory,
      absl::FailedPreconditionError(
          "no local disk was found for the scan's work (" +
          (passed.empty() ? std::string("no place was looked at") : passed) +
          "): name a directory on a local disk with --work-dir"));
}

} // namespace hm::shifts
