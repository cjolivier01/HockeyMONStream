#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "yaml-cpp/yaml.h"

#include "hstream/src/libs/onnx/ExecutionProvider.h"
#include "hstream/src/libs/stitching/CameraSourceStart.h"
#include "hstream/src/libs/stitching/ControlPointMatcher.h"
#include "hstream/src/libs/stitching/InputLens.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"

namespace hm::game_operation {
struct Asking;
}

namespace hm::stitching {

struct StitchCameraConfiguration {
  std::string id{"gopro-mission-1"};
  std::string display_name{"GoPro Mission 1"};
  double horizontal_fov{127.2};
  double vertical_fov{95.0};
  StitchInputLens input_lens;
  // Explicit recording-mode constraints for automatic fallback selection.
  // Profiles without a complete match remain manual choices.
  std::map<std::string, std::vector<std::string>> metadata_match;
};

struct StitchCameraSelection {
  std::string configuration{"gopro-mission-1"};
  double horizontal_fov{127.2};
  double vertical_fov{95.0};
  StitchInputLens input_lens;
  // Missing policies retain the old selector behavior: Auto imports both,
  // named/manual profiles import neither. Geometry equality deliberately does
  // not include policy: changing provenance alone does not rebuild maps.
  std::optional<bool> auto_fov;
  std::optional<bool> auto_lens;
  // Keyed by the first selected chapter's workspace-relative path (or an
  // explicitly selected absolute path). This binds optics before Left/Right
  // orientation is known without confusing discovery order with camera roles.
  StitchInputCameras input_cameras;
  CameraSourceStarts input_start_times;
  bool automatic_fov() const {
    return auto_fov.value_or(configuration == "auto");
  }
  bool automatic_lens() const {
    return auto_lens.value_or(configuration == "auto");
  }
  StitchCameraSelection for_source(const std::string& source) const {
    auto result = *this;
    result.input_cameras.clear();
    const auto found = input_cameras.find(source);
    if (found == input_cameras.end())
      return result;
    const auto& camera = found->second;
    result.horizontal_fov = camera.horizontal_fov;
    result.vertical_fov = camera.vertical_fov;
    result.input_lens = camera.input_lens;
    if (!camera.configuration.empty()) {
      result.configuration = camera.configuration;
      result.auto_fov = camera.auto_fov;
      result.auto_lens = camera.auto_lens;
    } else {
      if (camera.auto_fov.has_value())
        result.auto_fov = camera.auto_fov;
      if (camera.auto_lens.has_value())
        result.auto_lens = camera.auto_lens;
    }
    return result;
  }
  bool same_source_frames(const StitchCameraSelection& other) const {
    return input_start_times == other.input_start_times && FrameFlips(input_cameras) == FrameFlips(other.input_cameras);
  }
  bool requires_lens_mapping() const {
    if (input_cameras.empty())
      return input_lens != StitchInputLens{};
    const auto& first = input_cameras.begin()->second;
    for (const auto& [source, camera] : input_cameras)
      if (camera.input_lens != StitchInputLens{} || camera.horizontal_fov != first.horizontal_fov ||
          camera.vertical_fov != first.vertical_fov)
        return true;
    return false;
  }
  bool has_automatic_optics() const {
    if (input_cameras.empty())
      return automatic_fov() || automatic_lens();
    for (const auto& [source, _] : input_cameras) {
      const auto camera = for_source(source);
      if (camera.automatic_fov() || camera.automatic_lens())
        return true;
    }
    return false;
  }
  bool same_automation(const StitchCameraSelection& other, bool include_frozen = false) const {
    if (automatic_fov() != other.automatic_fov() || automatic_lens() != other.automatic_lens())
      return false;
    for (const auto* cameras : {&input_cameras, &other.input_cameras})
      for (const auto& [source, _] : *cameras) {
        if (include_frozen) {
          const auto a = input_cameras.find(source), b = other.input_cameras.find(source);
          const auto af = a == input_cameras.end() ? std::optional<bool>{} : a->second.frozen;
          const auto bf = b == other.input_cameras.end() ? std::optional<bool>{} : b->second.frozen;
          if (af != bf)
            return false;
        }
        const auto left = for_source(source), right = other.for_source(source);
        if (left.configuration != right.configuration || left.automatic_fov() != right.automatic_fov() ||
            left.automatic_lens() != right.automatic_lens())
          return false;
      }
    return true;
  }

