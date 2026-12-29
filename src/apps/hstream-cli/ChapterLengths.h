#pragma once

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <tuple>
#include <utility>

namespace hm::application {

// What a chapter's header says of its length: so many frames, at so many a second.
struct ChapterLength {
  double fps = 0.0;
  size_t frame_count = 0;
};

// A look at a file, as ChapterLengths asks for it: 0 and the file's state, or another answer where the file
// cannot be looked at. A test passes its own.
using FileLook = int (*)(const char* path, struct stat* file);

// The look a ChapterLengths asks for unless it is given another: the file is opened as a reader opens it, and
// the state is the open file's own. On a network file system an open asks the server, as a default mount has
// it, where a stat() of the path may answer from what this host remembers of the file, so the state is as
// fresh as the reader's own open would find the file. A mount with `nocto` answers an open from what the host
// remembers too, the reader's own open like the look's. The open is read-only and waits for nothing: a pipe
// that nobody writes to is opened at once, and a terminal does not become the process's own. For a path that
// is no regular file the look is one open more than the reader's own: a pipe's writer that waits for a reader
// is let through and loses that reader when the look closes, and a device is opened and released once more.
inline int LookAtOpenedFile(const char* path, struct stat* file) {
  const int descriptor = ::open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
  if (descriptor < 0)
    return -1;
  const int looked = ::fstat(descriptor, file);
  ::close(descriptor);
  return looked;
}

// The lengths of a recording's chapters, each remembered for as long as its file is the one that was read.
//
// A reader opens a chapter, a file of gigabytes, and reads its header to give its length. An ask costs a look
// at the file where it is still the one a remembered length was read from: the same device, inode and size,
// and the same times of modification and of change to the nanosecond, which is what
// stitching::ReadCameraTrackFormat tells a chapter by, under the path as it is asked for. A file that was
// replaced, has grown or was written to is read again. A path that is no regular file, or cannot be opened,
// is read at every ask.
//
// Only a length is remembered: a frame count above zero at a finite rate above zero. And only one that was read
// from a file which was the same after the read as before it. So a chapter that cannot be opened yet, or that
// is being written, is read again at the next ask.
//
// What a look does not tell is not seen. A file rewritten in place, at the same size, within one tick of its
// file system's clock. A store through a shared mapping into a page that is already dirty, which changes
// neither the size nor a time until the page is written back. And a path that leads to another file for the
// length of the read alone: the path is followed three times, by the look, by the reader and by the look
// after it, so a directory or a link on the way that is exchanged for the read and put back gives the other
// file's length under the looked-at file's identity. None of the three is a recording's life.
//
// One lock guards what is remembered. It is not held while the reader reads, so two threads that ask for one
// chapter at once may both read it. There is one entry a path.
class ChapterLengths {
 public:
  using Reader = std::function<ChapterLength(const std::string& path)>;

  explicit ChapterLengths(Reader reader, FileLook look = LookAtOpenedFile) : reader_(std::move(reader)), look_(look) {}

  // The length of the chapter at `path`: what the reader gives, or gave of the same file.
  ChapterLength Of(const std::string& path) {
    struct stat before{};
    if (look_(path.c_str(), &before) != 0 || !S_ISREG(before.st_mode))
      return Read(path);
    const Identity identity = IdentityOf(before);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      const auto found = remembered_.find(path);
      if (found != remembered_.end() && found->second.identity == identity)
        return found->second.length;
    }
    const ChapterLength length = Read(path);
    struct stat after{};
    if (length.frame_count > 0 && std::isfinite(length.fps) && length.fps > 0.0 && look_(path.c_str(), &after) == 0 &&
        IdentityOf(after) == identity) {
      std::lock_guard<std::mutex> lock(mutex_);
      remembered_.insert_or_assign(path, Remembered{identity, length});
    }
    return length;
  }

  // How often the reader was asked.
  size_t Reads() const {
    return reads_.load();
  }

 private:
  // What tells a file from the one that was read, without reading it.
  using Identity = std::tuple<dev_t, ino_t, off_t, time_t, long, time_t, long>;

  struct Remembered {
    Identity identity;
    ChapterLength length;
  };

  static Identity IdentityOf(const struct stat& file) {
    return Identity{
        file.st_dev,
        file.st_ino,
        file.st_size,
        file.st_mtim.tv_sec,
        file.st_mtim.tv_nsec,
        file.st_ctim.tv_sec,
        file.st_ctim.tv_nsec};
  }

  ChapterLength Read(const std::string& path) {
    ++reads_;
    return reader_(path);
  }

  const Reader reader_;
  const FileLook look_;
  std::atomic<size_t> reads_{0};
  std::mutex mutex_;
  std::map<std::string, Remembered> remembered_;
};

// The process's own lengths, which hm::getVideoInfo reads: the length of the chapter at `path`.
ChapterLength RecordedChapterLength(const std::string& path);

// How often the process has opened a chapter for its length.
size_t RecordedChapterReads();

} // namespace hm::application
