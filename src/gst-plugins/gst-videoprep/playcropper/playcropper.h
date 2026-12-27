#pragma once

#ifdef HSTREAM_USE_HIP
#include "hstream/src/libs/common/Status.h"
#endif
#include "cupano/pano/cudaMat.h"
#include "hstream/src/gst-plugins/gst-videoprep/algorithm-base/CudaStreamCompletionFence.h"
#include "hstream/src/gst-plugins/gst-videoprep/algorithm-base/CustomAlgorithmBase.h"
#include "hstream/src/libs/draw_display/Fonts.h"
#include "hstream/src/libs/draw_display/PlayerOverlays.h"
#include "hstream/src/libs/program/FrameGeometry.h"
#include "hstream/src/libs/scoreboard/CameraConfig.h"
#include "hstream/src/libs/scoreboard/PausedLayoutFrame.h"
#include "hstream/src/libs/scoreboard/Reading.h"
#include "hstream/src/libs/scoreboard/Scoreboard.h"
#include "hstream/src/libs/scoreboard/ScoreboardPlan.h"

#include <atomic>
#include <chrono>
#include <string>
#include <string_view>
#include <vector>

namespace hm {
namespace playcropper {

using CudaStreamCompletionFence = videoprep::CudaStreamCompletionFence;
using CudaStreamSynchronizer = videoprep::CudaStreamSynchronizer;

class PlayCropperPriv : public CustomAlgorithmBase {
  using Super = CustomAlgorithmBase;

 public:
  PlayCropperPriv(int gpu_id, size_t batch_size) : CustomAlgorithmBase(gpu_id, batch_size) {}

  ~PlayCropperPriv() override;
  void Shutdown() override;

  absl::Status PreCapsInit(DSCustom_CreateParams* params) override;
  absl::Status PostCapsInit(DSCustom_CreateParams* params) override;

  // -DSCustomLibraryBase
  BufferResult ProcessBuffer(GstBuffer* inbuf) override;
  bool SetProperty(const Property& prop) override;
  bool HandleEvent(GstEvent* event) override;
  std::optional<std::pair<float, float>> FixedEdgeRotationAngles() override;
  // DSCustomLibraryBase-

  absl::Status GenerateOutput(NvDsBatchMeta* batch_meta, NvBufSurface* in_surface, NvBufSurface* out_surface) override;
  bool UsesRuntimeOutputSize() const override;
  bool WaitingForUserInput() const override {
    return scoreboard_selection_active_.load(std::memory_order_acquire);
  }
  absl::StatusOr<videoprep::RuntimeOutputSize> PrepareRuntimeOutputSize(
      NvDsBatchMeta* batch_meta,
      NvBufSurface* in_surface) override;

  gint AllocateScratchBuffers(videoprep::GstVideoPrep* videoprep) override;

 protected:
  absl::Status RenderDisplayMeta(surface::Surface surface, const NvDsFrameMeta* frame_meta, cudaStream_t stream);
  absl::Status RenderScoreboard(
      surface::Surface in_surface,
      surface::Surface out_surface,
      const NvDsFrameMeta* frame_meta,
      cudaStream_t stream);
  absl::Status EnsureScoreboardPerspectiveConfigured(
      surface::Surface stitched_surface,
      const NvDsFrameMeta* frame_meta,
      bool reselect = false);
  absl::Status LoadScoreboardPerspectiveFromConfig();
  bool SetScoreboardPerspectiveValue(std::string_view value);
  absl::Status ApplyScoreboardOutputEpoch(const NvDsFrameMeta* frame_meta);
  void TransformObjectMetaForOutput(
      NvDsFrameMeta* frame_meta,
      float scale_w,
      float scale_h,
      const BBox& src_rect,
      float angle,
      const Point& anchor_point,
      const BBox& crop_box,
      const BBox& output_rect);

