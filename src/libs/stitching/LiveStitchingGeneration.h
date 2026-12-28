#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include <yaml-cpp/yaml.h>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

namespace hm::stitching {

struct LiveOutputEpoch;

// Shared by preset saving and private web-run staging. Hugin alignment and maps
// remain reusable; output pixels, masks and scoreboard geometry must regenerate.
int invalidate_rotation_dependent_artifacts(YAML::Node& config);

struct SavedRotationStage {
  std::string source_generation;
  std::string desired_generation;
  std::string hugin_generation;
  bool changed{false};
};

// Why the web's controls staging cannot take a saved game's `rink` key, or OK.
// A live rotation's authorization belongs to the process that wrote it: each
// of its seven keys is refused by name. The publication of the turned output's
// rink mask removes those seven and leaves
// `stitched_output_pending_scoreboard_polygon_invalidated`, which says that the
// rotation retired saved scoreboard corners. No process owns that record and a
// completed game holds it, so it is admitted. A staging that changes the
// output then retires it with the output; one that does not leaves it in the
// staged copy, where the launcher drops it with the saved rink mask if the
// launch plays another rotation than the mask's output. Any other
// `stitched_output_pending_*` key is refused until it is named with one or the
// other. `staging` begins the refusal's text.
absl::Status refuse_pending_stitched_output_key(std::string_view key, std::string_view staging);

// Operates only on a caller-owned private game copy. Never adopts a process-bound
// live authorization, and refuses the record of retired scoreboard corners with
// it: see the loop. Validates the exact completed generation before writing.
absl::StatusOr<SavedRotationStage> stage_saved_stitched_output_rotation(
    const std::string& game_dir,
    const std::string& source_generation,
    double post_stitch_rotate_degrees);

// Validate a foreign runtime request against the exact loaded calibration and
// the UI-owned pending authorization without committing it before backend ack.
absl::Status validate_live_output_epoch(
    const std::string& game_dir,
    const LiveOutputEpoch& epoch,
    const std::string& loaded_hugin_generation,
    std::string* output_generation = nullptr);

struct LiveStitchedOutputAuthorization {
  std::string pending_generation;
  std::string authorization_id;
  bool invalidate_scoreboard{false};
  std::string scoreboard_property_value;

  explicit operator bool() const {
    return !pending_generation.empty() && !authorization_id.empty();
  }
};

// Retires an authorization whose owning process is no longer active. The
// completed generation's saved scoreboard geometry is restored before the
// pending chain is removed. Returns true when config was reconciled.
absl::StatusOr<bool> reconcile_inactive_live_stitched_output_authorization(const std::string& game_dir);
// Apply the same recovery to an unpublished document under the Hugin and config transaction locks.
absl::StatusOr<bool> reconcile_inactive_live_stitched_output_locked(
    const std::filesystem::path& root,
    YAML::Node& config);

// Standalone cleanup can retire abandoned output in its private document. A live owner refuses cleanup.
absl::Status reconcile_stitching_cleanup_output_locked(const std::filesystem::path& root, YAML::Node& config);

// Authorizes one exact live rotation generation. The authorization preserves
// the completed generation's Hugin identity and dimensions and records the
// pending generation without invalidating completed-generation geometry. A
// later call supersedes an earlier authorization.
absl::StatusOr<LiveStitchedOutputAuthorization> authorize_live_stitched_output_rotation(
    const std::string& game_dir,
    double post_stitch_rotate_degrees,
    const std::string& authorization_id);

// Rolls back an abandoned authorization only when both its generation and
// unique epoch still own the pending slot. Returns the predecessor restored by
// the rollback, if any.
absl::StatusOr<std::optional<LiveStitchedOutputAuthorization>> rollback_live_stitched_output_rotation(
    const std::string& game_dir,
    const std::string& pending_generation,
    const std::string& authorization_id);

// Invalidates geometry after the backend accepts a previously authorized live
// rotation. Publication of the exact generation is also accepted as an
// idempotent completion because that transaction performs the same invalidation.
absl::Status commit_live_stitched_output_rotation(
    const std::string& game_dir,
    const std::string& pending_generation,
    const std::string& authorization_id);

} // namespace hm::stitching
