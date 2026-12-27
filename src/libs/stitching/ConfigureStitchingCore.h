#pragma once

#include "hstream/src/libs/stitching/CalibrationFrameExif.h"
#include "hstream/src/libs/stitching/FieldMaskArtifact.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/ImuSynchronization.h"
#include "hstream/src/libs/stitching/LiveStitchingGeneration.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"

/* clang-format off */
#include "hstream/src/libs/common/StatusMacros.h"
/* clang-format on */

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "opencv2/core/mat.hpp"
#include "yaml-cpp/node/node.h"

namespace hm {
namespace stitching {
// Rebuild only the stitched view from the saved optimized alignment. Requires
// a validated pending reframe intent; errors never authorize a new solve.
// canvas_renderer is the caller's resolved stitching.canvas_renderer: the
// Configurator's layered value reaches here through the stitcher. A caller that
// names none gets the game's own configuration and then the bundled baseline.
absl::Status reframe_stitching(
    const std::string& game_dir,
    const std::string& expected_invalidation_id,
    const std::function<bool()>& is_cancelled,
    size_t max_output_width,
    const std::optional<CanvasRenderer>& canvas_renderer = std::nullopt,
    const std::string& expected_camera_fingerprint = {});

struct RinkProfile;

// Advisory desktop/browser preview reads reuse the exact saved generation and
// output geometry when available.
// `cancelled` is first consulted after `project`, `preview` and, for a saved
// game, its saved masks have been read and the artifact lock that read takes
// has been released; none of them is touched again afterwards.
// ProjectionCropDialog relies on that order: once the estimate has asked, the
// dialog lets it go on alone and removes the preview files, and whoever saves
// or reopens the editor next takes the lock.
absl::StatusOr<std::array<double, 4>> EstimatePanoramaCrop(
    const std::filesystem::path& game,
    const std::filesystem::path& project,
    const std::filesystem::path& preview,
    const std::function<bool()>& cancelled = {},
    cv::Mat* ice_mask = nullptr);

class SynchronizationAudioAhead;

struct Synchronization {
  // Actual frame number
  double video1_frame_offset{0};
  // Actual frame number
  double video2_frame_offset{0};
};

struct StitchingCanvasSize {
  size_t width{0};
  size_t height{0};
};

struct ValidatedStitchingArtifacts {
  StitchingCanvasSize canvas_size;
  std::string generation_id;
  std::string artifact_revision;
  bool content_validated{false};
  size_t max_output_width{0};
  std::optional<size_t> max_canvas_dimension;
};

class StitchingArtifactLoadSnapshot {
 public:
  struct Impl;
  ~StitchingArtifactLoadSnapshot();
  StitchingArtifactLoadSnapshot(StitchingArtifactLoadSnapshot&& other) noexcept;
  StitchingArtifactLoadSnapshot& operator=(StitchingArtifactLoadSnapshot&& other) noexcept;
  StitchingArtifactLoadSnapshot(const StitchingArtifactLoadSnapshot&) = delete;
  StitchingArtifactLoadSnapshot& operator=(const StitchingArtifactLoadSnapshot&) = delete;

  const std::filesystem::path& directory() const;
  absl::Status verify() const;

  explicit StitchingArtifactLoadSnapshot(std::unique_ptr<Impl> impl);

 private:
  std::unique_ptr<Impl> impl_;