  bool operator==(const StitchCameraSelection& other) const {
    if (input_start_times != other.input_start_times)
      return false;
    if (!input_cameras.empty() && !other.input_cameras.empty())
      return input_cameras == other.input_cameras;
    return configuration == other.configuration && horizontal_fov == other.horizontal_fov &&
        vertical_fov == other.vertical_fov && input_lens == other.input_lens && input_cameras == other.input_cameras;
  }
  bool operator!=(const StitchCameraSelection& other) const {
    return !(*this == other);
  }
};

struct StitchProjectionFraming {
  bool auto_fov{false};
  double horizontal_fov{180.0};
  bool auto_canvas{true};
  bool auto_crop{false};
  // Hugin camera-space yaw, pitch, roll, applied before projection. Unlike
  // post_stitch_rotate_degrees this levels the rays, not the finished bitmap.
  std::array<double, 3> rotation_degrees{0.0, 0.0, 0.0};
  // Fractions of the full projected canvas: left, right, top, bottom.
  // A non-full crop and auto_crop are mutually exclusive.
  std::array<double, 4> crop{0.0, 1.0, 0.0, 1.0};

  // Persistence metadata only: omitted/null YAML rotation inherits the selected
  // rink default. Generation claims and equality still use the resolved angles.
  // Set false when an editor accepts an explicit game override.
  bool rotation_inherited{false};

  bool has_leveling_rotation() const {
    return rotation_degrees[1] != 0.0 || rotation_degrees[2] != 0.0;
  }

