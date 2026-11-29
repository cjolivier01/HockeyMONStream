#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "src/apps/hstream-ui/StitchingExperimentBackend.h"

inline constexpr size_t kMaximumStoredStitchingExperiments = 1024;
inline constexpr size_t kMaximumStitchingExperimentCatalogBytes = 4 * 1024 * 1024;

struct StitchingExperimentStore {
  std::filesystem::path directory;
  std::filesystem::path game_directory;
  // Open reports interrupted explicit discard without resuming it. Keep the
  // Discard action available; ordinary catalog operations reject pending data.
  bool discard_pending{false};
};

struct StoredStitchingExperiment {
  StitchingExperimentWorkspace workspace;
  // queued, running, scan, frozen, complete, failed or quarantined. This records
  // intent, not proof that an old process has stopped or artifacts are complete.
  std::string state;
  std::string selection_fingerprint;
  std::string artifact_generation_id;
  int64_t process_session_id{0};
  std::string process_token;
  std::string reservation_token;
  // Remote ownership survives disappearance of every local PID. Only the
  // workflow supervisor can reconcile it after verified backend retirement.
  std::string workflow_id;
  bool workflow_active{false};
  std::filesystem::path workflow_directory;
  std::string result_attempt_id;
  std::optional<StitchingExperimentWorkspace> result_workspace;
  std::string selection_attempt_id;
  std::optional<StitchingExperimentWorkspace> selection_workspace;
  // Queue/dependency sequence numbers are local to workspace.root (session).
  int sequence{0};
  int baseline_sequence{0};
  int selection_owner_sequence{0};
  std::string baseline_workspace_key;
  std::string selection_owner_workspace_key;
  std::string saved_selection_fingerprint;
  // SHA-256 of the source config snapshot copied when this row was prepared.
  // Legacy rows leave this empty and cannot authorize a fresh baseline scan.
  std::string source_config_revision;
  int scan_duration_seconds{60};
  bool requires_ice_mask{false};
  std::string failure;
  // Zero creates a record; successful Save updates this value. Stale updates
  // fail rather than overwriting another dialog's more recent row state.
  uint64_t revision{0};
};

inline const StitchingExperimentWorkspace& ResolvedStitchingExperimentWorkspace(const StoredStitchingExperiment& row) {
  return row.result_workspace   ? *row.result_workspace
      : row.selection_workspace ? *row.selection_workspace
                                : row.workspace;
}

struct StitchingExperimentCatalog {
  std::vector<StoredStitchingExperiment> experiments;
  // Count -> sessions/<session-id>/<candidate-game-id>, never an absolute path.
  std::map<int, std::string> selected_by_count;
  // Read-only fallback for counts without a selected owner or reservation:
  // the most recently inserted main-derived frozen row, including queued rows.
  // Process ownership and input integrity still require validation before reuse.
  std::map<int, std::string> retained_by_count;
};

// Call these outside artifact/config transactions. Only the catalog lock is
// acquired; config validation reads bounded atomically published snapshots.
// All experiment data stays inside the selected game until explicit discard.
// Strict: a history saved for another directory, or one that does not validate,
// is an error. Workflow tasks use this while they own the game.
absl::StatusOr<StitchingExperimentStore> OpenStitchingExperimentStore(const std::filesystem::path& game_directory);

struct StitchingExperimentStoreOpening {
  StitchingExperimentStore store;
  // Empty when the saved history opened as it was. Otherwise this call kept it
  // aside and started an empty one: why, and where it was kept, worded for the
  // operator.
  std::string notice;
  // Where this call kept that history; empty with an empty notice.
  std::filesystem::path kept;
  // Every history kept because it could not be used, including one kept by
  // this call. Nothing deletes them: a kept copy may hold rows whose runners
  // were never confirmed stopped.
  std::vector<std::filesystem::path> unusable;
};

