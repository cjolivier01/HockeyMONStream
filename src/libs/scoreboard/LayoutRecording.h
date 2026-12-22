#pragma once

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <tuple>

#include "absl/status/statusor.h"

namespace hm::scoreboard {

struct LayoutFileSnapshot {
  std::filesystem::path path;
  struct stat original{};

  absl::Status Verify() const {
    struct stat current{};
    if (stat(path.c_str(), &current) || !SameFile(current))
      return absl::AbortedError("Scoreboard frame source changed during capture");
    return absl::OkStatus();
  }

  absl::Status Verify(FILE* open_file) const {
    struct stat pinned{};
    if (fstat(fileno(open_file), &pinned) || !SameFile(pinned))
      return absl::AbortedError("Scoreboard frame source changed during capture");
    return Verify();
  }

 private:
  bool SameFile(const struct stat& current) const {
    const auto identity = [](const struct stat& s) {
      return std::make_tuple(
          s.st_dev, s.st_ino, s.st_size, s.st_mtim.tv_sec, s.st_mtim.tv_nsec, s.st_ctim.tv_sec, s.st_ctim.tv_nsec);
    };
    return identity(current) == identity(original);
  }
};

// FFmpeg opens a URL separately for the track header and the decoded frame.
// Keep both reads attached to the file that was selected.
struct LayoutRecording {
  LayoutFileSnapshot snapshot;
  struct CloseFile {
    void operator()(FILE* stream) const {
      std::fclose(stream);
    }
  };
  std::unique_ptr<FILE, CloseFile> file;

  static absl::StatusOr<LayoutRecording> Open(const std::filesystem::path& path) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0)
      return absl::NotFoundError("The saved Program recording is unavailable");
    LayoutRecording recording;
    recording.file.reset(fdopen(fd, "rb"));
    if (!recording.file) {
      close(fd);
      return absl::InternalError("Cannot open the Program recording");
    }
    recording.snapshot.path = path;
    if (fstat(fd, &recording.snapshot.original) || !S_ISREG(recording.snapshot.original.st_mode))
      return absl::FailedPreconditionError("The saved Program source must be a regular recording");
    return recording;
  }

  std::string url() const {
    return "/proc/self/fd/" + std::to_string(fileno(file.get()));
  }
  absl::Status Verify() const {
    return snapshot.Verify(file.get());
  }
};

} // namespace hm::scoreboard