  bool operator==(const StitchProjectionFraming& other) const {
    return auto_fov == other.auto_fov && horizontal_fov == other.horizontal_fov && auto_canvas == other.auto_canvas &&
        auto_crop == other.auto_crop && rotation_degrees == other.rotation_degrees && crop == other.crop;
  }
  bool operator!=(const StitchProjectionFraming& other) const {
    return !(*this == other);
  }
};

struct StitchRinkConfiguration {
  std::string id;
  std::string display_name;
  // One rotation of the registered camera pair, not per-camera corrections.
  std::array<double, 3> rotation_degrees{0.0, 0.0, 0.0};
  // Empty when the venue does not override stitching.rink_mask_frame_time_default.
  std::string rink_mask_frame_time;
};

// Definitions live in stitching.rink_configs in the shared baseline. An empty
// stitching.rink_config selects no venue default (legacy zero rotation).
absl::StatusOr<std::vector<StitchRinkConfiguration>> read_stitch_rink_configurations(const YAML::Node& config);
absl::StatusOr<std::string> read_stitch_rink_selection(const YAML::Node& config);
// Venue-independent ice-mask frame from stitching.rink_mask_frame_time_default,
// read from the supplied document or, when it omits the key, from the bundled
// baseline. There is no compiled-in default: a missing key is an error.
absl::StatusOr<std::string> read_rink_mask_frame_time_default(const YAML::Node& config);
// Resolves the direct setting, then the selected rink's override, then the
// configured default above.
absl::StatusOr<std::string> read_rink_mask_frame_time(const YAML::Node& config);
bool restore_generated_rink_mask_frame_time(YAML::Node& config);
absl::StatusOr<bool> materialize_rink_mask_frame_time(YAML::Node& config, const YAML::Node& effective);
// Runtime workers read game-private YAML. Preserve noncanonical effective rink
// context there only as generated state, restoring prior private intent before
// the next layered config load. Returns whether the document changed.
bool restore_generated_stitch_rink_context(YAML::Node& config);
absl::StatusOr<bool> materialize_stitch_rink_context(YAML::Node& config, const YAML::Node& effective);

// Restore saved private intent only when the complete generated backend tuple
// still matches. Shared by CLI loading and experiment configuration.
bool restore_generated_stitching_backend_choices(YAML::Node& config);

// Resolves stitching.control_point_matcher. The default ships in
// configs/baseline.yaml and any overlay may override it. There is no
// compiled-in matcher, so a baseline that omits the key is a configuration
// error rather than a silent fallback.
//
// A layer that declares the matcher resolves without touching the filesystem.
// A layer that inherits it reads `baseline` when supplied; otherwise this
// LOADS the process baseline through hm::baseline_config::load(), which
// resolves HM_CONFIG_ROOT, runfiles, or /opt/hstream/configs and parses
// the file.
// Callers holding a merged or baseline document should pass it.
absl::StatusOr<ControlPointMatcher> resolve_control_point_matcher(
    const YAML::Node& config,
    const YAML::Node& baseline = YAML::Node());

// Resolves stitching.canvas_renderer from the supplied document, or from the
// bundled baseline when the document has no such key. There is no compiled-in
// renderer: a baseline without the key is a configuration error, and so is any
// value but "native" and "hugin", null included. See CanvasRenderer for why
// this setting belongs to no claim, provenance or reframe identity.
absl::StatusOr<CanvasRenderer> read_canvas_renderer(const YAML::Node& config);

// Saved UI budgets override the canonical setting; absent overlays inherit the
// required bundled baseline value. Explicit runtime environment overrides are
// handled by the caller.
absl::StatusOr<int> read_control_point_limit(const YAML::Node& config);

absl::StatusOr<ControlPointFiltering> read_control_point_filtering(const YAML::Node& config);
void write_control_point_filtering(YAML::Node& config, ControlPointFiltering filtering);
bool restore_generated_control_point_filtering(YAML::Node& config);
absl::StatusOr<bool> materialize_control_point_filtering(YAML::Node& config, const YAML::Node& effective);

absl::StatusOr<ControlPointSelection> read_control_point_selection(const YAML::Node& config);
// Only for an existing saved calibration/workspace. A missing mode predates
// the switch; a frozen generation claim takes precedence over today's default.
absl::StatusOr<ControlPointSelection> read_saved_control_point_selection(const YAML::Node& config);
// A bare game uses the saved mode only for a completed calibration.
absl::StatusOr<ControlPointSelection> read_game_control_point_selection(const YAML::Node& config);
bool restore_generated_control_point_selection(YAML::Node& config);
absl::StatusOr<bool> materialize_control_point_selection(YAML::Node& config, const YAML::Node& effective);

absl::StatusOr<ControlPointResolution> read_control_point_resolution(const YAML::Node& config);
bool restore_generated_control_point_resolution(YAML::Node& config);
absl::StatusOr<bool> materialize_control_point_resolution(YAML::Node& config, const YAML::Node& effective);

absl::StatusOr<hm::onnx::ExecutionProvider> read_control_point_execution_provider(const YAML::Node& config);
bool restore_generated_control_point_execution_provider(YAML::Node& config);
absl::StatusOr<bool> materialize_control_point_execution_provider(YAML::Node& config, const YAML::Node& effective);

struct StitchingBackendChoices {
  std::string control_point_matcher;
  std::string mapping_backend;
  std::string projection;
  bool run_autooptimizer{false};
  std::vector<double> projection_parameters;
  StitchProjectionFraming projection_framing;
  StitchCameraSelection camera;
  ControlPointResolution control_point_resolution{DefaultControlPointResolution()};
  hm::onnx::ExecutionProvider control_point_execution_provider{hm::onnx::ExecutionProvider::kCuda};
  std::string calibration_frame_selection_fingerprint;
  std::string manual_control_point_fingerprint;
  ControlPointFiltering control_point_filtering;
  ControlPointSelection control_point_selection{ControlPointSelection::kLegacy};
};

// Generated exact-pair plans are optional. Loading existing maps only validates
// the plan's contents/fingerprint; source files are checked when extracting a new
// generation, so an archive remains playable after its original media moves.
absl::StatusOr<std::string> player_frame_selection_fingerprint(const YAML::Node& config);
// Empty means automatic matching; nonempty identifies an immutable edited set.
absl::StatusOr<std::string> manual_control_point_fingerprint(const YAML::Node& config);
// Full scan/handoff provenance, including the baseline camera geometry.
absl::StatusOr<std::string> player_frame_source_context(const YAML::Node& config, uint64_t anchor_ns);
// Replay retains the frozen plan when solve geometry changes. Physical media,
// ordered chapters, synchronization and the saved anchor must still match.
absl::Status validate_player_frame_selection_sources(const YAML::Node& config);

// Camera configuration definitions live in the shared baseline under
// stitching.camera_configs. A game selects one with stitching.camera_config
// and can override either source-image FOV under stitching.camera_fov.
absl::StatusOr<std::vector<StitchCameraConfiguration>> read_stitch_camera_configurations(const YAML::Node& config);
absl::StatusOr<StitchCameraSelection> read_stitch_camera_selection(const YAML::Node& config);
void write_stitch_camera_selection(YAML::Node& config, const StitchCameraSelection& selection);
// Keep explicit components while retaining a frozen automatic snapshot.
StitchCameraSelection merge_stitch_camera_snapshot(
    StitchCameraSelection snapshot,
    const StitchCameraSelection& current);
std::string stitch_input_camera_key(const std::filesystem::path& game, const std::filesystem::path& source);
absl::StatusOr<media::FrameFlip> SourceFrameFlip(
    const CameraFrameFlips& flips,
    const std::filesystem::path& game,
    const std::vector<std::string>& chapters);
absl::StatusOr<std::array<StitchCameraOptics, 2>> resolve_stitch_input_camera_order(
    const std::filesystem::path& game,
    const YAML::Node& config,
    const StitchCameraSelection& camera);

// Projection parameters are stored under
// stitching.projection_parameters.<canonical-projection-name>. Missing entries
// use libpano/Hugin defaults. The full map is validated on every read so a
// malformed inactive projection cannot become active later without detection.
absl::StatusOr<std::vector<double>> read_stitch_projection_parameters(
    const YAML::Node& config,
    StitchProjection projection);
void write_stitch_projection_parameters(
    YAML::Node& config,
    StitchProjection projection,
    const std::vector<double>& parameters);

// Controls how pano_modify frames the selected projection. AUTO options ask
// Hugin to recompute that property; disabled options preserve the optimizer's
// corresponding PTO setting. horizontal_fov is used only when auto_fov=false.
// Explicit projection_framing.rotation_degrees overrides the selected rink's
// rotation. Missing/null rotation inherits that rink, or zero without a rink.
absl::StatusOr<StitchProjectionFraming> read_stitch_projection_framing(const YAML::Node& config);
void write_stitch_projection_framing(YAML::Node& config, const StitchProjectionFraming& framing);
absl::Status ValidateStitchProjectionFraming(
    StitchProjection projection,
    const std::vector<double>& projection_parameters,
    const StitchProjectionFraming& framing);

// Serializes every read-modify-write operation on a game's config.yaml.
class GameConfigLock final {
 public:
  ~GameConfigLock();