// The dialog's entry point, so that it always has a working store. A history
// whose saved data cannot be used from here is renamed aside, unread and
// unmodified, and an empty one is published in its place: one saved for
// another directory (the game was renamed, moved or copied), a catalog that
// does not validate, a missing workspace, or a store or sessions path that is
// not a directory. Rows name their game directory in workflow paths, media
// links, frame selections and match bundles, so a history cannot yet follow
// its game. Nothing happens while any operation owns the game, and filesystem
// failures are returned unchanged.
absl::StatusOr<StitchingExperimentStoreOpening> OpenOrRecoverStitchingExperimentStore(
    const std::filesystem::path& game_directory);
// Advisory reads use a nonblocking shared lock and inspect only the committed
// index. Workspace directories are validated on the normal action path.
absl::StatusOr<StitchingExperimentCatalog> LoadStitchingExperimentStore(
    const StitchingExperimentStore& store,
    bool advisory = false);
// A main-derived row remains durable if main changes before completion; a
// superseded authoritative_main_fingerprint only fills an unclaimed count when
// main moved to another count. Existing defaults/reservations remain unchanged.
// The supplied fingerprint must match the row itself.
absl::Status SaveStitchingExperiment(
    const StitchingExperimentStore& store,
    StoredStitchingExperiment& experiment,
    bool publish_selection = false,
    const std::string& authoritative_main_fingerprint = {});

// Preview ownership is separate from immutable distributed adoption. Only the
// exact local experiment supervisor may change these two process fields on an
// inactive, completed workflow row. Stopped requires exact shutdown proof from
// that supervisor; scientific state, result references and history are retained.
absl::Status RecordStitchingExperimentPreview(
    const StitchingExperimentStore& store,
    StoredStitchingExperiment& experiment,
    int64_t process_session_id,
    const std::string& process_token,
    bool stopped = false);

// The caller must prove this exact persisted process session/token has stopped.
// Reconciles only process intent and failure status through revision CAS; retains
// selections/reservations without reading possibly corrupt workspace config.
absl::Status MarkStitchingExperimentProcessStopped(
    const StitchingExperimentStore& store,
    StoredStitchingExperiment& experiment,
    const std::string& failure);

// A reservation prevents duplicate baseline/scan work for a new count. Its token
// is a group nonce, independent of individual runner process/session tokens.
// Returns the existing frozen record when this count has already been selected,
// including a retained main snapshot saved after a dialog queued its scan;
// nullopt means this owner now holds an idempotent reservation. Another live or
// unconfirmed owner conflicts until explicitly released after shutdown proof.
absl::StatusOr<std::optional<StoredStitchingExperiment>> ReserveStitchingExperimentFrameCount(
    const StitchingExperimentStore& store,
    int frame_count,
    int64_t anchor_ns,
    const StitchingExperimentWorkspace& owner_workspace,
    const std::string& reservation_token);
absl::Status ReleaseStitchingExperimentFrameCount(
    const StitchingExperimentStore& store,
    int frame_count,
    const StitchingExperimentWorkspace& owner_workspace,
    const std::string& reservation_token);

// The UI must first obtain explicit discard confirmation and prove shutdown.
// Persisted active/quarantined processes block deletion. Removes only the owned
// experiment directory; promoted main-game bundles/artifacts remain untouched.
absl::Status DiscardStitchingExperimentStore(const StitchingExperimentStore& store);

// Explicit removal of stopped queued, failed, recovered frozen, or completed rows
// and their files. Completed rows require allow_completed after the UI confirms
// all affected results; this is checked against the current catalog under lock,
// so a stale queued row cannot bypass confirmation. Refuses active/quarantined
// process intent and surviving dependencies.
// Removed non-queued owners' count selections/reservations are forgotten atomically;
// queued owners must release their reservations first. Main data is untouched.
absl::Status RemoveStitchingExperiments(
    const StitchingExperimentStore& store,
    const std::vector<std::string>& workspace_keys,
    bool allow_completed = false);