  friend absl::StatusOr<struct LockedStitchingArtifacts> lock_validated_stitching_artifacts(
      const std::string& game_dir,
      size_t max_output_width);
};

struct LockedStitchingArtifacts {
  std::optional<StitchSourceSizes> source_sizes;
  std::unique_ptr<HuginProject::ArtifactLock> artifact_lock;
  std::unique_ptr<StitchingArtifactLoadSnapshot> load_snapshot;
  StitchingCanvasSize canvas_size;
  std::string generation_id;
  std::string artifact_revision;
  bool content_validated{false};
  // Only from lock_stitching_artifacts_for_stitcher: what the in-process render that published
  // this generation encoded its maps and seam from. The snapshot then holds no files and its
  // directory is empty; LoadControlMasks fills the stitcher's masks from these images.
  std::shared_ptr<const PanoramaRendered> rendered;
};

struct LockedCanvasRegenerationCheck {
  std::unique_ptr<HuginProject::ArtifactLock> artifact_lock;
  bool artifacts_compatible{false};
  bool requires_regeneration{false};
};

// Invoked only for bounded offline calibration after generation preflight.
// The producer owns its source until the synchronous calibration call returns.
// Keeping capture lazy prevents readback from already superseded generations.
using CalibrationImageWriter = std::function<absl::Status(const std::filesystem::path&)>;
using CalibrationImageReader = std::function<absl::StatusOr<cv::Mat>()>;
struct CalibrationFrameInput {
  CalibrationImageWriter left;
  CalibrationImageWriter right;
  CalibrationFrameSource left_source;
  CalibrationFrameSource right_source;
  std::filesystem::path left_image;
  std::filesystem::path right_image;
  // Seeked offline writers report the physical PTS of the frame they decoded.
  std::shared_ptr<std::array<CalibrationFrameSource, 2>> decoded_sources;
  // The image a writer would encode, as cv::imwrite takes it (8-bit BGR or
  // BGRA, 16-bit BGR), without the file. When every captured pair of a set has
  // its two readers, calibration matches from memory, encodes only the stills
  // of a pair a solve attempt is given, or every still where something keeps
  // them, and calls no writer, so those pairs need none. It calls a
  // reader on the thread that called configure_stitching, never on a worker,
  // and again when a still it did not keep has to be written. Any other set
  // goes through the writers and the files, and needs both writers of every
  // captured pair.
  CalibrationImageReader left_reader;
  CalibrationImageReader right_reader;
  const CalibrationFrameSource& source(size_t camera) const {
    return decoded_sources ? decoded_sources->at(camera) : camera == 0 ? left_source : right_source;
  }
};

// Retains one ordinary calibration pair for private experiment inspection. CPU
// images are the stills already loaded for feature matching, never video readback.
// Pairs must be published in order; the atomic manifest lists only complete pairs
// and belongs to the current invalidation owner. Unknown source metadata has an
// empty path and must not be presented as a known timestamp by readers.
absl::Status write_stitching_calibration_frame_inspection(
    const std::string& game_dir,
    const std::string& expected_invalidation_id,
    size_t index,
    size_t expected_pair_count,
    const std::array<cv::Mat, 2>& images,
    const std::array<CalibrationFrameSource, 2>& sources);

absl::StatusOr<Synchronization> calculate_stitching_synchronization(
    const std::string& video1,
    const std::string& video2,
    SynchronizationMethod method = SynchronizationMethod::kAudio);

// Effective offsets include each source trim plus synchronization's residual.
// Audio a caller began to read before it knew the cameras' sides
// (Synchronization.h) is taken from `audio_ahead`.
absl::StatusOr<Synchronization> calculate_stitching_synchronization(
    const std::vector<std::string>& left,
    const std::vector<std::string>& right,
    const std::array<double, 2>& source_starts,
    SynchronizationMethod method,
    SynchronizationAudioAhead* audio_ahead = nullptr);

absl::StatusOr<bool> is_stitching_configured(const std::string& game_dir, size_t max_output_width = 0);

// Content-validates one artifact generation, normalizes its seam, and retains
// the publication lock. This authoritative validation never accepts a cached
// metadata snapshot.
// A null artifact_lock denotes a valid game directory without configured artifacts.
absl::StatusOr<LockedStitchingArtifacts> lock_validated_stitching_artifacts(
    const std::string& game_dir,
    size_t max_output_width = 0);

// Performs authoritative validation and creates a private stable snapshot for
// a loader that cannot consume the already-pinned artifact descriptors.
absl::StatusOr<LockedStitchingArtifacts> lock_stitching_artifacts_for_load(
    const std::string& game_dir,
    size_t max_output_width = 0);

// lock_stitching_artifacts_for_load for the live stitcher's own load, on either
// GPU backend. When this process rendered and published the generation in
// process for a caller that asked for its images, which the stitcher's own
// configure and reframe calls do (HuginProject::RenderedImagesRequest), and
// nothing has changed it since, the load is handed the renderer's
// images (LockedStitchingArtifacts::rendered) instead of a snapshot of the
// files: the published sidecar names the id and fingerprint of that render
// with its bindings unchanged, under the artifact lock, and the checks on the
// published files that do not decode them still run. The images are what the
// published bytes were encoded from, not a decode of those bytes; what was
// published is checked again by verify(), which compares the sidecar and the
// bindings where metadata is trusted and, where it is not, hashes the
// published files and compares that hash and the sidecar's id instead. A
// stitcher stage calls it through VerifyLoadedControlMasks
// (ControlMaskImages.h), which loads once more, from the files, when that
// hash does not match. One load gets the images; a later one, another
// process, and any generation that was published, rolled back or rewritten in
// between load from the files. A call that does not take them releases them
// once it holds the artifact lock, so they are never kept past the stitcher's
// next load.
// HM_STITCH_HANDOFF=0 in the environment makes every load do that.
absl::StatusOr<LockedStitchingArtifacts> lock_stitching_artifacts_for_stitcher(
    const std::string& game_dir,
    size_t max_output_width = 0);

// How many times a load snapshot in this process emptied a copy it had begun
// in order to start it again. Tests only. That happens only after the
// filesystem was asked to make the copy and did not finish it; a file that
// was just created is never truncated (expose_regular_snapshot_artifact says
// why).
uint64_t stitch_snapshot_destination_resets_for_testing();

// Performs metadata/header preflight for Configurator sizing and field-mask
// planning. The plugin must still call lock_validated_stitching_artifacts
// immediately before loading the mapping payloads.
absl::StatusOr<LockedStitchingArtifacts> lock_preflight_stitching_artifacts(
    const std::string& game_dir,
    size_t max_output_width = 0,
    const std::optional<ValidatedStitchingArtifacts>& previously_validated = std::nullopt);

// Validates only parser byte/type bounds needed by legacy seam repair while
// holding the artifact lock. Missing placement TIFFs return NotFound.
absl::Status validate_stitch_seam_repair_artifact_bounds(const std::string& game_dir);

absl::StatusOr<StitchingCanvasSize> stitching_canvas_size(const std::string& game_dir, size_t max_output_width = 0);

absl::StatusOr<bool> stitching_artifacts_exceed_live_canvas_limit(
    const std::string& game_dir,
    size_t max_output_width = 0);

absl::StatusOr<bool> stitching_artifacts_require_canvas_regeneration(
    const std::string& game_dir,
    size_t max_output_width = 0);

// Retains the reviewed Hugin generation while a caller transactionally clears
// canvas-dependent cache data using Hugin -> config lock ordering.
absl::StatusOr<LockedCanvasRegenerationCheck> lock_canvas_regeneration_check(
    const std::string& game_dir,
    size_t max_output_width = 0);

bool can_configure_stitching(const YAML::Node& config);

// Loads paired GoPro Mission KB4 lens profiles for calibration-time AKAZE matching. A missing profile is optional;
// malformed or incomplete existing profiles fail closed.
absl::StatusOr<AkazeMatchingCalibration> load_akaze_matching_calibration(
    const std::filesystem::path& game_dir,
    const std::array<media::FrameFlip, 2>& flips = {});

// Resolves the immutable backend tuple consumed by a calibration worker. This
// reader must not mutate the shared yaml-cpp document while traversing it.
absl::StatusOr<StitchingBackendChoices> read_stitching_backend_choices(const YAML::Node& config);

// Candidate-specific alignment failures can use another sampled frame. Once
// the backend accepts a candidate's geometry, failures are terminal
// operational errors and must be returned without replacing their cause with
// a non-overlap summary.
bool should_retry_stitching_calibration_candidate(const absl::Status& status, bool alignment_complete);

struct StitchingCalibrationMatchCandidate {
  size_t index{0};
  size_t accepted_match_count{0};
  std::vector<FeatureMatch> selected;
  bool pooled{false};
};

// Each input is one successfully matched pair, already capped by the matcher.
// Try their additive union first, then individual pairs by accepted-match count.
// No second control-point cap is applied to the union.
std::vector<StitchingCalibrationMatchCandidate> make_stitching_calibration_match_candidates(
    std::vector<StitchingCalibrationMatchCandidate> frame_candidates);

// Opens one selector response without following links or blocking on special
// files. NotFound means the atomically published response is not present yet.
absl::StatusOr<std::optional<std::array<double, 3>>> read_rink_leveling_response_file(
    const std::filesystem::path& path);

absl::StatusOr<std::string> stitched_output_generation_id(
    const std::string& hugin_generation,
    double post_stitch_rotate_degrees,
    size_t output_width = 0,
    size_t output_height = 0);

absl::StatusOr<std::string> configured_stitched_output_generation_id(
    const std::string& game_dir,
    size_t max_output_width = 0);

absl::StatusOr<std::string> current_stitched_output_generation_id(const std::string& game_dir);

// Derives the complete current generation from one locked Hugin/config
// generation and the published map dimensions. The caller must hold Hugin,
// then GameConfigTransactionLock.
absl::StatusOr<std::string> current_stitched_output_generation_id_locked(
    const std::string& game_dir,
    const YAML::Node& config,
    const std::string& hugin_generation,
    std::pair<float, float>* canvas_origin = nullptr);

// Validates that a completion event describes the current Hugin artifacts and
// calibration owner without requiring a downstream rink mask. The rotation in
// the reported generation is the authoritative live hmstitcher value.
// `validated_hugin_generation` receives the Hugin generation this call
// resolved, for a caller that goes on to check the rink mask against it
// (is_field_mask_configured_for_validated_generation) without reading the
// artifacts a second time.
absl::Status validate_stitched_output_generation(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& expected_invalidation_id = {},
    std::string* validated_hugin_generation = nullptr);

// Validates the Hugin component embedded in a stitched-output generation when
// the caller already holds the corresponding Hugin artifact lock.
absl::Status validate_stitched_output_generation_hugin(
    const std::string& output_generation,
    const std::string& expected_hugin_generation);

// Returns the exact rotation carried by a generation whose Hugin identity has
// already been selected, rejecting stale artifacts and malformed fields.
absl::StatusOr<double> stitched_output_generation_rotation(
    const std::string& output_generation,
    const std::string& expected_hugin_generation);

absl::StatusOr<std::pair<size_t, size_t>> stitched_output_generation_dimensions(const std::string& output_generation);

absl::Status validate_stitched_output_generation_dimensions(
    const std::string& output_generation,
    size_t width,
    size_t height);

bool is_field_mask_configured(
    const std::string& game_dir,
    const std::string& expected_output_generation = {},
    const std::string& expected_invalidation_id = {});

// Validates a field mask against a Hugin generation that the live stitcher has
// already loaded authoritatively, avoiding a second content hash on first frame.
bool is_field_mask_configured_for_loaded_generation(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& loaded_hugin_generation,
    const std::string& expected_invalidation_id = {});

// On successful selection, fingerprints the saved mask-frame provenance and the exact PNG bytes
// validated under the same locks. frame_time is the normalized choice this calibration requested.
struct FieldMaskSelection {
  std::string frame_time;
  std::string fingerprint;
};

// is_field_mask_configured for a caller that has just had
// validate_stitched_output_generation resolve the Hugin generation from the
// artifacts: the mask is checked against that generation, and the artifacts
// are not read a second time. A mask still saved under a legacy generation
// label is the exception. Only a check that validates the artifacts under its
// own lock rewrites that label, so is_field_mask_configured runs for it.
bool is_field_mask_configured_for_validated_generation(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& validated_hugin_generation,
    const std::string& expected_invalidation_id = {},
    FieldMaskSelection* selected = nullptr);

bool is_field_mask_configured_for_stitching_config(
    const std::string& game_dir,
    size_t max_output_width,
    double post_stitch_rotate_degrees,
    const std::string& expected_invalidation_id = {},
    const std::optional<ValidatedStitchingArtifacts>& previously_validated = std::nullopt,
    FieldMaskSelection* selected = nullptr);

// Publication preflight used before retrying expensive field-mask inference.
// Nonblocking by default; an immutable analysis scan waits for metadata readers
// and writers, then revalidates authority before consuming its sampled frame.
// A pending live rotation fences every producer except its exact output
// generation and unique authorization epoch.
absl::Status validate_field_mask_publication_authority(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& expected_output_authorization_id = {},
    bool wait = false);

class FieldMaskPublicationAuthorityMonitor {
 public:
  FieldMaskPublicationAuthorityMonitor();
  ~FieldMaskPublicationAuthorityMonitor();
  FieldMaskPublicationAuthorityMonitor(const FieldMaskPublicationAuthorityMonitor&) = delete;
  FieldMaskPublicationAuthorityMonitor& operator=(const FieldMaskPublicationAuthorityMonitor&) = delete;

