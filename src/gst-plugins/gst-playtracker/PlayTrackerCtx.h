#pragma once

#if defined(HSTREAM_USE_HIP)
#include "hstream/src/libs/common/Status.h"
#else
#include <cuda_runtime.h>
#endif
#include <nvdsmeta.h>

#include <atomic>
#include <list>
#include <memory>
#include <optional>
#include <string>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerOverlay.h"
#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerRuntimeConfig.h"
#include "hstream/src/libs/common/ManagedObject.h"
#include "hstream/src/libs/common/TrackColorMeta.h"
#include "hstream/src/libs/playtracker_replay/RinkCameraGuide.h"
#include "hstream/src/libs/tracking/ProgramCameraConfig.h"
// #include "deepstream/sources/includes/nvbufsurface.h"
#include "nvbufsurface.h"

#include "hockeymon/csrc/play_tracker/PlayTracker.h"
#include "yaml-cpp/yaml.h"

typedef struct GstDsPlayTrackerFrame GstDsPlayTrackerFrame;

// Init parameters structure as input, required for instantiating
// playtracker_lib
struct DsPlayTrackerInitParams {
  // Stuff we own, even if we don;t know (or care) what it is
  std::vector<std::shared_ptr<hm::ManagedObject>> owned_objects;
  std::string play_tracker_config_file;
  double fps{0};
  bool draw{false};
  bool color_players{false};
  // Prepared once before frames; absent means zero map work in the frame path.
  hm::playtracker_replay::RinkCameraSetup rink_camera;
  // The run shows a camera planned over a recording (rink.camera.look_ahead): every frame the policy has a
  // Program box for carries its planned frame, attached upstream by the telemetry replay element.
  bool look_ahead_camera{false};
  // // The class id we will set for the play box
  static constexpr inline int kPlayBoxClassIdBase = 99;
};

struct DsPlayTrackerCtx {
  DsPlayTrackerInitParams initParams;
  std::atomic<bool> draw{false};
  std::atomic<unsigned> preview_overlay_flags{0};
  std::atomic<bool> preview_snapshot_failure_reported{false};
  hm::preview_overlay::TrackColorState player_colors;
  std::optional<DsPlayTrackerRuntimeTuning> detector_runtime_tuning;
  std::optional<DsPlayTrackerRuntimeTuning> fast_box_runtime_tuning;
  std::optional<DsPlayTrackerRuntimeTuning> follower_box_runtime_tuning;
  struct PlayTracker {
    hm::play_tracker::PlayTrackerConfig base_play_tracker_config;
    hm::play_tracker::PlayTrackerConfig play_tracker_config;
    std::unique_ptr<hm::play_tracker::PlayTracker> play_tracker;
    // What the camera boxes did on recent steps, for the debug drawing only.
    gst_hm_playtracker::overlay::MotionHistory overlay_history;
    bool has_received_tracks{false};
    bool ignore_referees{false}, ignore_goalies{false};
    // Historical replay uses the ordering named by its checkpoint.
    bool largest_before_roles{true};
    std::unique_ptr<hm::playtracker_replay::RinkCameraGuide> rink_guide;
    std::string rink_generation;
    unsigned rink_width{0}, rink_height{0};
    int64_t rink_frame{0};
  };
  // source_id -> play_tracker
  std::unordered_map<size_t, PlayTracker> play_trackers;
  hm::BBox arena_box;
  hm::BBox rink_box;
  // Consumed before the first replacement frame advances the camera policy.
  std::string pending_seek_checkpoint;
  bool pending_seek_has_tracks{false};
};

// CPU policy inputs and pre-frame state. These contain metadata only; recording
// never maps or copies video pixels. The base checkpoint preserves the origin
// used by production's reset-to-default motion and absolute zoom controls.
struct DsPlayTrackerReplayInput {
  hm::BBox arena;
  std::vector<size_t> tracking_ids;
  std::vector<hm::BBox> tracking_boxes;
  std::vector<size_t> ranking_ids;
  std::vector<hm::BBox> ranking_boxes;
  bool has_received_tracks{false};
  bool stepped{false};
  std::string checkpoint;
  std::string base_checkpoint;
};

absl::StatusOr<DsPlayTrackerCtx::PlayTracker> DsPlayTrackerCreateCpuTracker(
    const hm::BBox& arena,
    const YAML::Node& play_tracker_yaml,
    std::optional<gst_hm_playtracker::CameraGeometry> geometry = std::nullopt);
