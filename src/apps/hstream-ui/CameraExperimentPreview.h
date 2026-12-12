#pragma once

#include "hstream/src/apps/apps-common/RinkMaskImage.h"
#include "hstream/src/libs/playtracker_replay/ReplaySession.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Resolve the executable's own plugin before using cached system factories.
// GStreamer must be initialized; loading factories does not allocate a GPU graph.
bool LoadCameraExperimentPlugin(std::string* error);

class CameraExperimentPreviewOutput;

// Owns a small decode/crop/render graph. It never runs inference or camera
// policy, and keeps only a few GPU video buffers regardless of clip length.
class CameraExperimentPreview {
 public:
  using Frame = hm::playtracker_replay::Frame;
  struct Status {
    bool playing{false};
    bool seeking{false};
    std::optional<std::size_t> frame;
    std::string error;
  };

  CameraExperimentPreview();
  ~CameraExperimentPreview();
  CameraExperimentPreview(const CameraExperimentPreview&) = delete;
  CameraExperimentPreview& operator=(const CameraExperimentPreview&) = delete;

  bool Open(
      const hm::playtracker_replay::MediaBinding& media,
      unsigned canvas_width,
      unsigned canvas_height,
      std::uint64_t window_id,
      double left_rotation,
      double right_rotation,
      std::string* error,
      std::shared_ptr<const hm::gpu_preview::RinkMaskImage> rink_mask = {},
      std::shared_ptr<CameraExperimentPreviewOutput> output = {},
      bool stitched = false);
  bool SetTrajectory(
      std::shared_ptr<const std::vector<Frame>> frames,
      std::uint64_t end_pts_ns,
      std::string* error,
      bool play = false,
      std::size_t index = 0);
  bool Seek(std::size_t index, bool play, std::string* error);
  // Replace framing for the same samples without restarting a playing graph.
  // A paused preview refreshes the currently inspected frame and stays paused.
  bool UpdateTrajectory(std::shared_ptr<const std::vector<Frame>> frames, std::string* error);
  // Switch the GPU presentation at the same sample, preserving Play/Pause.
  // Both views reuse the frozen calibration and selected trajectory.
  bool SetStitched(bool stitched, std::string* error);
  void Pause();
  // Resume the retained graph and presentation operation without seeking.
  bool Resume(std::string* error);
  // Restore the retained GPU frame after the native window is resized/remapped.
  void RequestRedraw();
  void SetLoop(bool loop);
  void SetOverlays(bool players, bool play, bool rink);
  // Applied on the next Resume or Seek/SetTrajectory clock transition.
  void SetRealtime(bool realtime);
  Status Poll();
  bool Capture(const std::string& path, std::string* error);
  void Close();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
