#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include "absl/status/statusor.h"

namespace hm::program {
class ProgramFileOutputTestPeer;
// Output pinned to its destination directory. O_TMPFILE is preferred; other
// filesystems use a hidden named temporary. Only Commit makes the destination
// name visible, without replacing any existing entry. Destruction discards an
// uncommitted output, including after cancellation. Commit requires every writer
// to have finished mux EOS; it does not supervise writers or finalize containers.
class ProgramFileOutput {
 public:
  static absl::StatusOr<std::unique_ptr<ProgramFileOutput>> Create(const std::filesystem::path& destination);
  ~ProgramFileOutput();
  ProgramFileOutput(const ProgramFileOutput&) = delete;
  ProgramFileOutput& operator=(const ProgramFileOutput&) = delete;
  // The writer's descriptor, valid after a successful Create and after a
  // successful Commit. A named Commit closes this descriptor to retire the
  // temporary and reopens the published file, so afterwards fd() names a
  // fresh open file description at offset zero rather than the original at
  // end of file. A failed Commit may leave fd() at -1; callers must treat a
  // Commit error as fatal to the output and must not pass -1 on as an
  // identity, which publication::RegisterOutput reads as "do not check".
  int fd() const;
  // Cancellation is checked before and after flushing the file. The successful
  // link is the commit boundary: cancellation after that point does not retract
  // a completed file. The callback may be empty when cancellation is not needed.
  // Standalone launches supply their game to inventory completed in-game files.
  // External exports are unchanged. Managed launches leave game empty because
  // their publication finalizer owns the inventory. An inventory failure does
  // not retract an already durable output.
  absl::Status Commit(const std::function<bool()>& cancelled, const std::filesystem::path& game = {});
  // Empty unless a successful Commit could not retire the hidden temporary it
  // published from. The output is complete and named; what is left behind is
  // a hidden link to it, or the quarantine directory, for the destructor's
  // retry and then for manual cleanup. Callers should report it, not fail.
  const std::string& uncleaned_temporary() const;

 private:
  friend class ProgramFileOutputTestPeer;
  static absl::StatusOr<std::unique_ptr<ProgramFileOutput>> Create(
      const std::filesystem::path& destination,
      bool force_named_temporary);

  struct Impl;
  explicit ProgramFileOutput(std::unique_ptr<Impl> impl);
  bool uses_named_temporary() const;
  std::unique_ptr<Impl> impl_;
};
} // namespace hm::program
