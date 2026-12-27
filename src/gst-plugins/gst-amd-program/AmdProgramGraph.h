#pragma once

#include <functional>
#include "hstream/src/libs/program/AmdProgramTypes.h"
#include "hstream/src/libs/scoreboard/PausedLayoutFrame.h"
#include "hstream/src/libs/scoreboard/Reading.h"

namespace hm::program {
// Componentized processing and rendering graphs. The application owns source
// pairing, audio and publication. Each graph element owns its stage resources.
// This first integration admits one complete pair at a time; GstMeta owns the
// GPU frame across every element and each independent output render.
class AmdProgramGraph {
 public:
  // maximum_frames must be at least two: completion appsinks retain the last
  // delivered buffer until its replacement arrives.
  static absl::StatusOr<std::unique_ptr<AmdProgramGraph>> Create(
      const AmdProgramProcessorConfig& config,
      size_t maximum_frames,
      uint64_t timeout_ns,
      uint64_t poll_ns,
      std::function<bool()> cancelled);
  ~AmdProgramGraph();
  absl::StatusOr<AmdProgramFrame> Process(
      uint64_t sequence,
      GstSample* left,
      GstSample* right,
      GstClockTime time,
      GstClockTime duration,
      std::array<media::DisplayTransform, 2> display = {});
  // Takes ownership of output on every path; returns the rendered owned buffer.
  absl::StatusOr<GstBuffer*> Render(
      GstBuffer* output,
      const GstVideoInfo& info,
      const ProgramRenderSettings& settings,
      const ProgramPreviewBoxes* preview = nullptr);
  bool ApplyScoreboardLayout(uint64_t pause, scoreboard::ReadingSettings& settings);
  absl::Status ConfigureScoreboard(const scoreboard::ReadingSettings& settings);
  // One observation for all branches before this completed pair is rendered.
  absl::StatusOr<const scoreboard::Observation*> ReadScoreboard(
      const gpu::Image* independent,
      const std::array<std::array<float, 2>, 4>& polygon,
      scoreboard::Orientation flip,
      uint64_t game_time,
      bool camera_delayed);
  void RetainLayoutFrame(
      scoreboard::PausedLayoutFrame& owner,
      const gpu::Image* camera,
      const scoreboard::PausedLayoutFrame::Polygon& polygon,
      scoreboard::Orientation flip,
      int dimension_limit,
      uint64_t game_time);
  absl::Status Reset();
  int width() const;
  int height() const;
  const std::string& generation() const;

 private:
  struct Impl;
  explicit AmdProgramGraph(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};
} // namespace hm::program
