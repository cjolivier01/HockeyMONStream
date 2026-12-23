#pragma once

#include <gst/gst.h>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "PlayerFrameScanMask.h"
#include "PlayerFrameScanTiming.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/stitching/PlayerFrameOverlap.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"

struct _NvDsFrameMeta;
typedef struct _NvDsFrameMeta NvDsFrameMeta;

namespace hm::pipeline {

struct PlayerFrameScanSession {
  stitching::PlayerFrameScanWindow window;
  bool second_pass{false};
  std::optional<PlayerFrameScanPairPosition> physical_anchor;
  stitching::PlayerFrameSelectionContext context;
  std::vector<stitching::PlayerFrameObservation> observations;
  std::vector<stitching::PlayerFrameSourceBinding> sources;
  uint64_t elapsed_before_pass() const {
    return second_pass ? window.first_duration_ns : 0;
  }
  uint64_t pass_duration() const {
    return second_pass ? window.second_duration_ns : window.first_duration_ns;
  }
};

// The two passes of a scan that starts at a signed calibration reference and
// wraps to Playback start at the recording's end, on the game's trimmed video
// chapter clock. Reads the game's saved configuration and throws what reading
// it throws.
absl::StatusOr<std::shared_ptr<PlayerFrameScanSession>> PlanPlayerFrameScanSession(
    const std::filesystem::path& game_directory,
    const char* reference,
    const char* playback_start,
    uint64_t search_duration_ns);

// An error in the scan's own words, for an application's side of it.
absl::Status PlayerFrameScanError(const std::string& message);

// What a scan reads of the graph that runs it. Each application answers from
// its own pipeline: the scan itself knows neither application.
class PlayerFrameScanGraph {
 public:
  virtual ~PlayerFrameScanGraph() = default;

  // The stitcher's post-stitch rotation.
  virtual double RotationDegrees() const = 0;
  // The detector's stable inputs: its configuration and model. Read before the
  // graph runs and again once it has stopped.
  virtual absl::StatusOr<std::string> DetectorModelIdentity() const = 0;
  // What the detector loaded and ran. Read from the streaming thread once a
  // frame has been inferred, and again once the graph has stopped. The second
  // read must not need the graph.
  virtual absl::StatusOr<std::string> DetectorRuntimeIdentity() = 0;
  // Objects of this component are the detector's.
  virtual int DetectorComponentId() const = 0;

  struct Elements {
    GstElement* pipeline; // A failure of the scan is posted on its bus.
    GstElement* detector; // The gate is on its `sink` pad.
    GstElement* fieldmask; // The observer is on its `src` pad.
    size_t max_output_width;
    // The rink filter's box offsets, and whether it refuses to work without
    // the existing mask.
    float raise_bbox_center_by_height_ratio;
    float lower_bbox_bottom_by_height_ratio;
    bool require_existing_mask;
  };
  // Read once, when the scan attaches to a constructed graph.
  virtual absl::StatusOr<Elements> Describe() = 0;
};

class PlayerFrameScan {
 public:
  static absl::StatusOr<std::unique_ptr<PlayerFrameScan>> Create(
      std::shared_ptr<PlayerFrameScanGraph> graph,
      const std::filesystem::path& game_directory,
      const stitching::PlayerFrameSelectionSettings& settings,
      uint64_t decode_anchor_ns,
      std::shared_ptr<PlayerFrameScanSession> session = {});
  ~PlayerFrameScan();
  absl::Status Attach();
  PlayerFrameScanProgress progress() const {
    auto result = timing_.progress();
    if (result.elapsed_ns && session_)
      *result.elapsed_ns += session_->elapsed_before_pass();
    return result;
  }
  // Called only after successful, quiescent pipeline shutdown.
  absl::Status Finish(const std::filesystem::path& report_path, bool continue_after_eos = false);

 private:
  PlayerFrameScan(
      std::shared_ptr<PlayerFrameScanGraph> graph,
      std::filesystem::path game_directory,
      stitching::PlayerFrameSelectionSettings settings,
      std::shared_ptr<PlayerFrameScanSession> session);
  static GstPadProbeReturn Gate(GstPad* pad, GstPadProbeInfo* info, gpointer data);
  static GstPadProbeReturn Observe(GstPad* pad, GstPadProbeInfo* info, gpointer data);
  absl::StatusOr<bool> GateFrame(GstBuffer* buffer);
  absl::Status ObserveFrame(GstBuffer* buffer);
  GstPadProbeReturn Fail(GstPad* pad, const absl::Status& status);

  std::shared_ptr<PlayerFrameScanGraph> graph_;
  GstElement* pipeline_{nullptr};
  std::filesystem::path game_directory_;
  stitching::PlayerFrameSelectionSettings settings_;
  std::shared_ptr<PlayerFrameScanSession> session_;
  PlayerFrameScanTiming timing_;
  stitching::PlayerFrameSelectionContext context_;
  std::vector<stitching::PlayerFrameObservation> observations_;
  std::vector<stitching::PlayerFrameSourceBinding> sources_;
  std::optional<stitching::PlayerFrameOverlap> overlap_;
  uint64_t decode_anchor_ns_{0};
  size_t max_output_width_{0};
  double rotation_degrees_{0};
  std::string initial_generation_;
  std::string expected_output_generation_;
  std::string expected_mask_fingerprint_;
  std::string detector_identity_;
  std::string runtime_detector_identity_;
  std::vector<std::pair<GstPad*, gulong>> probes_;
  std::mutex mutex_;
  absl::Status failure_;
};

} // namespace hm::pipeline
