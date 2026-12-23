#pragma once

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/Status.h"
#include "hstream/src/libs/scoreboard/PausedLayoutFrame.h"
#include "hstream/src/libs/scoreboard/ScoreboardPolygon.h"

#include "cupano/cuda/cudaTypes.h"
#include "cupano/pano/blendMode.h"

#include "hstream/src/gst-plugins/gst-videoprep/algorithm-base/CustomAlgorithmBase.h"
#include "hstream/src/libs/stitching/CalibrationFrameExif.h"
#include "hstream/src/libs/stitching/ConfigureStitching.h"
#include "hstream/src/libs/stitching/LiveOutputEpoch.h"
#include "hstream/src/libs/stitching/PanoStitcher.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hm {
template <typename T>
class CudaMat;
namespace stitching {
class FieldMaskPublicationAuthorityMonitor;
struct StitchingCalibrationFramePair;
} // namespace stitching
namespace stitcher {

struct RuntimeFrameKey {
  gint frame_num;
  guint source_id;
};

absl::StatusOr<std::pair<size_t, size_t>> select_runtime_stitch_pair(
    const std::vector<RuntimeFrameKey>& frames,
    const std::set<guint>& eos_source_ids = {},
    bool pipeline_eos_seen = false,
    bool require_initial_continuity = true);

/**
 * Enforces the lossless stitched-frame contract. The first frame must be zero, every later frame must be exactly the
 * previous frame plus one, and the returned value is the last accepted frame number.
 */
absl::StatusOr<gint> validate_stitch_frame_continuity(
    const std::vector<gint>& frame_numbers,
    std::optional<gint> previous_frame_num = std::nullopt);

/** Resets output occupancy for a new stitched batch without changing the pool's allocation capacity. */
absl::Status prepare_stitch_output_surface(NvBufSurface* output_surface, size_t planned_frames);

/**
 * Returns whether a synchronized pair has reached the next calibration sampling target. The first pair is always
 * selected; an optional span only spaces later pairs forward from that first pair.
 */
bool should_select_calibration_pair(
    uint64_t pair_pts_ns,
    size_t selected_pair_count,
    size_t required_pair_count,
    uint64_t sample_span_ns,
    std::optional<uint64_t> first_pair_pts_ns);

struct OnePassCalibrationProgressPlan {
  bool report;
  bool create_mask;
  bool complete;
};

class OnePassCalibrationCompletionLatch {
 public:
  bool delivered(const std::string& calibration_scope) const;
  bool try_begin_delivery(const std::string& calibration_scope);
  void finish_delivery(const std::string& calibration_scope, bool delivered);

 private:
  // 0 = available, 1 = a stitcher is publishing completion, 2 = published.
  mutable std::mutex mutex_;
  std::unordered_map<std::string, unsigned> state_by_scope_;
};

// Keeps resumed calibration observable even when stitch mappings were already
// committed before the prior run stopped. report_latched preserves a progress
// sequence that this run already announced while it creates the rink mask.
// process_completion_latched suppresses duplicate progress from stitchers
// recreated after another instance completed the shared game calibration.
OnePassCalibrationProgressPlan one_pass_calibration_progress_plan(
    bool configured_during_run,
    bool mask_configured,
    bool report_latched = false,
    bool process_completion_latched = false);

bool should_attempt_one_pass_field_mask(
    bool already_attempted,
    const std::string& attempted_generation,
    const std::string& current_generation);

bool should_defer_validated_artifact_load_failure(bool one_pass_mode, bool retry_already_failed);

// The scoreboard corners the stitcher was given, at its launch or while it runs, and the
// post-stitch rotation in force when it was. Saved corners are coordinates in one stitched output,
// so they hold for that rotation alone.
struct LaunchScoreboardPolygon {
  scoreboard::Polygon polygon;
  double post_stitch_rotate_degrees;
};

/**
 * The scoreboard corners whose pixels a high-bit frame leaves ungraded, or none. A stitcher that
 * has been given no corners grades every frame whole. Otherwise a frame whose output epoch carries
 * scoreboard corners uses those, and eight zeros there mean the scoreboard is off. A frame whose
 * epoch carries none uses the given corners while its rotation is the one they were given under.
 * Corners that do not make a convex quad leave nothing ungraded.
 */
std::optional<scoreboard::Polygon> select_ungraded_scoreboard_polygon(
    const std::optional<LaunchScoreboardPolygon>& given,
    const stitching::LiveOutputEpoch& epoch);

using STITCH_PRIV_BASE = CustomAlgorithmBase;

class StitcherPriv : public STITCH_PRIV_BASE {
  using Super = STITCH_PRIV_BASE;

