#pragma once

#include "hstream/src/libs/gpu/vaapi/VaCameraSourceInput.h"
#include "hstream/src/libs/gpu/vaapi/VaStereoVideo.h"

namespace hm::gpu {
struct StereoPairTiming {
  GstClockTime time, duration;
};

// One fresh pair of appsrcs for one generation of the streaming graph. The
// graph owns linking, bus handling, flush and retirement. The already-seeked
// stereo reader may be reused only after a fresh Seek for the next generation.
class VaStereoSourcePump {
 public:
  // Attach before starting the graph. Both sources must be fresh and dedicated
  // to this pump. left_mux_sink is the first camera's requested mux sink pad.
  static absl::StatusOr<std::unique_ptr<VaStereoSourcePump>> Create(
      std::array<GstElement*, 2> sources,
      GstPad* left_mux_sink,
      std::array<VaCameraSourceInput, 2> inputs,
      unsigned queued_frames);
  ~VaStereoSourcePump();

  // Call serially on the reader's thread. Returns true for an enqueued pair
  // and write its original synchronized time to accepted when supplied. Returns
  // false after both EOS events have been queued. Errors retire the pump.
  absl::StatusOr<bool> PushNext(VaStereoVideo& reader, StereoPairTiming* accepted = nullptr);
  // Queue EOS behind all accepted pairs on both camera branches. Owner thread only.
  absl::Status End();

  // Call on seek, graph error or cancellation before joining the owner thread.
  // Wakes the startup and queue waits and interrupts the stereo read.
  void Interrupt();

 private:
  struct Impl;
  explicit VaStereoSourcePump(std::unique_ptr<Impl>);
  std::unique_ptr<Impl> impl_;
};
} // namespace hm::gpu