  absl::Mutex mu_process_;
  bool use_unfused_kernels_{false};
  bool show_{false};
  bool no_crop_{false};
  size_t frame_count_{0};
  std::shared_ptr<draw_display::FontCache> font_cache_;
  float render_scale_{0.5};
  std::unique_ptr<hm::CudaMat<uchar4>> display_surface_;
  float fixed_edge_rotation_angle_left_{10.0};
  float fixed_edge_rotation_angle_right_{10.0};
  // Readback must not wait on a processing mutex held by operator selection.
  std::mutex rotation_readback_mutex_;
  std::pair<float, float> rotation_readback_{fixed_edge_rotation_angle_left_, fixed_edge_rotation_angle_right_};
  void UpdateRotationReadback();
  std::atomic<float> shadow_lift_percent_{0.0f};
  std::atomic_bool lift_shadow_black_point_{false};
  std::atomic<float> exposure_{0.0f};
  absl::Status ConfigureScoreboardCamera(const std::string& encoded);
  absl::Status SetScoreboardCameraTimeline(const std::string& value);
  absl::Status StartScoreboardCamera(int64_t game_start);
  absl::Status RenderScoreboardCamera(surface::Surface output, const NvDsFrameMeta* frame, cudaStream_t stream);
  void CancelScoreboardCamera();
  absl::StatusOr<GstClockTime> ScoreboardGameTime(const NvDsFrameMeta* frame) const;
  // Gives the reader a frame. In a run that keeps its readings, an observation the reader makes of it is posted
  // as `hstream-scoreboard-reading`.
  absl::Status ObserveScoreboard(
      const gpu::Image& image,
      const std::array<std::array<float, 2>, 4>& polygon,
      uint64_t game_time_ns,
      cudaStream_t stream);
  bool ShowRealScoreboard() const;
  absl::Status AppendScorebug(int width, int height);
  const std::shared_ptr<scoreboard::PausedLayoutFrame> layout_frame_ = scoreboard::PausedLayoutFrame::Create();
  int layout_dimension_limit_ = 0;
  bool layout_camera_failed_ = false;
  void ObserveLayoutPanorama(surface::Surface image, const NvDsFrameMeta* frame);
  scoreboard::ReadingSettings scoreboard_reading_settings_{};
  std::unique_ptr<scoreboard::Reader> scoreboard_reader_;
  // The run keeps its readings: each observation the reader makes is posted as `hstream-scoreboard-reading`.
  bool scoreboard_record_timeline_{false};
  // Whether this frame's pixels inside the corners in force are as the cameras gave them, by what its stitcher
  // says of it (`stitching::StitchedScoreboardTone`). True for a frame that says nothing: only a stitcher that
  // tones the panorama does. False without four corners.
  bool ScoreboardUntoned(const NvDsFrameMeta* frame_meta) const;
  // How many frames in a row the reader has passed over because they are toned at its corners. The cropper says
  // when such a wait begins and, with this count, when the reader reads again.
  uint64_t scoreboard_frames_toned_{0};
  std::optional<scoreboard::Teams> scoreboard_teams_;
  scoreboard::DisplayMode scoreboard_display_{scoreboard::DisplayMode::kReal}; // Legacy plugin clients.

  std::optional<scoreboard::CameraSessionConfig> scoreboard_camera_config_;
  std::shared_ptr<scoreboard::CameraSession> scoreboard_camera_session_;
  std::mutex scoreboard_camera_mutex_;
  std::atomic<bool> scoreboard_camera_stopping_{false};
  std::atomic<bool> scoreboard_camera_enabled_{false};
  std::vector<std::shared_ptr<const gpu::Image>> scoreboard_camera_images_;
  std::optional<scoreboard::Plan> scoreboard_camera_plan_;
  scoreboard::Position scoreboard_camera_plan_position_{};
  std::optional<scoreboard::Plan> scoreboard_pair_plan_;
  scoreboard::Position scoreboard_plan_position_{};
  scoreboard::Position scoreboard_frame_position_{};
  uint64_t scoreboard_camera_origin_frame_{0}, scoreboard_camera_epoch_{0};
  bool scoreboard_source_segment_clock_{false};
  int scoreboard_camera_fps_n_{0}, scoreboard_camera_fps_d_{0};
  GstElement* scoreboard_camera_element_{nullptr};
  bool show_scoreboard_{false};
  std::atomic<hm::scoreboard::Position> scoreboard_position_{hm::scoreboard::Position::kUpperLeft};
  std::atomic<bool> scoreboard_reselect_requested_{false};
  float scoreboard_width_ratio_{1.0 / 8};
  float scoreboard_height_ratio_{1.0 / 8};
  std::string scoreboard_projected_width_;
  std::string scoreboard_projected_height_;
  hm::scoreboard::Orientation scoreboard_flip_;
  double scoreboard_scale_{0}; // Required from the resolved baseline before rendering.
  std::unique_ptr<hm::scoreboard::Scoreboard<uchar4>> scoreboard_;
  std::vector<cv::Point2f> scoreboard_perspective_polygion_;
  bool scoreboard_disabled_{false};
  bool scoreboard_configure_attempted_{false};
  std::atomic<bool> scoreboard_selection_cancelled_{false};
  std::atomic<bool> scoreboard_selection_active_{false};
  std::chrono::steady_clock::time_point scoreboard_config_poll_after_{};
  std::string scoreboard_output_generation_;
  std::string scoreboard_output_authorization_id_;
  std::string scoreboard_output_property_value_;
  bool preview_transform_failure_reported_{false};
  std::string config_file_;
  size_t scoreboard_warp_interval_{3};
  NvBufSurfaceParams display_dest_params_;
  bool plot_play_tracking_{false};
  bool plot_player_tracking_{false};
  uint32_t player_overlay_layers_{0};
  // Live drawing selection from the desktop, authoritative once set.
  uint32_t live_player_layers_{0};
  bool live_player_layers_set_{false};
  float player_joint_confidence_{0.3F};
  draw_display::analytics::CommandList player_overlay_commands_;
  std::unique_ptr<draw_display::analytics::Compositor> player_overlay_compositor_;
  uint64_t player_overlay_suppressions_{0};
  uint64_t player_overlay_rejections_{0};
  bool transform_object_meta_{false};
  bool runtime_output_size_{false};
  size_t runtime_output_max_width_{0};
  size_t runtime_output_max_height_{0};
};

} // namespace playcropper
} // namespace hm