 public:
  StitcherPriv(int gpu_id, size_t batch_size);
  ~StitcherPriv();

  bool render(const std::string& name, hm::surface::Surface surface, cudaStream_t stream) {
    return render_.render(name, surface, stream);
  }

  // -DSCustomLibraryBase

  absl::Status PreCapsInit(DSCustom_CreateParams* params) override;
  absl::Status PostCapsInit(DSCustom_CreateParams* params) override;

  bool SetProperty(const Property& prop) override;

  bool HandleEvent(GstEvent* event) override;
  void Shutdown() override;

  char* QueryProperties() override {
    assert(false);
    return strdup("");
  }

  BufferResult ProcessBuffer(GstBuffer* inbuf) override;

  // DSCustomLibraryBase-

  absl::Status GenerateOutput(NvDsBatchMeta* batch_meta, NvBufSurface* in_surface, NvBufSurface* out_surface) override;
  bool UsesRuntimeOutputSize() const override;
  guint GetOutputBatchSize(guint input_batch_size, guint configured_batch_size) const override;
  absl::StatusOr<videoprep::RuntimeOutputSize> PrepareRuntimeOutputSize(
      NvDsBatchMeta* batch_meta,
      NvBufSurface* in_surface) override;

 private:
  friend struct StitcherOutputFailureTestPeer;
  // Either of hm-cupano's stitchers for two cameras; use_cuda_pano_n_ says which is built.
  using STITCHER_FP32 = hm::stitching::PanoStitcher<uchar4, float4>;
  using STITCHER_FP16 = hm::stitching::PanoStitcher<uchar4, half3>;
  using STITCHER_RGB10_FP16 = hm::stitching::PanoStitcher<half4, half4>;
  enum class StitchComputePrecision {
    kFp32,
    kFp16,
  };
  struct EosSnapshot {
    bool pipeline_eos_seen{false};
    std::set<guint> source_ids;
  };
  struct CalibrationSurfaceSnapshot {
    std::unique_ptr<hm::CudaMat<uchar4>> storage;
    NvBufSurfaceParams params{};
  };
  struct CalibrationFramePairSnapshot {
    CalibrationSurfaceSnapshot left;
    CalibrationSurfaceSnapshot right;
    hm::stitching::CalibrationFrameSource left_source;
    hm::stitching::CalibrationFrameSource right_source;
  };
  /**
   * Holds the source bin's no-progress watchdog suspended for as long as a calibration owns the decoders.
   * Calibration routinely outlasts any budget that watchdog could usefully carry: a native-resolution solve
   * followed by interactive rink leveling and crop review runs for minutes with every decoder deliberately
   * parked, and from the barrier's side that is indistinguishable from a wedged branch. Suspend it rather
   * than give calibration a deadline. Scoped so every exit path releases, including the cancellation return.
   */
  class CalibrationWatchdogSuspension {
   public:
    explicit CalibrationWatchdogSuspension(GstElement* owner);
    ~CalibrationWatchdogSuspension();
    CalibrationWatchdogSuspension(const CalibrationWatchdogSuspension&) = delete;
    CalibrationWatchdogSuspension& operator=(const CalibrationWatchdogSuspension&) = delete;

