#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/stitching/CalibrationMatches.h"
#include "hstream/src/libs/stitching/GameConfig.h"

struct StitchingExperimentSettings {
  int control_points{0};
  int frame_count{0};
  std::string stitch_frame_time;
  std::optional<std::array<double, 3>> rink_rotation_degrees;
  // An explicit size is frozen for this solve; legacy nullopt retains config inheritance.
  std::optional<std::string> control_point_resolution;
  // Explicit immutable replacement; nullopt requests automatic matching.
  std::optional<std::string> manual_control_points;
  // Frozen automatic matcher; legacy nullopt retains config inheritance.
  std::optional<std::string> control_point_matcher;
  // Full source optics frozen for this candidate; old records inherit their saved config.
  std::optional<hm::stitching::StitchCameraSelection> camera;
  std::optional<hm::stitching::ControlPointFiltering> control_point_filtering;
  // Frozen when queued; later playback edits do not alter an existing scan.
  std::optional<std::string> player_scan_playback_start;
  // Null only for older saved records; every newly queued solve freezes a mode.
  std::optional<std::string> control_point_selection;
};

struct StitchingExperimentWorkspace {
  std::filesystem::path root;
  std::filesystem::path game_directory;
  std::string game_id;
  std::string invalidation_id;
  StitchingExperimentSettings settings;
};

// Creates an isolated game whose media entries are read-only symlinks to the
// selected game. Calibration output is therefore private to one candidate.
absl::StatusOr<StitchingExperimentWorkspace> CreateStitchingExperimentWorkspace(
    const std::filesystem::path& source_game_directory,
    const std::filesystem::path& experiment_root,
    const StitchingExperimentSettings& settings,
    int sequence);

// Worker-staged source snapshots may alias stable media outside the snapshot.
// Every symlink target must be a regular file explicitly authorized by the
// caller. Directory symlinks are forbidden; desktop creation keeps its stricter
// selected-game containment policy above. Automatic optics resolve only after
// playlist linking; explicit camera edits refresh a previously frozen snapshot.
absl::StatusOr<StitchingExperimentWorkspace> CreateStagedStitchingExperimentWorkspace(
    const std::filesystem::path& source_game_directory,
    const std::filesystem::path& experiment_root,
    const StitchingExperimentSettings& settings,
    int sequence,
    const std::vector<std::filesystem::path>& authorized_media,
    bool refresh_camera_metadata);

// Copies a generation-validated main/candidate workspace for a fresh automatic
// solve. Explicit media links remain bound to their original regular files.
absl::StatusOr<StitchingExperimentWorkspace> CreateStitchingExperimentEditableCopy(
    const StitchingExperimentWorkspace& source,
    const std::filesystem::path& experiment_root,
    int sequence);

// Private successor for a workflow attempt. Preserves the exact generation,
// frozen inputs and maps; copies owned files and links only admitted source
// media. The predecessor remains immutable and usable by parallel siblings.
absl::StatusOr<StitchingExperimentWorkspace> SnapshotStitchingExperimentWorkspace(
    const StitchingExperimentWorkspace& source,
    const std::filesystem::path& destination_root);

// Saves edited correspondences as a new candidate. The inspected source owner
// and match snapshot must still agree; the original candidate is unchanged.
absl::StatusOr<StitchingExperimentWorkspace> CreateEditedStitchingExperimentWorkspace(
    const StitchingExperimentWorkspace& source,
    const std::filesystem::path& experiment_root,
    const std::string& expected_match_snapshot,
    const hm::stitching::CalibrationMatchSet& edited,
    int sequence);

// Returns the saved immutable selection for this count, or an empty string when
// a different count explicitly requests new frames. Same-count anchor conflicts
// and malformed plans are errors; this query does not require source media.
absl::StatusOr<std::string> ReusableStitchingExperimentSelectionFingerprint(
    const std::filesystem::path& game_directory,
    const StitchingExperimentSettings& settings,
    bool advisory_read = false);

// Describes the current main calibration for read-only inspection/preview.
// An uncalibrated game with no frozen plan returns no row.
absl::StatusOr<std::optional<StitchingExperimentWorkspace>> MainStitchingExperimentWorkspace(
    const std::filesystem::path& game_directory,
    const StitchingExperimentSettings& displayed_settings,
    bool advisory_read = false);

// After the runner and its helpers stop, validates the generation and durably
// marks the private calibration complete before offering preview or promotion.
absl::Status CompleteStitchingExperimentWorkspace(
    const StitchingExperimentWorkspace& experiment,
    bool require_ice_mask = false);

struct StitchingExperimentPlayerSelection {
  bool available{false};
  std::string diagnostic;
};