  absl::Status Watch(
      const std::string& game_dir,
      const std::string& expected_output_generation,
      const std::string& expected_output_authorization_id = {});
  void Stop();

  // Returns Unavailable while the control-plane worker is waiting for the
  // superseding owner to retire, OK once this epoch regains authority, or the
  // terminal validation error.
  absl::Status status() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Validates and decodes rink_mask_0.png while holding the Hugin and
// config/rink transaction locks for one complete artifact generation.
absl::StatusOr<cv::Mat> load_field_mask(
    const std::string& game_dir,
    const std::string& expected_output_generation = {},
    const std::string& expected_invalidation_id = {});

absl::StatusOr<cv::Mat> load_field_mask_for_loaded_generation(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& loaded_hugin_generation,
    const std::string& expected_invalidation_id = {},
    const std::string& expected_mask_fingerprint = {});

// Checks the previously decoded mask before Program can announce its outputs.
absl::Status validate_selected_field_mask(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& loaded_hugin_generation,
    const std::string& expected_invalidation_id,
    const std::string& expected_fingerprint);

// Validates the frame's publication authorization under the artifact and config locks that protect the mask
// read; an empty one is ordinary playback. Since the saved-frame reader lost its load no product calls it.
absl::StatusOr<cv::Mat> load_authorized_field_mask_for_loaded_generation(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& loaded_hugin_generation,
    const std::string& expected_invalidation_id,
    const std::string& expected_output_authorization_id,
    const std::string& expected_mask_fingerprint = {});

absl::Status review_saved_field_mask(
    const std::string& game_dir,
    const std::string& expected_owner,
    const std::function<bool()>& cancelled);

// One calibration progress record on stdout, framed like every HSTREAM_ line:
//
//   HSTREAM_CALIBRATION stage=<stage> status=<status>[ message=<text>]
//
// It is written whole, so records from several threads do not run into each
// other or into a timing record.
void report_calibration_progress(const std::string& stage, const std::string& status, const std::string& message = {});

// The image the rink model is given, and the one saved as s.png: what
// cv::imread(IMREAD_COLOR) returned for the PNG cv::imwrite made of a stitched
// frame. 8-bit BGR is itself, BGRA drops its alpha, and a 16-bit BGR sample
// keeps its high byte.
absl::StatusOr<cv::Mat> field_mask_inference_image(const cv::Mat& frame);

// The rink model as create_field_mask uses it: the rink in one image. It owns
// its session, which goes when the last copy of it does.
using RinkInference =
    std::function<absl::StatusOr<RinkProfile>(const cv::Mat& image, const std::function<bool()>& is_cancelled)>;

// Creates the rink model's session on a thread of its own, named
// "rink-session", for a caller with work to do before create_field_mask: the
// session is then ready, or nearly, when inference needs it. It lives longer
// than one attempt at a mask, so that no attempt has to wait for a session it
// will not use. One owner calls it, from one thread at a time. Under the
// forced test profile the session is a stand-in that draws the forced profile,
// created the same way.
class RinkModelPrewarm {
 public:
  // Creates a session, on a thread with no attempt at a mask to speak for:
  // the one that asked may have ended. So a creator writes no progress
  // record. When the GPU has no room and the session runs on the CPU, at its
  // creation or later at inference, it calls `on_cpu_fallback`, and the
  // attempt that takes the session reports it.
  using Creator = std::function<absl::StatusOr<RinkInference>(const std::function<void()>& on_cpu_fallback)>;