   private:
    GstElement* owner_{nullptr};
  };
  // Builds the stitcher for loaded control masks: the class use_cuda_pano_n_ names, in the
  // precision and with the blend the properties chose, and prints its record.
  void build_stitcher(const hm::pano::ControlMasks& control_masks) ABSL_EXCLUSIVE_LOCKS_REQUIRED(stitcher_mu_);
  absl::Status ensure_stitcher();
  absl::Status ensure_stitcher_with_artifact_lock();
  absl::Status reload_stitcher();
  absl::Status reload_stitcher_with_artifact_lock();
  absl::Status configure_one_pass_from_surfaces(
      hm::surface::Surface incoming_surface_left,
      hm::surface::Surface incoming_surface_right);
  absl::Status solve_calibration(const std::vector<hm::stitching::StitchingCalibrationFramePair>& frame_pairs);
  absl::Status configure_one_pass_from_frame_pairs(
      const std::vector<hm::stitching::StitchingCalibrationFramePair>& frame_pairs);
  absl::Status apply_post_stitch_rotation(
      hm::surface::Surface surface,
      size_t width,
      size_t height,
      double post_stitch_rotate_degrees);
  absl::Status ensure_rotation_scratch(const hm::surface::Surface& surface, size_t width, size_t height);
  void release_rotation_scratch();
  EosSnapshot snapshot_eos_for_buffer(GstBuffer* inbuf);
  EosSnapshot snapshot_eos_for_surface(NvBufSurface* in_surface);
  void update_canvas_hints(size_t width, size_t height) {
    canvas_width_hint_ = width;
    canvas_height_hint_ = height;
  }
  bool has_stitcher() const ABSL_EXCLUSIVE_LOCKS_REQUIRED(stitcher_mu_) {
    return stitcher_fp32_ || stitcher_fp16_ || stitcher_rgb10_fp16_;
  }
  absl::Status prepare_high_bit_inputs(
      hm::surface::Surface incoming_surface_left,
      hm::surface::Surface incoming_surface_right);
  absl::StatusOr<CalibrationSurfaceSnapshot> capture_calibration_surface(hm::surface::Surface surface);
  absl::Status capture_calibration_pair(
      hm::surface::Surface left,
      hm::surface::Surface right,
      const NvDsFrameMeta* left_meta,
      const NvDsFrameMeta* right_meta,
      uint64_t pair_pts_ns);
  std::vector<hm::stitching::StitchingCalibrationFramePair> captured_calibration_frame_pairs();
  absl::Status initialize_calibration_frame_selection();
  absl::StatusOr<bool> should_capture_calibration_pair(
      uint64_t pair_pts_ns,
      const NvDsFrameMeta* left_meta,
      const NvDsFrameMeta* right_meta);
  bool calibration_input_exhausted(const EosSnapshot& eos_snapshot);
  absl::Status report_fatal_calibration_failure(const absl::Status& status);
  void release_captured_calibration_surfaces();
  void release_high_bit_field_mask_canvas();
  void update_live_output_epoch(
      std::optional<double> post_stitch_rotate_degrees,
      std::optional<std::string> authorization_id,
      std::optional<std::string> scoreboard_property_value);
  // The scoreboard corners the tone leaves alone in a frame stamped with this output epoch.
  const scoreboard::Polygon* ungraded_scoreboard_polygon(
      const std::shared_ptr<const stitching::LiveOutputEpoch>& epoch);

