#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

#include "absl/status/statusor.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "yaml-cpp/yaml.h"

namespace hm::stitching {

struct StitchingReframeIntent {
  std::string source_generation;
  std::optional<std::string> source_bound_reference;
  std::optional<uint64_t> source_playback_start_ns;
  std::string desired_owner;
  std::array<std::string, 2> source_image_sha256;
  HuginProject::CanvasProvenance source_provenance;
  StitchingBackendChoices desired_choices;
  size_t desired_max_output_width{0};
  // Resolved on the execution host during validation, never frozen in desired_view.
  size_t runtime_max_canvas_dimension{0};
};

// The reference retained by the pending view's original solve, if both owner IDs match.
std::optional<std::string> BoundStitchingReframeSourceReference(const YAML::Node& config);

// Presence includes malformed non-null records, which must fail validation
// before any caller attempts ordinary cleanup or matching.
bool HasStitchingReframeIntent(const YAML::Node& config);
void ClearStitchingReframeIntent(YAML::Node& config);

// An explicit Clean Stitching or a forced restart supersedes a pending view
// edit: its caller is about to delete the alignment that edit would have
// reused, which the cleanup refuses to do while the edit is pending. The
// desktop's Clean, the NVIDIA `hstream-cli --clean` and `--force-reconfigure`,
// and the browser's Clean all cancel through here. Takes the artifact and config locks
// itself, in that order. Clears the intent and the cleanup mark its plan
// recorded, and publishes. `expected_state` is the caller's own reading of
// hstream_ui.stitching_calibration: when the saved one differs the result is
// Aborted and nothing is written. A live output owner also keeps the pending view.
// Returns the published private config, or nothing when no edit was pending.
absl::StatusOr<std::optional<YAML::Node>> CancelStitchingReframeIntent(
    const std::filesystem::path& game_directory,
    const YAML::Node& expected_state);

// The edit that cancellation makes, on a document its caller read under the
// artifact and config locks and publishes itself: clears the intent and the
// cleanup mark its plan recorded. The ROCm `hstream-cli --clean` holds both
// locks from its checks to its last write and cancels through here.
void CancelStitchingReframeIntentLocked(YAML::Node& config);

// All Locked operations require artifact -> config locks held by the caller.
// Inputs are effective configurations. Missing values inherit the shared
// baseline and user config; explicit game/runtime values always take priority.
// Capture a completed alignment before editing it, or retain an existing
// intent's original source while replacing its desired view and owner.
// false means no reframe is needed, an explicit solve input changed, or no
// completed source has ever existed. A requested geometry change with an
// unsupported/unverifiable completed source fails instead of rerunning a solve.
// This only mutates desired_private; the caller publishes it atomically with
// the matching pending owner. Earlier input/features invalidations stay ordinary.
// An optional output distinguishes changed solve inputs from an unchanged view
// when false is returned. Callers staging a reset must invalidate those inputs.
absl::StatusOr<bool> PrepareStitchingReframeIntentLocked(
    const std::filesystem::path& game_directory,
    const YAML::Node& before_effective,
    const YAML::Node& desired_effective,
    const std::string& desired_owner,
    YAML::Node& desired_private,
    bool* solve_inputs_changed = nullptr);

// Same transaction with already resolved, frozen effective documents. Does not
// reopen the process user's mutable defaults. Used by shared launch staging.
// review_unchanged_view retains the alignment for a promoted experiment whose
// optional leveling/crop review must run at Play, even without a view edit.
absl::StatusOr<bool> PrepareResolvedStitchingReframeIntentLocked(
    const std::filesystem::path& game_directory,
    const YAML::Node& before_effective,
    const YAML::Node& desired_effective,
    const std::string& desired_owner,
    YAML::Node& desired_private,
    bool* solve_inputs_changed = nullptr,
    bool review_unchanged_view = false);

// Revalidate source artifacts/stills, retained selected inputs, current owner,
// and the solve/framing snapshots. Host limits are resolved at validation time.
// Does not decode original recordings or acquire another lock. Failure never
// authorizes an ordinary full solve.
absl::StatusOr<StitchingReframeIntent> ValidateStitchingReframeIntentLocked(
    const std::filesystem::path& game_directory,
    const YAML::Node& effective_config);

// SHA-256 of a regular file's bytes as lowercase hex: the digest a reframe
// request records for each still, and the one the leveling and crop dialogs
// compare. Refuses an empty file, one larger than `maximum_bytes`, anything
// that is not a regular file and, unless asked to follow it, a symbolic link.
// Fails when the file changes while it is read.
absl::StatusOr<std::string> FileSha256(
    const std::filesystem::path& path,
    std::optional<uint64_t> maximum_bytes = std::nullopt,
    bool follow_symlink = false);

} // namespace hm::stitching