  // The rink model's session.
  RinkModelPrewarm();
  // Any session, for tests.
  explicit RinkModelPrewarm(Creator create);
  // Waits for a creation that is still running, after a line on stdout that
  // says so, and drops a session nobody took.
  ~RinkModelPrewarm();
  RinkModelPrewarm(const RinkModelPrewarm&) = delete;
  RinkModelPrewarm& operator=(const RinkModelPrewarm&) = delete;

  // Starts creating a session and returns. A creation that is still running
  // after Discard serves this call: there is never more than one. Without a
  // thread to spare nothing is pending, and the caller creates its own.
  void Start();
  // Whether Start has a session to Take, ready or not.
  bool pending() const;
  // The session, once it exists; Cancelled as soon as `is_cancelled` says so,
  // which leaves the creation to Discard. Only while pending. A session that
  // went to the CPU while it was created has that written here, as the
  // caller's progress, before it is returned.
  absl::StatusOr<RinkInference> Take(const std::function<bool()>& is_cancelled = {});
  // Nobody will take the session. One that exists is dropped here; one still
  // being created is dropped by its thread when it has it. Never waits for the
  // creation: the next Start adopts it, or the destructor waits for it.
  void Discard();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// `read_image` is called once, after the generation checks: 8-bit BGR or BGRA,
// or 16-bit BGR. Without a mask review nothing is written before publication.
// A pending session of `prewarmed_model` is taken for inference; otherwise the
// session is created here.
absl::Status create_field_mask(
    const std::string& game_dir,
    const CalibrationImageReader& read_image,
    const std::string& expected_output_generation = {},
    const std::string& expected_invalidation_id = {},
    const std::function<bool()>& is_cancelled = {},
    const std::string& expected_output_authorization_id = {},
    const RinkMaskFrameProvenance& frame = {},
    RinkModelPrewarm* prewarmed_model = nullptr,
    std::string* published_mask_fingerprint = nullptr);

absl::Status save_rink_profile(
    const std::string& game_dir,
    const RinkProfile& profile,
    const std::string& expected_invalidation_id = {});

// Atomically publishes the stitched calibration snapshot together with the
// rink profile after revalidating its generation and authorization owner.
absl::Status save_rink_profile_with_stitched_image(
    const std::string& game_dir,
    const RinkProfile& profile,
    const cv::Mat& stitched_image,
    const std::string& expected_invalidation_id = {},
    const std::string& expected_output_generation = {},
    const std::string& expected_output_authorization_id = {});

// Publishes a scoreboard snapshot only when the generation that produced the
// pixels still matches the current stitched output.
absl::Status save_stitched_image(
    const std::string& game_dir,
    size_t width,
    size_t height,
    const CalibrationImageReader& read_image,
    const std::string& producer_output_generation);

// CPU-image overload used by the GPU download path and focused publication
// tests. Encoding completes before generation locks are acquired.
absl::Status save_stitched_image(
    const std::string& game_dir,
    const cv::Mat& image,
    const std::string& producer_output_generation);

// Revalidates a pending UI invalidation under the game-config lock and
// returns whether its artifact cleanup has already been applied.
absl::StatusOr<bool> is_stitching_invalidation_cleanup_applied(
    const std::string& game_dir,
    const std::string& expected_invalidation_id);

// Both cleanups report how many artifact files they removed, where asked, also
// when they fail after removing some. A saved configuration that is not a map is
// refused before anything is removed. Standalone cleanup commits any recoverable
// legacy plan and abandoned live-output state with the artifact edits.
absl::Status clean_stitching_artifacts(
    const std::string& game_dir,
    const std::string& expected_invalidation_id = {},
    size_t* removed_files = nullptr,
    bool standalone_clean = false);

// Invalidates control-point generation and every artifact that depends on it,
// while preserving camera orientation and synchronization results.
absl::Status clean_stitching_artifacts_from_control_points(
    const std::string& game_dir,
    const std::string& expected_invalidation_id = {},
    size_t* removed_files = nullptr,
    bool standalone_clean = false);

// What both cleanups end with, for a caller that holds the artifact and configuration locks and
// has validated `config`, the document it read under them: removes the artifact set (the
// synchronized inputs too unless they are preserved) and, where asked, strips that scope's cache
// keys from `config` and publishes it. A caller that does not ask gets `config` back as it was.
absl::Status clean_stitching_artifacts_locked(
    const std::filesystem::path& game_dir,
    YAML::Node& config,
    bool publish_config,
    bool preserve_synchronized_inputs,
    size_t* removed_files = nullptr);

absl::Status configure_orientation(
    const std::string& game_dir,
    const std::string& expected_invalidation_id,
    const std::function<bool()>& is_cancelled,
    const CameraSourceStarts& source_starts,
    const CameraFrameFlips& flips,
    const YAML::Node* effective_config = nullptr,
    bool require_pending = false,
    YAML::Node* staged_config = nullptr);

bool is_scoreboard_configured(const std::string& game_dir);

// The reader's resolved, unaligned profile for this playback.
struct ScoreboardLayoutSource {
  std::string key, profile;
  bool flip_horizontal, flip_vertical;
};

absl::Status configure_scoreboard(
    const std::string& game_dir,
    const std::function<bool()>& is_cancelled = {},
    bool explicit_request = false,
    const ScoreboardLayoutSource* layout = nullptr);

// The fingerprint is frozen before frame capture. Empty explicitly identifies ordinary
// frame spacing; a changed, cleared, or newly added selection aborts before extraction
// and is checked again at publication.
// canvas_renderer is resolved as for reframe_stitching above.

absl::Status configure_stitching(
    const std::string& game_dir,
    const std::vector<CalibrationFrameInput>& frame_pairs,
    const std::string& expected_invalidation_id = {},
    const std::function<bool()>& is_cancelled = {},
    size_t max_output_width = 0,
    const std::string& captured_frame_selection_fingerprint = {},
    bool materialize_selected_frames_only = false,
    const std::optional<CanvasRenderer>& canvas_renderer = std::nullopt,
    const std::string& expected_camera_fingerprint = {});

// Validate that `${game_dir}/_hockeymon/seam_file.png` exists.
//
// Some environments produce the mapping TIFFs but fail to generate `seam_file.png` (e.g. missing enblend/multiblend).
// The runtime stitcher requires a seam mask; without it the pipeline will render a gray canvas.
//
// With HM_ALLOW_HARD_SEAM_FALLBACK=1, a missing or invalid seam is replaced by a simple "hard seam" mask based on the
// mapping TIFF placements. Without that explicit diagnostic opt-in, a missing or invalid seam fails closed.
absl::Status maybe_create_default_seam_file(const std::string& game_dir, size_t max_output_width = 0);

} // namespace stitching
} // namespace hm