  GameConfigLock(const GameConfigLock&) = delete;
  GameConfigLock& operator=(const GameConfigLock&) = delete;

  static absl::StatusOr<std::unique_ptr<GameConfigLock>> Acquire(const std::filesystem::path& game_dir);

  // Returns Unavailable instead of waiting when another config transaction is active. With `asking`, the request
  // for the game's exclusive admission and the one for the configuration's lock are each made again as it says
  // while that lock is held. An advisory read asks for its shared admission once, whatever `asking` is.
  static absl::StatusOr<std::unique_ptr<GameConfigLock>> TryAcquire(
      const std::filesystem::path& game_dir,
      bool advisory_read = false,
      hm::game_operation::Asking* asking = nullptr);

 private:
  friend class GameConfigTransactionLock;
  struct Admission;
  GameConfigLock(int descriptor, std::unique_ptr<Admission> admission);

  int descriptor_{-1};
  std::unique_ptr<Admission> admission_;
};

// Acquires the config lock followed by the rink-publication lock and recovers
// any interrupted rink transaction before a config reader observes YAML.
class GameConfigTransactionLock final {
 public:
  ~GameConfigTransactionLock();

  GameConfigTransactionLock(const GameConfigTransactionLock&) = delete;
  GameConfigTransactionLock& operator=(const GameConfigTransactionLock&) = delete;

  static absl::StatusOr<std::unique_ptr<GameConfigTransactionLock>> Acquire(const std::filesystem::path& game_dir);

