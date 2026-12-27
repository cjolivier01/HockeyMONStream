#pragma once

#include <gst/gst.h>
#include <yaml-cpp/yaml.h>

#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <string>

#include "hstream/src/libs/gpu/Image.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/scoreboard/ScoreboardPlacement.h"

namespace hm::scoreboard {

// An explicitly opted-in run keeps a bounded history of board rectangles on its GPU.
// The source and its mapping may be borrowed for just this frame. Only a
// pause reads pixels to the host, after the output graphs have settled.
class PausedLayoutFrame {
 public:
  using Polygon = std::array<std::array<float, 2>, 4>;
  static bool Requested();
  // A private video worker can drain queued frames during a pause. Arm the
  // one-shot check only once the editor has finished, just before resuming.
  void BeforeResume(uint64_t generation) {
    if (generation && published_pause_.compare_exchange_strong(generation, 0))
      editor_pause_.store(generation, std::memory_order_release);
  }
  uint64_t TakeEditorPause() {
    return editor_pause_.load(std::memory_order_acquire) ? editor_pause_.exchange(0) : 0;
  }
  // For a run enabling its first reader, the exact panorama sampled for the edit.
  std::string EditedPanoramaCorners(uint64_t generation) const;
  static std::shared_ptr<PausedLayoutFrame> Create();
  ~PausedLayoutFrame();

  void Observe(
      const gpu::Image& source,
      const Polygon& polygon,
      Orientation flip,
      int dimension_limit,
      uint64_t game_time,
      bool camera,
      cudaStream_t stream,
      GstClockTime frame_pts = GST_CLOCK_TIME_NONE);
  enum class Unavailable { kTransient, kCameraUnavailable, kCorners, kClock, kCapture, kCameraWait };
  void Reset(
      std::string message = "Waiting for a current scoreboard frame.",
      Unavailable reason = Unavailable::kTransient);
  static void Announce(const std::shared_ptr<PausedLayoutFrame>& owner);
  struct Timeline {
    uint64_t rebased_origin_ns = 0;
    uint64_t origin_frame = 0;
    int fps_n = 0, fps_d = 0;
    bool source_segment = false;
    uint64_t Time(uint64_t pts, std::optional<uint64_t> segment_time = {}) const;
  };
  // Associate with the specific cropper, not a process singleton: the two
  // sides live in different DSOs and a retired graph must not serve a new one.
  static void Attach(GstElement* element, const std::shared_ptr<PausedLayoutFrame>& owner);
  static std::shared_ptr<PausedLayoutFrame> From(GstElement* element);
  // Browser decoding and presentation can trail the producer by more than
  // the local renderer queue. Applies to current and future owners of this element.
  static void EnableReceiverHistory(GstElement* element);
  // Stitched-only playback has no Program cropper. Its stitcher reports the
  // post-rotation buffer directly, using the pair clock of its current seek.
  // The VA stereo source rebases the exact first camera pair to zero. Its
  // original time may include a fractional trim outside the nominal FPS grid.
  static void SetRecordingOrigin(GstElement* element, std::optional<uint64_t> value);
  static uint64_t RecordingTime(GstElement* element, uint64_t relative, uint64_t fallback);
  static void ConfigureStitched(GstElement* stitcher, const YAML::Node& effective, Timeline timeline);
  void ObserveStitched(
      const gpu::Image& image,
      const std::string& generation,
      uint64_t pts,
      std::optional<uint64_t> segment_time,
      cudaStream_t stream);
  void SetFlushing(bool flushing);
  // No presentation route selects the newest processed frame. An active route
  // must identify the exact picture it drew (NONE is an unavailable receipt).
  struct ReceiverFrame {
    std::string channel;
    uint64_t peer, operation, sequence;
  };
  // Explicit receiver requests publish presented.{png,json}, leaving the
  // original pause intact for desktop or disconnected callers.
  enum class Artifact { kInitial, kReceiverRequest };
  static bool Publish(
      const std::shared_ptr<PausedLayoutFrame>& owner,
      uint64_t generation,
      std::optional<GstClockTime> presented = {},
      std::optional<ReceiverFrame> receiver = {},
      Artifact artifact = Artifact::kInitial);

 private:
  std::atomic<uint64_t> published_pause_{0}, editor_pause_{0};
  struct Impl;
  PausedLayoutFrame();
  void EnableReceiverHistory();
  std::unique_ptr<Impl> impl_;
};
} // namespace hm::scoreboard
