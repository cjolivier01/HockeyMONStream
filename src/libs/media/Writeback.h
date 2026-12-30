#pragma once

#include <fcntl.h>

#include <cerrno>
#include <cstdint>

// How a file that is written through a descriptor from its start, as `SpliceMp4` writes one, is handed to
// the file system meanwhile: `Written` is called from the splice's `written` callback, after every write.
namespace hm::media {

// How much of a cut is handed to the file system at a time while it is written (`Writeback`). Onto a
// network share, 2 GiB in strides of 16, 32 and 64 MiB took 14.3, 13.9 and 13.6 s and left a stopped
// cut 0.10, 0.24 and 0.43 s of sending; in strides of 4 MiB, the splice's own buffer, 15.6 s.
inline constexpr uint64_t kWritebackStride = uint64_t{16} << 20;

// Hands a cut to the file system as it is written, a stride at a time: the stretch just written is
// started on its way and the one before it is waited for. Without this the whole cut stays in memory
// until its commit synchronizes it, or until a stopped cut's temporary is closed, and on a network
// share either is one call that lasts as long as sending everything: 39 to 94 s for 4.9 GB, with
// nothing to report meanwhile and no way to stop. (Cutting the temporary to nothing first does not
// spare a stopped cut that: the share's client sends what is unwritten before it truncates.) So the
// progress a cut reports is of bytes the file system has, to within two strides and the splice's
// largest write, under 40 MiB, and a stop gives up that much at most. Only the pace is another: the
// bytes written are the same, and the commit still synchronizes the file.
class Writeback {
 public:
  explicit Writeback(int fd) : fd_(fd) {}

  // The bytes written so far, after every write.
  void Written(uint64_t done) {
    if (!paced_ || done - started_ < kWritebackStride)
      return;
    bool taken = ::sync_file_range(fd_, Offset(started_), Offset(done - started_), SYNC_FILE_RANGE_WRITE) == 0;
    // A length of nothing would mean all of the file: the first stride has no stretch before it.
    if (taken && started_ > waited_)
      taken = ::sync_file_range(
                  fd_,
                  Offset(waited_),
                  Offset(started_ - waited_),
                  SYNC_FILE_RANGE_WAIT_BEFORE | SYNC_FILE_RANGE_WRITE | SYNC_FILE_RANGE_WAIT_AFTER) == 0;
    if (taken) {
      waited_ = started_;
      started_ = done;
      return;
    }
    // An output that is no file, or a system without the call, is written as it was before: all of it
    // at the commit. Any other answer is a write that failed, and the kernel says it once: the
    // commit's own synchronization would not hear of it again.
    paced_ = false;
    if (errno != ESPIPE && errno != EINVAL && errno != ENOSYS)
      failure_ = errno;
  }
  // The error of a write the file system did not take, or 0.
  int failure() const {
    return failure_;
  }

 private:
  static off64_t Offset(uint64_t bytes) {
    return static_cast<off64_t>(bytes);
  }
  const int fd_;
  // Everything before `started_` is on its way to the file system; everything before `waited_` has arrived.
  uint64_t started_ = 0, waited_ = 0;
  bool paced_ = true;
  int failure_ = 0;
};

} // namespace hm::media