absl::Status DsPlayTrackerApplyCpuRuntimeTuning(
    DsPlayTrackerCtx::PlayTracker* tracker,
    const DsPlayTrackerRuntimeTuning& tuning);
hm::play_tracker::PlayTrackerResults DsPlayTrackerStepCpu(
    DsPlayTrackerCtx::PlayTracker* tracker,
    std::vector<size_t> ids,
    std::vector<hm::BBox> boxes,
    std::optional<int> largest_count = std::nullopt);
DsPlayTrackerReplayInput DsPlayTrackerCaptureReplayInput(
    const DsPlayTrackerCtx::PlayTracker& tracker,
    const hm::BBox& arena,
    const std::vector<size_t>& ids,
    const std::vector<hm::BBox>& boxes,
    bool checkpoint);

// Initialize library context
DsPlayTrackerCtx* DsPlayTrackerCtxInit(DsPlayTrackerInitParams* init_params);

absl::Status DsPlayTrackerValidateConfigFile(const std::string& config_file);

absl::Status DsPlayTrackerCtxApplyRuntimeTuning(DsPlayTrackerCtx* ctx, const DsPlayTrackerRuntimeTuning& tuning);

// Controls production display-metadata generation without restarting tracking.
void DsPlayTrackerCtxSetDraw(DsPlayTrackerCtx* ctx, bool draw);

enum DsPlayTrackerPreviewOverlayFlags : unsigned {
  kPreviewOverlayPlayers = 1U << 0,
  kPreviewOverlayPlay = 1U << 1,
  kPreviewOverlayTransformRequired = 1U << 2,
  kPreviewOverlayAll = kPreviewOverlayPlayers | kPreviewOverlayPlay | kPreviewOverlayTransformRequired,
};

// Controls immutable preview-only metadata generation without changing the
// configured production draw path.
void DsPlayTrackerCtxSetPreviewOverlayFlags(DsPlayTrackerCtx* ctx, unsigned flags);
bool DsPlayTrackerAttachPreviewSnapshot(DsPlayTrackerCtx* ctx, GstDsPlayTrackerFrame& frame);

// Drops per-source position/velocity history while preserving accumulated live
// tuning. Used after a flushing playback seek before the next frame arrives.
void DsPlayTrackerCtxResetTracking(DsPlayTrackerCtx* ctx);

absl::Status DsPlayTrackerRestoreCameraSeekState(
    DsPlayTrackerCtx::PlayTracker* tracker,
    const std::string& checkpoint,
    bool retain_checkpoint_tuning = false,
    bool has_received_tracks = true);

bool DsPlayTrackerProcessFrame(DsPlayTrackerCtx* ctx, GstDsPlayTrackerFrame& frame, cudaStream_t stream);

absl::Status DsPlayTrackerDrawToDisplayMeta(DsPlayTrackerCtx* ctx, GstDsPlayTrackerFrame& frame);
// Shared metadata-only drawing for historical replay and the live tracker. The
// marks come from PlayTrackerOverlay; this writes them as display metadata.
absl::Status DsPlayTrackerDrawCpuToDisplayMeta(
    const DsPlayTrackerCtx::PlayTracker& tracker,
    const hm::BBox& arena,
    GstDsPlayTrackerFrame& frame);

// Deinitialize library context
void DsPlayTrackerCtxDeinit(DsPlayTrackerCtx* ctx);

void DsPlayTrackerAttachMetadataFullFrame(
    NvDsFrameMeta* frame_meta,
    const hm::play_tracker::PlayTrackerResults& play_results);

struct GstDsPlayTrackerFrame {
  // Propagated to the pipeline bus by the owning asynchronous output worker.
  absl::Status processing_error;
  bool capture_replay{false};
  bool checkpoint_replay{false};
  std::optional<DsPlayTrackerReplayInput> replay_input;
  // Unadjusted follower for native replay verification. The ordinary results
  // and Program metadata carry the actual, optionally guided crop.
  std::optional<hm::BBox> native_program;
  /** NvDsObjectParams belonging to the object to be classified. */
  // NvDsObjectMeta* obj_meta = nullptr;
  NvDsFrameMeta* frame_meta = nullptr;
  /** Index of the frame in the batched input GstBuffer. Not required for
   * classifiers. */
  guint batch_index = 0;

  hm::play_tracker::PlayTrackerResults play_tracker_results;

  /** The buffer structure the object / frame was converted from. */
  NvBufSurfaceParams* input_surf_params = nullptr;
};