// Validates a completed scan against its baseline and current media, then saves
// the immutable selection in the still-pending candidate. Unavailable coverage
// is a successful quality result; malformed/stale reports remain errors.
absl::StatusOr<StitchingExperimentPlayerSelection> PreparePlayerSelectedStitchingExperiment(
    const StitchingExperimentWorkspace& baseline,
    const StitchingExperimentWorkspace& candidate,
    const std::filesystem::path& report_path,
    int search_duration_seconds = 60);

// Reuses an already frozen selection, including one whose subsequent solve
// failed. Validates its source bindings and the pending destination without
// requiring the original scoring geometry to match this candidate's solve.
absl::Status ReuseStitchingExperimentPlayerSelection(
    const StitchingExperimentWorkspace& source,
    const StitchingExperimentWorkspace& candidate);

struct StitchingExperimentSelectedFrame {
  uint64_t timeline_ns{0};
  std::array<std::string, 2> camera_paths;
  std::array<uint64_t, 2> source_pts_ns{};
  std::array<double, 2> source_seconds{};
  std::array<uint64_t, 2> decoded_sequences{};
  size_t eligible_people{0};
  std::array<size_t, 3> size_band_counts{};
  double quality{0};
  std::vector<uint16_t> coverage;
  std::array<std::filesystem::path, 2> thumbnails;
  // Generation-owned combined stills: matched endpoints, then endpoints + lines.
  // Missing files are expected for legacy rows or pairs that failed matching.
  std::array<std::filesystem::path, 2> match_images;
};

struct StitchingExperimentFrameInspection {
  bool player_selected{false};
  size_t expected_pair_count{0};
  uint64_t anchor_ns{0};
  std::string fingerprint;
  std::string source_validation;
  std::vector<StitchingExperimentSelectedFrame> frames;
};

// The inspector shows three apparent-size bands in the baseline panorama grid.
// These are image-space scoring cells, never distances or raw-camera overlays.
inline constexpr unsigned kStitchingExperimentCoverageColumns = 16;
inline constexpr unsigned kStitchingExperimentCoverageRows = 9;
inline constexpr std::array<const char*, 3> kStitchingExperimentCoverageColors{"#0000ff", "#008000", "#808000"};

// Reads the highlighted candidate's captured ordinary frames or frozen player
// selection, including partial captures from a failed solve. Thumbnail paths
// are confined to its private bounded inspection set.
absl::StatusOr<StitchingExperimentFrameInspection> InspectStitchingExperimentFrames(
    const StitchingExperimentWorkspace& experiment);

// A render-time seam blend chosen while comparing candidates. Not a calibration input, so it is
// applied on top of the selection config rather than copied out of the experiment's own config.
struct StitchingExperimentBlend {
  std::string mode;
  std::optional<double> feather_fraction;
};

// What Use selected answers when the candidate does not belong to the game any more: the game's
// recordings, or the calibration settings its operator saved, are not the ones the candidate was
// made from. Stream Studio's experiment session says the same sentence for the same refusal.
inline constexpr char kStitchingExperimentBelongsElsewhere[] =
    "The selected calibration belongs to different inputs or geometry";

// Builds the exact config document published by selection. Exposed so the
// geometry invalidation contract can be checked without generating images.
// A candidate made from the game carries the game's calibration inputs as its
// operator had last saved them (hm::stitching::RecordSavedStitchingCalibrationInputs).
// Selection is refused with the sentence above when the game's record is no
// longer that one, whether or not a calibration has completed since. For a
// game without a record the inputs its settings hold are compared instead,
// while its calibration is not complete: a saved change then waits for its
// calibration, and a candidate made before it does not supply one. A candidate
// without the record is selected as before: one made by an earlier build, a
// copy of one, or a copy of the Main calibration's row of a game that keeps
// none.
//
// With `record_game_inputs` a game without a record takes one at the
// selection: its own inputs as its settings held them before it, whatever the
// candidate carries. The settings hold the selected candidate's frame policy
// afterwards, and the record keeps the next candidate made under the earlier
// settings, this one again, and one made after the selection answering to the
// same inputs. The desktop passes true. Stream Studio's job passes false: the
// game it promotes into is a document its service staged, and the service
// compares a candidate with its project itself.
absl::StatusOr<std::string> BuildStitchingExperimentSelectionConfig(
    const std::filesystem::path& experiment_config,
    const std::filesystem::path& game_config,
    const std::optional<StitchingExperimentBlend>& blend = std::nullopt,
    bool record_game_inputs = true);

// Publishes the already-generated candidate maps/seam without recalibrating,
// then updates only stitching-owned config and invalidates dependent rink data.
// `record_game_inputs` as above.
absl::Status PromoteStitchingExperiment(
    const StitchingExperimentWorkspace& experiment,
    const std::filesystem::path& game_directory,
    const std::optional<StitchingExperimentBlend>& blend = std::nullopt,
    bool record_game_inputs = true);