  absl::Mutex stitcher_mu_;
  std::unique_ptr<STITCHER_FP32> stitcher_fp32_ ABSL_GUARDED_BY(stitcher_mu_);
  std::unique_ptr<STITCHER_FP16> stitcher_fp16_ ABSL_GUARDED_BY(stitcher_mu_);
  std::unique_ptr<STITCHER_RGB10_FP16> stitcher_rgb10_fp16_ ABSL_GUARDED_BY(stitcher_mu_);
  std::optional<stitching::StitchSourceSizes> source_sizes_ ABSL_GUARDED_BY(stitcher_mu_);
  std::string hugin_generation_id_ ABSL_GUARDED_BY(stitcher_mu_);
  bool validated_artifact_load_failed_{false} ABSL_GUARDED_BY(stitcher_mu_);
  std::string config_file_;
  std::string calibration_invalidation_id_;
  std::string calibration_run_generation_;
  bool mask_preparation_{false};
  hm::stitching::RinkMaskFrameProvenance mask_frame_;
  std::optional<hm::stitching::RinkMaskInputLimits> mask_input_limits_;
  GstElement* owner_element_{nullptr};
  std::shared_ptr<scoreboard::PausedLayoutFrame> layout_frame_;
  std::mutex process_mu_;
  size_t process_pass_{0};
  bool configure_only_{false};
  bool materialize_selected_frames_only_{false};
  bool one_pass_mode_{false};
  bool calibrate_field_mask_{true};
  bool force_scoreboard_config_{false};
  size_t canvas_width_hint_{0};
  size_t canvas_height_hint_{0};
  bool configured_during_run_{false};
  bool reframe_pending_{false};
  bool logged_missing_masks_{false};
  bool orientation_ran_{false};
  bool field_mask_attempted_{false};
  std::string field_mask_attempted_generation_;
  std::string field_mask_attempted_authorization_id_;
  bool field_mask_publication_superseded_{false};
  std::unique_ptr<stitching::FieldMaskPublicationAuthorityMonitor> field_mask_authority_monitor_;
  // The rink model's session of a mask preparation pass, created beside the
  // capture. It outlives the frame: an attempt that ends without using the
  // session leaves its creation here, and only destruction waits for it.
  stitching::RinkModelPrewarm rink_model_;
  bool calibration_completion_reported_{false};
  bool calibration_completion_ready_{false};
  bool emit_calibration_mask_fingerprint_{false};
  std::string published_mask_fingerprint_;
  std::atomic_bool calibration_cancelled_{false};
  size_t left_frame_offset_ns_{0}, right_frame_offset_ns_{0};
  bool show_{false};
  bool match_exposure_{false};
  // hm-cupano's N-camera stitcher (CudaStitchPanoN) for the two cameras in place of its
  // two-camera one. A constructor choice, so it cannot change once the stitcher exists.
  bool use_cuda_pano_n_{false};
  bool fused_rgb10_remap_{true};
  bool compact_workspace_{false};
  size_t calibration_frame_count_{4};
  bool end_relative_calibration_{false};
  uint64_t calibration_sample_span_ns_{0};
  std::optional<uint64_t> calibration_playback_start_ns_;
  int max_output_width_{0};
  std::string expected_artifact_revision_;
  std::string expected_hugin_generation_sha256_;
  bool require_decoded_frame_sequence_meta_{false};
  bool emit_frame_pair_meta_{false};
  std::optional<stitching::PlayerFrameReplaySelector> calibration_frame_selector_;
  // Surface wrappers require backing metadata even when the pair uses PNGs.
  NvBufSurfaceParams cached_calibration_surface_placeholder_{};
  std::vector<stitching::StitchingCalibrationFramePair> cached_calibration_frame_pairs_;
  // Frozen before capture; empty binds ordinary spacing just as a plan hash binds replay.
  std::string captured_frame_selection_fingerprint_;
  bool high_bit_depth_{false};
  bool high_bit_depth_output_{false};
  bool caps_initialized_{false};
  StitchComputePrecision stitch_compute_precision_{StitchComputePrecision::kFp32};
  // Blend operator for the live stitch. A constructor argument to hm-cupano, so it cannot change
  // once the stitcher exists.
  hm::stitching::BlendMode blend_mode_{hm::stitching::BlendMode::kLaplacian};
  float blend_feather_fraction_{hm::pano::BlendSettings::kDefaultFeatherFraction};
  // The application's resolved stitching.canvas_renderer for what this element calibrates or
  // reframes. Unset, the game's own configuration and then the baseline decide.
  std::optional<hm::stitching::CanvasRenderer> canvas_renderer_;
  std::atomic<float> shadow_lift_percent_{0.0f};
  std::atomic_bool lift_shadow_black_point_{false};
  std::atomic<float> exposure_{0.0f};
  // The `scoreboard-ungraded-polygon` in force: the launch's, or the one given last while the
  // stitcher runs. Null when none was given, or eight zeros were. It is published as
  // live_output_epoch_ is: replaced whole and never changed, so a frame keeps the one it loaded
  // while the application gives another.
  std::shared_ptr<const LaunchScoreboardPolygon> given_scoreboard_;
  // What ungraded_scoreboard_polygon() chose for the output epoch and the given corners it last
  // saw. Both are held so that no later one can have either's address. Only the thread that
  // converts frames reads or writes these three.
  std::shared_ptr<const stitching::LiveOutputEpoch> ungraded_epoch_;
  std::shared_ptr<const LaunchScoreboardPolygon> ungraded_given_;
  std::optional<scoreboard::Polygon> ungraded_polygon_;
  std::mutex eos_mu_;
  bool pipeline_eos_seen_{false};
  std::set<guint> eos_source_ids_;
  std::unordered_map<NvBufSurface*, EosSnapshot> eos_snapshot_by_surface_;
  std::optional<gint> last_stitched_frame_num_;
  bool dropped_runtime_calibration_batches_before_output_{false};
  std::mutex live_output_epoch_update_mu_;
  std::shared_ptr<const stitching::LiveOutputEpoch> live_output_epoch_{
      std::make_shared<const stitching::LiveOutputEpoch>()};
  void* rotation_scratch_data_{nullptr};
  size_t rotation_scratch_pitch_{0};
  size_t rotation_scratch_width_{0};
  size_t rotation_scratch_height_{0};
  NvBufSurfaceParams rotation_scratch_params_{};
  std::unique_ptr<hm::CudaMat<half4>> high_bit_left_;
  std::unique_ptr<hm::CudaMat<half4>> high_bit_right_;
  std::unique_ptr<hm::CudaMat<half4>> high_bit_canvas_;
  std::vector<CalibrationFramePairSnapshot> captured_calibration_frame_pairs_;
  std::optional<uint64_t> first_calibration_pair_pts_ns_;
  std::unique_ptr<hm::CudaMat<uchar4>> high_bit_field_mask_canvas_;
  NvBufSurfaceParams high_bit_field_mask_canvas_params_{};
};

} // namespace stitcher
} // namespace hm
