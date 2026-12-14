#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

namespace hm::stitching {

enum class TransactionJournalKind {
  kRink,
  kStitch,
};

inline constexpr size_t kMaximumRinkTransactionArtifacts = 64;
inline constexpr uint64_t kMaximumRinkTransactionRollbackBytes = 1024ULL * 1024ULL * 1024ULL;
inline constexpr char kRinkMaskPaintArtifact[] = "rink_mask_paint.png";

bool is_rink_mask_artifact_name(std::string_view name);

class PinnedDirectory {
 public:
  PinnedDirectory() = default;
  ~PinnedDirectory();
  PinnedDirectory(PinnedDirectory&& other) noexcept;
  PinnedDirectory& operator=(PinnedDirectory&& other) noexcept;
  PinnedDirectory(const PinnedDirectory&) = delete;
  PinnedDirectory& operator=(const PinnedDirectory&) = delete;

  static absl::StatusOr<PinnedDirectory> Open(const std::filesystem::path& path, const std::string& description);
  absl::StatusOr<std::optional<PinnedDirectory>> OpenChild(const std::string& name, const std::string& description)
      const;

  std::filesystem::path path() const;
  int descriptor() const {
    return descriptor_;
  }

 private:
  explicit PinnedDirectory(int descriptor) : descriptor_(descriptor) {}
  int descriptor_{-1};
};

class PinnedRinkRollbackArtifact {
 public:
  PinnedRinkRollbackArtifact() = default;
  ~PinnedRinkRollbackArtifact();
  PinnedRinkRollbackArtifact(PinnedRinkRollbackArtifact&& other) noexcept;
  PinnedRinkRollbackArtifact& operator=(PinnedRinkRollbackArtifact&& other) noexcept;
  PinnedRinkRollbackArtifact(const PinnedRinkRollbackArtifact&) = delete;
  PinnedRinkRollbackArtifact& operator=(const PinnedRinkRollbackArtifact&) = delete;

  static absl::StatusOr<PinnedRinkRollbackArtifact> Open(const PinnedDirectory& directory, const std::string& name);

  const std::string& name() const {
    return name_;
  }
  uint64_t size() const {
    return size_;
  }

 private:
  PinnedRinkRollbackArtifact(int descriptor, std::string name, uint64_t size)
      : descriptor_(descriptor), name_(std::move(name)), size_(size) {}

  friend absl::Status snapshot_rink_artifact_for_rollback(
      const PinnedRinkRollbackArtifact& source,
      const std::filesystem::path& destination,
      bool force_portable_fallback);