  // Verify the exact operation and its durable stop request using the admission lock already held.
  absl::Status RequireActiveOperation(const std::string& token) const;

  // Returns Unavailable instead of waiting when either publication lock is
  // active. Interrupted rink transactions are recovered before success. With
  // `asking`, each of its three requests that is refused because its lock is
  // held is made again as it says.
  static absl::StatusOr<std::unique_ptr<GameConfigTransactionLock>> TryAcquire(
      const std::filesystem::path& game_dir,
      hm::game_operation::Asking* asking = nullptr);

  // Optional readers acquire the same locks without recovering journals. Returns
  // Unavailable when a writer or possible interrupted transaction owns the state.
  static absl::StatusOr<std::unique_ptr<GameConfigTransactionLock>> TryAcquireSnapshot(
      const std::filesystem::path& game_dir,
      bool* recovery_required = nullptr);

 private:
  struct State;
  explicit GameConfigTransactionLock(std::unique_ptr<State> state);

  std::unique_ptr<State> state_;
};

// Durably replaces config.yaml. The caller must hold GameConfigLock while
// constructing contents from the previous config and until this returns.
absl::Status publish_game_config(const std::filesystem::path& game_dir, const std::string& contents);

// Durably replaces one named file without exposing a truncated/partial
// generation to concurrent readers.
absl::Status publish_named_file(const std::filesystem::path& path, const std::string& contents);

// Durably publishes config.yaml while removing every rink_mask_*.png and,
// when requested, the stitched calibration snapshot as one recoverable
// generation. The caller must hold GameConfigTransactionLock. Returns the
// number of artifacts removed.
absl::StatusOr<size_t> publish_game_config_without_rink_masks(
    const std::filesystem::path& game_dir,
    const std::string& contents,
    bool remove_stitched_snapshot = false);

// Recover an externally reformatted legacy plan from its retained frames in this document only.
absl::StatusOr<bool> recover_player_frame_selection(const std::filesystem::path& game_dir, YAML::Node& config);

enum class PlayerFrameSelectionRead { kRecoverAndPublish, kDeferRecovery };

// Loads game/_hockeymon/config.yaml while holding the config/rink transaction
// lock. Other locations are rejected; a missing file is an empty optional node.
// Advisory readers never recover or rewrite calibration state and may inspect a
// workflow-owned game. A pending transaction returns Unavailable.
absl::StatusOr<std::optional<YAML::Node>> load_game_config_file(
    const std::filesystem::path& config_path,
    bool advisory_read = false,
    PlayerFrameSelectionRead selection_read = PlayerFrameSelectionRead::kRecoverAndPublish);

// Requires the supplied document to contain the expected pending stitching
// invalidation. Callers use this while holding GameConfigTransactionLock so
// validation and a dependent mutation share one transaction.
absl::Status validate_pending_stitching_invalidation(
    const YAML::Node& config,
    const std::string& expected_invalidation_id);

// Binds the ordered camera chapters, synchronization and orientation used to capture calibration frames.
absl::StatusOr<std::string> CalibrationCameraFingerprint(const YAML::Node& config);
absl::Status ValidateCalibrationCameraFingerprint(const YAML::Node& config, const std::string& expected);

// A solve may inherit its reference time without creating a game-level override.
std::optional<std::string> bound_stitch_frame_time(const YAML::Node& saved);
// The explicitly saved selection takes precedence over the owner's inherited reference.
std::optional<std::string> saved_stitch_frame_time(const YAML::Node& saved);

// Freeze the reference on a pending solve and check it before capture. A zero
// reference takes its first pair from Playback start; a negative multi-pair solve wraps there.
// Both operations use the full backend claim already reserved for this owner.
absl::Status bind_stitching_capture_reference(
    YAML::Node& game,
    const std::string& owner,
    int64_t reference_ns,
    uint64_t playback_start_ns);
absl::Status validate_stitching_capture_reference(
    const YAML::Node& game,
    const std::string& owner,
    int64_t reference_ns,
    uint64_t playback_start_ns);

// Accepts the same generation while it is pending or after it has completed.
// Long-lived runtime artifact owners use this to regenerate downstream data
// until a newer invalidation replaces their generation ID.
absl::Status validate_stitching_generation_owner(const YAML::Node& config, const std::string& expected_invalidation_id);

// Loads and validates config_path without acquiring another lock. The caller
// must hold GameConfigTransactionLock so validation and its dependent artifact
// publication cannot be separated by a newer invalidation.
absl::Status validate_pending_stitching_invalidation_file_locked(
    const std::filesystem::path& config_path,
    const std::string& expected_invalidation_id);

absl::Status validate_stitching_generation_owner_file_locked(
    const std::filesystem::path& config_path,
    const std::string& expected_invalidation_id);

// Rejects Hugin publication while a live stitched-output generation owns the
// current artifacts. The caller must hold GameConfigTransactionLock.
absl::Status validate_no_pending_live_stitched_output_authorization_file_locked(
    const std::filesystem::path& config_path);

// Process-start and Linux boot identities prevent a crashed live controller
// from retaining publication authority and fence PID reuse across reboots.
absl::StatusOr<std::string> current_live_stitched_output_owner_process();
absl::StatusOr<bool> live_stitched_output_owner_process_is_active(std::string_view identity);
absl::StatusOr<bool> live_stitched_output_authorization_is_active(const YAML::Node& config);

// Claims one immutable algorithm tuple for a pending/completed calibration
// generation. A concurrent process may share the generation only when it uses
// the same effective choices.
absl::Status reserve_stitching_backend_generation(
    const std::filesystem::path& game_dir,
    const std::string& expected_invalidation_id,
    const StitchingBackendChoices& expected_choices);

// Adds or validates the immutable backend claim in a document that already
// contains the matching worker-visible tuple. The caller must hold
// GameConfigTransactionLock and publish this document before releasing it so
// the claim and tuple can never become separate config generations.
absl::Status reserve_stitching_backend_generation_in_config(
    YAML::Node& config,
    const std::string& expected_invalidation_id,
    const StitchingBackendChoices& expected_choices);

// Validates both the immutable generation claim and the worker-visible
// stitching tuple. The file variant requires GameConfigTransactionLock.
absl::Status validate_stitching_backend_generation(
    const YAML::Node& config,
    const std::string& expected_invalidation_id,
    const StitchingBackendChoices& expected_choices);
absl::Status validate_stitching_backend_generation_file_locked(
    const std::filesystem::path& config_path,
    const std::string& expected_invalidation_id,
    const StitchingBackendChoices& expected_choices);

// Replaces only the shared projection rotation owned by an in-flight NONA
// calibration, updating the worker-visible tuple and its immutable generation
// claim in one config transaction. The returned tuple is the value subsequent
// artifact publication must validate.
absl::StatusOr<StitchingBackendChoices> apply_stitching_leveling_rotation(
    const std::filesystem::path& game_dir,
    const std::string& expected_invalidation_id,
    const StitchingBackendChoices& expected_choices,
    const std::array<double, 3>& rotation_degrees);

// Identifies the projected camera geometry independently of crop and output scaling.
// Empty means the project cannot establish a reusable crop decision.
std::string projection_crop_geometry(const std::string& pto, const StitchProjectionFraming& framing);
bool projection_crop_reviewed(const YAML::Node& config, const std::string& geometry);
void write_projection_crop_review(YAML::Node& config, const std::string& geometry);
absl::StatusOr<StitchingBackendChoices> apply_stitching_crop_selection(
    const std::filesystem::path& game_dir,
    const std::string& expected_invalidation_id,
    const StitchingBackendChoices& expected_choices,
    const StitchProjectionFraming& framing,
    const std::string& geometry);

// Applies only changes made between baseline and desired to latest. This is a
// three-way merge for independently owned config paths, not a conflict
// resolver: when both owners change the same path, desired wins.
YAML::Node apply_game_config_diff(const YAML::Node& baseline, const YAML::Node& desired, const YAML::Node& latest);

// Reverses baseline back to desired without overwriting a newer update to the
// same path. Sequence entries restored by the rollback are merged with newer
// entries instead of replacing them.
YAML::Node merge_game_config_rollback(const YAML::Node& baseline, const YAML::Node& desired, const YAML::Node& latest);

} // namespace hm::stitching
