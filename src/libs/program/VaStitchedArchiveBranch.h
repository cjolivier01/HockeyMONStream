#pragma once

#include "hstream/src/libs/program/VaProgramBridge.h"

namespace hm::program {

// Link the raw panorama tee to this bin before starting the graph. Its bounded
// queue separates archive preroll from Program. The demux restores frame color
// metadata and borrows the single panorama surface until conversion completes.
class VaStitchedArchiveBranch {
 public:
  // video describes the caller's YUV encoding and the full, uncropped canvas.
  // Only the archive copy is fitted to the selected HEVC encoder's bounds.
  // completed, if given, is told of each picture the encoder branch accepted,
  // as VaProgramBridge::Create's is.
  static absl::StatusOr<std::unique_ptr<VaStitchedArchiveBranch>> Create(
      const VaProgramSinkConfig& panorama,
      std::optional<VaBridgeAudio> audio,
      guint queue_frames,
      guint max_pending_events,
      ArchiveInterpolation interpolation,
      VaProgramBridge::FrameCompleted completed = {},
      std::optional<VaBridgeRinkMap> rink_map = std::nullopt);
  static absl::StatusOr<std::pair<int, int>> OutputSize(int device, GstVideoFormat format, int width, int height);
  // The highest bitrate the selected HEVC encoder takes, in kbit/s.
  static absl::StatusOr<unsigned> MaximumBitrateKbps(int device);

  GstElement* element() const {
    return bin_.get();
  }
  VaProgramBridge& bridge() const {
    return *bridge_;
  }

 private:
  using Bin = std::unique_ptr<GstElement, decltype(&gst_object_unref)>;
  VaStitchedArchiveBranch(Bin bin, std::unique_ptr<VaProgramBridge> bridge)
      : bin_(std::move(bin)), bridge_(std::move(bridge)) {}
  Bin bin_;
  std::unique_ptr<VaProgramBridge> bridge_;
};
} // namespace hm::program
