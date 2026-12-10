#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hockeymon/csrc/play_tracker/BoxUtils.h"
#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerRuntimeConfig.h"
#include "hstream/src/libs/common/PreviewOverlayMeta.h"
#include "hstream/src/libs/playtracker_replay/RinkCameraGuide.h"

namespace hm::playtracker_replay {

// The byte ceiling for one archived recording artifact, including a run's
// launch configuration. Readers outside this library apply the same one, so
// a document this library would refuse cannot be accepted before it arrives.
constexpr std::size_t kMaxRecordingArtifactBytes = 16 * 1024 * 1024;

// Camera policy state behind one frame, summarized for inspection. The drawing
// snapshot carries the same information as unlabelled display primitives; these
// named values let a plot address one quantity at a time. Recorded canvas
// coordinates throughout, like fast and follower.
struct PlayTracking {
  // Union of the retained player clusters the policy framed this frame.
  std::optional<hm::BBox> cluster;
  // Present only while the detector is catching a breakaway.
  std::optional<hm::Point> breakaway_edge;
  std::optional<hm::BBox> breakaway_target;
};

struct Frame {
  uint64_t sample_id{0};
  uint64_t pts_ns{0};
  std::optional<hm::BBox> fast;
  std::optional<hm::BBox> follower;
  // Recorded native follower when Program used optional rink framing.
  // follower remains the actual archived Program view.
  std::optional<hm::BBox> native_follower;
  float edge_rotation_left{0};
  float edge_rotation_right{0};
  PlayTracking tracking;
  std::shared_ptr<const hm::preview_overlay::OverlaySnapshot> overlays;
  std::optional<RinkCameraInfo> rink_camera;
};

struct PrepareOptions {
  std::string manifest_path;
  std::string run_id; // Required when a database contains multiple completed recordings.
  // Offset from the recording's first PTS, and exclusive duration. The first
  // sample at or after in is selected; out must not cross a reset/seek segment.
  double start_seconds{0};
  double duration_seconds{10};
  std::optional<hm::BBox> legacy_arena;
  // Optional explicit replacement for an absent archived effective config.
  // It is still required to pass measured trajectory agreement.
  std::string legacy_config_path;
  double legacy_tolerance_pixels{0.5};
  // Experiments opt in; fast-forwarded playback seeks keep the lightweight path.
  bool prepare_overlays{false};
  // Recorded-only sessions read the archived trajectory without restoring or
  // stepping the native policy. Recomputed sessions retain the full checkpoint
  // and trajectory-verification path.
  bool recompute{true};
};

struct CameraMedia {
  std::vector<std::string> files;
  uint64_t offset_ns{0};
  uint32_t width{0}, height{0};
};

struct StitchingMedia {
  std::string directory;
  std::string artifact_revision;
  std::string config_contents;
  std::vector<std::string> artifact_paths;
  std::array<CameraMedia, 2> cameras;
  double rotation{0};
  bool high_bit_depth{false};
  double exposure{0};
  double shadow_lift{0};
  bool shadow_lift_black_point{false};
  std::string blend_mode{"laplacian"};
  double blend_feather_fraction{0.05};
  size_t max_output_width{0};
};

struct MediaBinding {
  std::string path;
  uint64_t telemetry_origin_pts_ns{0};
  uint64_t video_origin_pts_ns{0};
  uint32_t width{0};
  uint32_t height{0};
  std::optional<StitchingMedia> stitching;
};

// A scaled panorama must still cover the same canvas, without padding or
// cropping. Preserve the two-pixel uniform-rescale allowance; independent
// even-floor encoder rounding must admit a common scale for both axes.
// Dimensions alone do not establish media provenance.
absl::Status ValidatePanoramaGeometry(uint32_t width, uint32_t height, uint32_t canvas_width, uint32_t canvas_height);

struct TrialResult {
  std::string name;
  DsPlayTrackerRuntimeTuning tuning;
  std::vector<Frame> frames;
  std::optional<RinkCameraSetup> rink_camera;
};

// This synchronous CPU API is intended to run on a worker thread. Prepared
// sessions are immutable; every trial restores its own independent tracker.
class ReplaySession {
 public:
  static absl::StatusOr<std::shared_ptr<ReplaySession>> Prepare(
      const PrepareOptions& options,
      const std::atomic<bool>* cancelled = nullptr);
  absl::StatusOr<TrialResult> RunTrial(
      std::string name,
      const DsPlayTrackerRuntimeTuning& tuning,
      const std::atomic<bool>* cancelled = nullptr,
      const RinkCameraSetup* rink_camera = nullptr) const;
  // A current map must match the geometry archived with this exact range.
  absl::StatusOr<double> RinkCameraRotation(const stitching::PlaybackRinkMap& map) const;
  absl::Status SaveTrial(
      const std::string& path,
      const TrialResult& trial,
      const MediaBinding& media,
      const std::atomic<bool>* cancelled = nullptr) const;

  const std::vector<Frame>& original() const;
  const std::vector<Frame>& baseline() const;
  uint32_t width() const;
  uint32_t height() const;
  uint64_t end_pts_ns() const;
  const std::string& provenance() const;
  const std::string& manifest_path() const;
  // Historical PNG from the selected database geometry, never the current game's mask.
  const std::string& rink_mask_png() const;
  const std::string& rink_mask_unavailable_reason() const;
  // Exact stitched-output generation for the selected source/geometry segment.
  const std::string& output_generation() const;
  // Direct HockeyMON rotation archived with that selected geometry, when present.
  const std::optional<double>& post_stitch_rotation() const;
  // Native state immediately before the first selected sample, after replay
  // from the nearest indexed checkpoint. No video decoding is involved.
  std::string starting_checkpoint() const;

 private:
  static absl::StatusOr<std::shared_ptr<ReplaySession>> PrepareDatabase(
      const PrepareOptions&,
      const std::atomic<bool>* cancelled);
  struct Impl;
  explicit ReplaySession(std::shared_ptr<const Impl> impl);
  std::shared_ptr<const Impl> impl_;
};

} // namespace hm::playtracker_replay
