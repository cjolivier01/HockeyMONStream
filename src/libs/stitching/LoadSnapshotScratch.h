#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace hm::stitching {

// Set to 1 to keep a stable load snapshot inside the game's private state
// whatever scratch the host has. A diagnostic switch, not configuration.
inline constexpr char kLoadSnapshotInGameVariable[] = "HSTREAM_STITCH_LOAD_SNAPSHOT_IN_GAME";

// One private directory on local disk for the artifacts that one stitcher load
// decodes, removed with the object.
//
// A game on a filesystem whose metadata cannot be trusted is loaded from a
// private copy of its artifacts (docs/game-storage.md). Beside the artifacts,
// that copy is written to the server and read back from it, and making it
// there can wait on the server. On local disk the copy costs one read of the
// source and its hash comes from memory.
//
// The directory is `hstream-stitch-load-<uid>-<host>/snapshot-XXXXXX` under the
// first candidate that qualifies. `<host>` is the key that also names a
// launch's library staging, 16 hexadecimal digits of the SHA-256 of the host's
// name (docs/user-storage.md). A snapshot counts as abandoned when its flock
// can be taken, and on a filesystem that several nodes mount with locks that
// are local to each node, another node could take the lock of a snapshot that
// is in use. With the host in the name, a node only ever looks at directories
// it made itself. The candidates:
//   1. $HSTREAM_RUNTIME_CACHE_DIR, the launch's runtime cache: the directory a
//      supervisor gave the run, or the one the desktop or the NVIDIA
//      hstream-cli chose for the launch and exported
//      (select_runtime_cache_root in DeepStreamApplicationStartup.cpp). The AMD hstream-cli
//      exports none, and has this candidate only when its launcher set it;
//   2. $TMPDIR, the scratch the environment names, which a batch system points
//      at storage on the node;
//   3. /var/tmp.
// A managed run (HSTREAM_JOB_MANAGED_RUNTIME=1) is offered the first alone.
// Its supervisor owns that directory and removes it with the run, so a run
// that is killed leaves nothing elsewhere on the host. Where that directory
// is on shared storage it does not qualify, and the copy stays in the game.
//
// A candidate qualifies when it is an existing absolute directory on a local,
// disk-backed filesystem that keeps timestamps to the nanosecond, its per-user
// directory is this user's alone, and the snapshot fits in half of the space
// that is free there. Network and FUSE filesystems are left out for the reason
// the game needs a copy at all. tmpfs and ramfs are left out because a
// snapshot of a gigabyte and more would be memory that cannot be reclaimed,
// and after a crash would stay so. The timestamps matter because the copies
// carry their sources' modification times, and the load compares them with
// the two stills' times as the game's filesystem keeps them: on scratch that
// rounds to whole seconds (ext3, ext4 with 128-byte inodes) a project would
// look older than a still written earlier in the same second.
//
// Nothing is synced, and a copy is not truncated once it exists: ext4 takes a
// truncate to nothing followed by writes for a file being replaced, and at
// close() writes it out. The copy needs no durability. Its pages stay dirty in
// memory and are dropped unwritten when the snapshot is removed a few seconds
// later, except for what the kernel's background writeback has reached by
// then, which close() does not wait for. docs/calibration-wall-time.md has
// what was measured.
//
// Each directory holds an exclusive flock on itself until its owner releases
// it or dies. Creating one first removes every sibling whose lock can be
// taken, which is a directory left by a process that died. Creation and that
// cleanup run under an flock on the per-user directory, so a new directory is
// never seen without its owner's lock. Nothing is waited for while that lock
// is held: the siblings' locks and the new directory's are only tried. It is
// itself waited for one second at most, and a candidate whose lock cannot be
// had in that time is passed over.
//
// Before a candidate is chosen, the same cleanup runs in the per-user
// directory of every candidate that has one, so that a copy left under
// /var/tmp is not kept by later loads that all find room under TMPDIR. There
// the per-user directory's lock is only tried, never waited for, and no
// directory is created. A managed run looks at its runtime directory alone.
class LoadSnapshotScratch {
 public:
  static std::vector<std::filesystem::path> Candidates();

  // The name of this user's directory on this host under a candidate:
  // `hstream-stitch-load-<uid>-<host>`. Empty when the host's name cannot be
  // hashed, and then there is no scratch.
  static std::string UserDirectoryName();

  // Null when no candidate qualifies; the caller keeps its copy in the game.
  // `bytes` is the size of what the caller is about to copy. `refusal` is
  // written only with a null result and then says why, one clause for each
  // candidate in the order they were tried:
  // "/var/tmp/hstream-stitch-load-1000-0123456789abcdef belongs to another
  // user". The words are for a log line and name no status code.
  static std::unique_ptr<LoadSnapshotScratch> Create(
      uint64_t bytes,
      const std::vector<std::filesystem::path>& candidates = Candidates(),
      std::string* refusal = nullptr);

  // The `bytes` of this process's latest Create call. Tests only: nothing else
  // shows that a load asks for the size of what it copies.
  static uint64_t LastRequestedBytesForTesting();

  ~LoadSnapshotScratch();
  LoadSnapshotScratch(const LoadSnapshotScratch&) = delete;
  LoadSnapshotScratch& operator=(const LoadSnapshotScratch&) = delete;

  const std::filesystem::path& directory() const {
    return directory_;
  }

 private:
  LoadSnapshotScratch(std::filesystem::path directory, int descriptor)
      : directory_(std::move(directory)), descriptor_(descriptor) {}

  std::filesystem::path directory_;
  int descriptor_;
};

} // namespace hm::stitching
