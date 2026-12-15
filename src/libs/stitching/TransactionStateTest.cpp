#include "hstream/src/libs/stitching/TransactionState.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <thread>

#include <unistd.h>

namespace fs = std::filesystem;

namespace {

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

bool exercise_marker_protocol(const fs::path& root, hm::stitching::TransactionJournalKind kind) {
  auto legacy = hm::stitching::transaction_recovery_scan_required(root, kind);
  auto completed = hm::stitching::complete_transaction_recovery(root, kind);
  auto steady = hm::stitching::transaction_recovery_scan_required(root, kind);
  const fs::path legacy_transaction = root /
      (kind == hm::stitching::TransactionJournalKind::kRink ? ".hstream-rink-legacy-after-protocol"
                                                            : ".hstream-stitch-legacy-after-protocol");
  fs::create_directory(legacy_transaction);
  auto legacy_after_protocol = hm::stitching::transaction_recovery_scan_required(root, kind);
  fs::remove(legacy_transaction);
  auto legacy_completed = hm::stitching::complete_transaction_recovery(root, kind);
  auto pending = hm::stitching::mark_transaction_recovery_pending(root, kind);
  auto active = hm::stitching::transaction_recovery_scan_required(root, kind);
  auto recovered = hm::stitching::complete_transaction_recovery(root, kind);
  auto final = hm::stitching::transaction_recovery_scan_required(root, kind);
  return legacy.ok() && *legacy && completed.ok() && steady.ok() && !*steady && legacy_after_protocol.ok() &&
      *legacy_after_protocol && legacy_completed.ok() && pending.ok() && active.ok() && *active && recovered.ok() &&
      final.ok() && !*final;
}

bool exercise_advisory_snapshot(const fs::path& parent, hm::stitching::TransactionJournalKind kind) {
  const std::string name = kind == hm::stitching::TransactionJournalKind::kStitch ? "stitch" : "rink";
  const fs::path root = parent / ("advisory-" + name);
  fs::create_directory(root);
  auto legacy = hm::stitching::transaction_snapshot_readable(root, kind);
  bool ok = expect(legacy.ok() && *legacy, "Legacy completed roots without journals must allow advisory snapshots");
  auto marked = hm::stitching::mark_transaction_recovery_pending(root, kind);
  auto pending = hm::stitching::transaction_snapshot_readable(root, kind);
  ok &= expect(marked.ok() && pending.ok() && !*pending, "Pending recovery must decline advisory reads");
  ok &= expect(hm::stitching::complete_transaction_recovery(root, kind).ok(), "Cannot finish advisory marker fixture");
  auto complete = hm::stitching::transaction_snapshot_readable(root, kind);
  ok &= expect(complete.ok() && *complete, "Completed protocol roots must allow advisory snapshots");
  const fs::path journal = root / ("hstream-" + name + "-ABC123");
  fs::create_directory(journal);
  std::ofstream(journal / "state") << "PREPARED\n";
  const auto original_time = fs::last_write_time(journal / "state");
  auto interrupted = hm::stitching::transaction_snapshot_readable(root, kind);
  ok &= expect(
      interrupted.ok() && !*interrupted && fs::exists(journal / "state") &&
          fs::last_write_time(journal / "state") == original_time,
      "Unmarked possible journals must remain untouched and require explicit recovery");
  fs::remove_all(journal);
  const fs::path marker = root / (".hstream-" + name + "-recovery-pending");
  std::ofstream(root / "unrelated-empty-file");
  fs::create_symlink(root / "unrelated-empty-file", marker);
  auto linked = hm::stitching::transaction_snapshot_readable(root, kind);
  ok &= expect(!linked.ok() && fs::is_symlink(marker), "Advisory snapshots must not follow recovery marker symlinks");
  fs::remove(marker);
  for (int index = 0; index < 4097; ++index)
    std::ofstream(root / ("entry-" + std::to_string(index)));
  auto bounded = hm::stitching::transaction_snapshot_readable(root, kind);
  ok &= expect(bounded.ok() && !*bounded, "Advisory legacy/changed-directory inspection must have a fixed entry bound");
  fs::remove_all(root);
  return ok;
}

bool exercise_directory_removal_retry(const fs::path& root, const char* failure) {
  const fs::path directory = root / (std::string("removal-retry-") + failure);
  fs::create_directory(directory);
  const auto owned = hm::stitching::write_owned_directory_marker(directory, "journal_version", "2\n");
  std::ofstream(directory / "payload") << "transaction payload\n";
  const bool disappearing_entry = std::string(failure) == "disappearing";
  bool removed_late_entry = !disappearing_entry;
  std::thread late_entry_cleanup;
  if (disappearing_entry) {
    late_entry_cleanup = std::thread([&]() {
      const fs::path entry = directory / ".injected-concurrent-entry";
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
      std::error_code error;
      while (std::chrono::steady_clock::now() < deadline) {
        if (fs::exists(entry, error)) {
          std::this_thread::sleep_for(std::chrono::milliseconds(30));
          removed_late_entry = fs::remove(entry, error) && !error;
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    });
  }
  ::setenv("HM_TEST_TRANSACTION_RMDIR_FAILURE", disappearing_entry ? "nonempty" : failure, 1);
  const auto removed = hm::stitching::remove_owned_directory(directory, "journal_version", "2\n");
  ::unsetenv("HM_TEST_TRANSACTION_RMDIR_FAILURE");
  if (late_entry_cleanup.joinable())
    late_entry_cleanup.join();
  bool ok = expect(owned.ok(), "retry fixture must have a durable ownership marker");
  if (std::string(failure) == "transient" || disappearing_entry) {
    ok &= expect(
        removed.ok() && removed_late_entry && !fs::exists(directory),
        "transient ENOTEMPTY or a disappearing late entry must finish cleanup without deleting new entries");
    if (!ok)
      std::cerr << failure << " cleanup status: " << removed << '\n';
    return ok;
  }
  const auto retained = hm::stitching::owned_directory_marker_matches(directory, "journal_version", "2\n");
  ok &= expect(
      !removed.ok() && retained.ok() && *retained && !fs::exists(directory / "payload"),
      "failed final directory removal must restore ownership after deleting transaction payloads");
  if (std::string(failure) == "nonempty") {
    ok &= expect(
        absl::IsAborted(removed) && fs::is_regular_file(directory / ".injected-concurrent-entry"),
        "cleanup must fail without deleting an entry that appeared after payload removal");
  } else {
    ok &= expect(
        absl::IsInternal(removed),
        "persistent ENOTEMPTY must stop after bounded retries rather than reporting successful cleanup");
  }
  const auto resumed = hm::stitching::remove_owned_directory(directory, "journal_version", "2\n");
  ok &= expect(resumed.ok() && !fs::exists(directory), "restored ownership must allow a later cleanup to finish");
  if (!ok)
    std::cerr << failure << " cleanup status: " << removed << "; resumed status: " << resumed << '\n';
  return ok;
}

bool exercise_busy_nfs_entry(const fs::path& root, bool nested) {
  const fs::path directory = root / (nested ? "busy-nfs-nested" : "busy-nfs-root");
  const fs::path contents = nested ? directory / "previous" : directory;
  fs::create_directories(contents);
  const auto owned = hm::stitching::write_owned_directory_marker(directory, "journal_version", "2\n");
  const std::string tombstone_name = ".nfs000000000000000100000001";
  const fs::path tombstone = contents / tombstone_name;
  std::ofstream(tombstone) << "previously unlinked marker\n";
  bool removed_tombstone = false;
  std::thread release_tombstone;
  if (!nested) {
    release_tombstone = std::thread([&]() {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
      std::error_code error;
      while (std::chrono::steady_clock::now() < deadline) {
        if (!fs::exists(directory / "journal_version", error) && !error) {
          std::this_thread::sleep_for(std::chrono::milliseconds(30));
          removed_tombstone = fs::remove(tombstone, error) && !error;
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    });
  }
  ::setenv("HM_TEST_TRANSACTION_BUSY_NFS_ENTRY", tombstone_name.c_str(), 1);
  const auto removed = hm::stitching::remove_owned_directory(directory, "journal_version", "2\n");
  ::unsetenv("HM_TEST_TRANSACTION_BUSY_NFS_ENTRY");
  if (release_tombstone.joinable())
    release_tombstone.join();
  bool ok = expect(owned.ok(), "busy NFS fixture must have a durable ownership marker");
  if (nested) {
    const auto retained = hm::stitching::owned_directory_marker_matches(directory, "journal_version", "2\n");
    ok &= expect(
        absl::IsAborted(removed) && fs::is_regular_file(tombstone) && retained.ok() && *retained,
        "a busy nested NFS tombstone must exhaust the emptiness wait while preserving the entry and ownership");
    fs::remove(tombstone);
    const auto resumed = hm::stitching::remove_owned_directory(directory, "journal_version", "2\n");
    ok &= expect(
        resumed.ok() && !fs::exists(directory), "nested cleanup must resume after the NFS reader releases its file");
    if (!resumed.ok())
      std::cerr << "Nested NFS resumed cleanup status: " << resumed << '\n';
  } else {
    ok &= expect(
        removed.ok() && removed_tombstone && !fs::exists(directory),
        "a pre-existing busy NFS tombstone must be left for its reader to release before removing its parent");
  }
  if (!ok)
    std::cerr << "Busy NFS cleanup status (nested=" << nested << "): " << removed << '\n';
  return ok;
}

std::string file_bytes(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

// A rollback copy at or below kMaximumCopiedSnapshotBytes never asks for a
// reflink, which a server may hold back for seconds on a file it has just been
// given; a larger one asks once and is copied where the filesystem has none.
bool exercise_rollback_copy_size_rule(const fs::path& root) {
  const fs::path directory = root / "rollback-size-rule";
  fs::create_directory(directory);
  const auto write_fixture = [](const fs::path& path, uint64_t size) {
    {
      std::ofstream(path, std::ios::binary) << "saved configuration\n";
    }
    fs::resize_file(path, size);
    fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read);
    fs::last_write_time(path, fs::file_time_type::clock::now() - std::chrono::hours(1));
  };
  const auto copy_matches = [](const fs::path& source, const fs::path& copy) {
    std::error_code error;
    return fs::is_regular_file(copy, error) && file_bytes(copy) == file_bytes(source) &&
        fs::status(copy).permissions() == fs::status(source).permissions() &&
        fs::last_write_time(copy) == fs::last_write_time(source);
  };
  bool ok = true;
  const fs::path small = directory / "config.yaml";
  write_fixture(small, 4096);
  const fs::path at_limit = directory / "seam_file.png";
  write_fixture(at_limit, hm::stitching::kMaximumCopiedSnapshotBytes);
  uint64_t before = hm::stitching::snapshot_reflink_requests_for_testing();
  // What a rollback source may be at most: twice the limit under test.
  const size_t maximum_bytes = 2 * hm::stitching::kMaximumCopiedSnapshotBytes;
  const auto small_copy = hm::stitching::snapshot_regular_file_for_rollback(
      small, directory / "previous-config.yaml", false, maximum_bytes);
  const auto limit_copy = hm::stitching::snapshot_regular_file_for_rollback(
      at_limit, directory / "previous-seam.png", false, maximum_bytes);
  ok &= expect(
      small_copy.ok() && limit_copy.ok() && hm::stitching::snapshot_reflink_requests_for_testing() == before,
      "a rollback copy at or below the size limit must not ask for a reflink");
  ok &= expect(
      copy_matches(small, directory / "previous-config.yaml") &&
          copy_matches(at_limit, directory / "previous-seam.png"),
      "a copied rollback file must keep its bytes, mode and modification time");
  // A compressed coordinate map of a large canvas, 40 MB, is under the limit: it is written
  // moments before a reframe or a second solve snapshots it.
  const fs::path compressed_map = directory / "mapping_0000_x.tif";
  write_fixture(compressed_map, 40ULL * 1024 * 1024);
  before = hm::stitching::snapshot_reflink_requests_for_testing();
  const auto map_copy = hm::stitching::snapshot_regular_file_for_rollback(
      compressed_map, directory / "previous-mapping_x.tif", false, maximum_bytes);
  ok &= expect(
      map_copy.ok() && hm::stitching::snapshot_reflink_requests_for_testing() == before &&
          copy_matches(compressed_map, directory / "previous-mapping_x.tif"),
      "a rollback copy of a compressed coordinate map must not ask for a reflink");

  const fs::path large = directory / "mapping_0000.tif";
  write_fixture(large, hm::stitching::kMaximumCopiedSnapshotBytes + 1);
  before = hm::stitching::snapshot_reflink_requests_for_testing();
  const auto large_copy = hm::stitching::snapshot_regular_file_for_rollback(
      large, directory / "previous-mapping.tif", false, maximum_bytes);
  ok &= expect(
      large_copy.ok() && hm::stitching::snapshot_reflink_requests_for_testing() == before + 1,
      "a rollback copy above the size limit must ask for a reflink exactly once");
  ok &= expect(
      copy_matches(large, directory / "previous-mapping.tif"),
      "a large rollback file must keep its bytes, mode and modification time with or without a reflink");
  if (!ok)
    std::cerr << "size rule statuses: " << small_copy << "; " << limit_copy << "; " << large_copy << '\n';
  fs::remove_all(directory);
  return ok;
}

} // namespace

int main() {
  bool ok = true;
  const fs::path root = fs::temp_directory_path() / ("transaction-state-test-" + std::to_string(::getpid()));
  fs::remove_all(root);
  fs::create_directories(root);

  ok &= expect(
      exercise_marker_protocol(root, hm::stitching::TransactionJournalKind::kRink),
      "rink recovery markers must scan legacy/pending roots and skip steady-state roots");
  ok &= expect(
      exercise_marker_protocol(root, hm::stitching::TransactionJournalKind::kStitch),
      "stitch recovery markers must scan legacy/pending roots and skip steady-state roots");

  ok &= exercise_advisory_snapshot(root, hm::stitching::TransactionJournalKind::kStitch);
  ok &= exercise_advisory_snapshot(root, hm::stitching::TransactionJournalKind::kRink);

  ::setenv("HM_TEST_FORCE_TRANSACTION_RECOVERY_SCAN", "1", 1);
  auto forced = hm::stitching::transaction_recovery_scan_required(root, hm::stitching::TransactionJournalKind::kRink);
  ::unsetenv("HM_TEST_FORCE_TRANSACTION_RECOVERY_SCAN");
  ok &= expect(forced.ok() && *forced, "test override must force compatibility recovery scanning");

  const fs::path owned = root / "hstream-stitch-ABC123";
  fs::create_directory(owned);
  const auto awaiting = hm::stitching::publish_transaction_state(owned, "AWAITING_CONFIG\n");
  std::ifstream state_file(owned / "state");
  std::string state;
  std::getline(state_file, state);
  state_file.close();
  ok &= expect(awaiting.ok() && state == "AWAITING_CONFIG", "selection publication must durably enter AWAITING_CONFIG");
  ok &= expect(!hm::stitching::publish_transaction_state(owned, "UNKNOWN\n").ok(), "unknown journal states must fail");
  std::ofstream(owned / "first") << "first\n";
  std::ofstream(owned / "second") << "second\n";
  auto owner_status = hm::stitching::write_owned_directory_marker(owned, "journal_version", "2\n");
  auto pinned_root = hm::stitching::PinnedDirectory::Open(root, "transaction cleanup test root");
  auto pinned_owned = pinned_root.ok()
      ? pinned_root->OpenChild(owned.filename().string(), "owned transaction cleanup test directory")
      : absl::StatusOr<std::optional<hm::stitching::PinnedDirectory>>(pinned_root.status());
  ::setenv("HM_TEST_TRANSACTION_CLEANUP_INTERRUPT_AFTER_ENTRY", "1", 1);
  const auto interrupted_cleanup = pinned_owned.ok() && pinned_owned->has_value()
      ? hm::stitching::remove_pinned_directory(
            *pinned_root, owned.filename().string(), **pinned_owned, "journal_version")
      : pinned_owned.status();
  ::unsetenv("HM_TEST_TRANSACTION_CLEANUP_INTERRUPT_AFTER_ENTRY");
  ok &= expect(
      owner_status.ok() && !interrupted_cleanup.ok() && fs::is_regular_file(owned / "journal_version"),
      "interrupted cleanup must retain visible work-directory ownership until payload deletion completes");
  const auto resumed_cleanup = pinned_owned.ok() && pinned_owned->has_value()
      ? hm::stitching::remove_pinned_directory(
            *pinned_root, owned.filename().string(), **pinned_owned, "journal_version")
      : pinned_owned.status();
  ok &= expect(resumed_cleanup.ok() && !fs::exists(owned), "owned visible work-directory cleanup must be resumable");

  const fs::path candidate = root / "candidate-game";
  fs::create_directories(candidate / "_hockeymon");
  std::ofstream(candidate / "_hockeymon/config.yaml") << "owner: candidate\n";
  std::ofstream(candidate / "_hockeymon/panorama.tif") << "private calibration\n";
  std::ofstream(candidate / "input.mp4") << "private input alias\n";
  auto candidate_pin = pinned_root->OpenChild(candidate.filename().string(), "candidate cleanup test");
  ::setenv("HM_TEST_TRANSACTION_CLEANUP_INTERRUPT_AFTER_ENTRY", "1", 1);
  const auto candidate_interrupted = hm::stitching::remove_pinned_directory(
      *pinned_root, candidate.filename().string(), **candidate_pin, "_hockeymon/config.yaml");
  ::unsetenv("HM_TEST_TRANSACTION_CLEANUP_INTERRUPT_AFTER_ENTRY");
  ok &= expect(
      !candidate_interrupted.ok() && fs::is_regular_file(candidate / "_hockeymon/config.yaml"),
      "interrupted candidate deletion must retain nested ownership");
  const auto candidate_resumed = hm::stitching::remove_pinned_directory(
      *pinned_root, candidate.filename().string(), **candidate_pin, "_hockeymon/config.yaml");
  ok &= expect(candidate_resumed.ok() && !fs::exists(candidate), "nested candidate deletion must resume");

  fs::create_directory(candidate);
  fs::create_directory_symlink(root, candidate / "_hockeymon");
  candidate_pin = pinned_root->OpenChild(candidate.filename().string(), "linked candidate cleanup test");
  const auto linked_candidate = hm::stitching::remove_pinned_directory(
      *pinned_root, candidate.filename().string(), **candidate_pin, "_hockeymon/config.yaml");
  ok &= expect(
      !linked_candidate.ok() && fs::is_symlink(candidate / "_hockeymon"),
      "candidate cleanup must reject linked ownership directories without traversing them");
  fs::remove_all(candidate);

  ok &= exercise_directory_removal_retry(root, "transient");
  ok &= exercise_directory_removal_retry(root, "disappearing");
  ok &= exercise_directory_removal_retry(root, "nonempty");
  ok &= exercise_directory_removal_retry(root, "exhausted");
  ok &= exercise_busy_nfs_entry(root, false);
  ok &= exercise_busy_nfs_entry(root, true);
  ok &= exercise_rollback_copy_size_rule(root);

  const fs::path invalid = root / ".hstream-rink-recovery-pending";
  fs::remove(invalid);
  fs::create_directory(invalid);
  auto malformed =
      hm::stitching::transaction_recovery_scan_required(root, hm::stitching::TransactionJournalKind::kRink);
  ok &= expect(!malformed.ok(), "non-regular recovery markers must fail closed");

  if (ok) {
    std::error_code error;
    fs::remove_all(root, error);
    if (error) {
      std::cerr << "Unable to remove test fixture " << root << ": " << error.message() << '\n';
      ok = false;
    }
  } else {
    std::cerr << "Keeping failed test fixture for inspection: " << root << '\n';
  }
  return ok ? 0 : 1;
}