  int descriptor_{-1};
  std::string name_;
  uint64_t size_{0};
};

// Removes a pinned directory without traversing symlinks, but only while its
// parent entry still resolves to the inode that was originally opened.
absl::Status remove_pinned_directory(
    const PinnedDirectory& parent,
    const std::string& name,
    const PinnedDirectory& directory,
    std::string_view ownership_marker_name = {});

// Reads one bounded regular file through a nonblocking no-follow descriptor so
// validation and parsing consume the same inode.
absl::StatusOr<std::string> read_bounded_regular_file_no_follow(
    const std::filesystem::path& path,
    size_t maximum_bytes,
    const std::string& description);

// Creates and validates a small, no-follow ownership marker used to
// distinguish generated visible work directories from user directories that
// merely share a prefix.
absl::Status write_owned_directory_marker(
    const std::filesystem::path& directory,
    std::string_view marker_name,
    std::string_view contents);
absl::StatusOr<bool> owned_directory_marker_matches(
    const std::filesystem::path& directory,
    std::string_view marker_name,
    std::string_view contents);

// Removes a known owned work directory without following replacements and
// retains its ownership marker until every payload entry is durably gone.
absl::Status remove_owned_directory(
    const std::filesystem::path& directory,
    std::string_view marker_name,
    std::string_view marker_contents);

// A load snapshot or rollback copy of a file this size or smaller is made by
// reading and writing its bytes, never as a reflink. An NFS server can refuse
// to clone a file whose blocks it has not committed yet, and the Linux client
// then retries inside the ioctl, sleeping twice as long each time. Measured
// 2026-12-12 on an NFS 4.2 export of ZFS: a reflink of a 116 KB file written
// 0.5 s earlier took 3.1 s and 6.5 s (4 and 5 refusals), of a 16.7 MB one
// 1.4 s, and of a 440 MB one 6.5 s at 0.5 s old and 3.2 s at 5 s old. Copying
// the 116 KB file took 0.1 ms and 3 ms to flush; copying 16.7 MB took 2 ms and
// 16 ms to flush. The files that are written moments before they are
// snapshotted are all below this size: the Hugin projects, the seam, the
// provenance and generation files, the crop mask, config.yaml, the rink
// masks, and the coordinate maps and placement files of an in-process render,
// which are compressed (docs/game-storage.md). Such a map is 8.8 MB for a
// camera rectangle of 54 megapixels and 39.6 MB for one of 153, the largest
// measured, in a leveled view without a crop; a rectangle near the 268
// megapixels an image may have could still pass the limit, and is then
// reflinked as every map was. A larger rollback copy keeps its reflink, which
// takes 29 ms for 440 MB once the server has committed it, 20 s after the
// write in the same measurement. A load snapshot asks for none at any size:
// its large files are read once into local scratch, or copied by the server
// when kept in the game.
inline constexpr uint64_t kMaximumCopiedSnapshotBytes = 64ULL * 1024ULL * 1024ULL;

// Asks the filesystem to reflink the whole of `source` into the empty
// `destination`. False, with errno set, when it did not. Every reflink that
// snapshot code asks for goes through this function, which counts them: a
// rollback copy calls it after applying the size rule above, and a load
// snapshot never calls it.
bool reflink_snapshot_file(int destination, int source);
// How many reflinks this process has asked for through the function above.
// Tests hold both rules with it, so a reflink made any other way escapes them.
uint64_t snapshot_reflink_requests_for_testing();

// Snapshots one opened regular file into a rollback directory without following
// symlinks or trusting that the source pathname remains bound to the same inode.
absl::Status snapshot_regular_file_for_rollback(
    const std::filesystem::path& source,
    const std::filesystem::path& destination,
    bool force_portable_fallback,
    size_t maximum_bytes);

// Copies a previously pinned and bounded backup inode, preserving aggregate
// validation even if its directory entry is replaced during recovery.
absl::Status snapshot_rink_artifact_for_rollback(
    const PinnedRinkRollbackArtifact& source,
    const std::filesystem::path& destination,
    bool force_portable_fallback);

// Pins and validates one complete rollback set before any snapshot is staged.
absl::StatusOr<std::vector<PinnedRinkRollbackArtifact>> pin_rink_rollback_artifacts(
    const PinnedDirectory& directory,
    const std::vector<std::string>& names);

// Legacy roots are scanned once. New transactions durably publish a pending
// marker before creating a journal, allowing the steady-state recovery path to
// avoid enumerating the game directory.
absl::StatusOr<bool> transaction_recovery_scan_required(const std::filesystem::path& root, TransactionJournalKind kind);
// Advisory readers must not recover transactions. With the corresponding
// publication locks held, checks markers and a bounded directory listing for
// possible journals without following entries or reading rollback payloads.
absl::StatusOr<bool> transaction_snapshot_readable(const std::filesystem::path& root, TransactionJournalKind kind);
absl::Status mark_transaction_recovery_pending(const std::filesystem::path& root, TransactionJournalKind kind);
absl::Status complete_transaction_recovery(const std::filesystem::path& root, TransactionJournalKind kind);

// Publishes a complete journal state through an fsynced temporary file and an
// atomic rename, then makes the renamed directory entry durable.
absl::Status publish_transaction_state(const std::filesystem::path& transaction, const std::string& contents);

} // namespace hm::stitching
