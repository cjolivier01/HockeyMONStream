#pragma once

#include <chrono>
#include <functional>
#include <mutex>

#include "hstream/src/libs/program/VaStereoSourceBin.h"

namespace hm::program {

// Owns the replaceable camera/mux portion of a playback pipeline. Create,
// PushNext, Seek and destruction are serialized on the stereo reader's owner
// thread. Interrupt may run concurrently to wake PushNext before a seek.
class VaStereoGraphSource {
 public:
  static absl::StatusOr<std::unique_ptr<VaStereoGraphSource>> Create(
      GstElement* pipeline,
      GstPad* downstream_sink,
      const VaStereoSourceConfig& config,
      gpu::VaStereoVideo& reader,
      GstClockTime start);
  // Destruction ends playback and stops the pipeline. Create a new driver
  // on the stopped graph before starting it again.
  ~VaStereoGraphSource();

  absl::StatusOr<bool> PushNext(gpu::StereoPairTiming* accepted = nullptr);
  // Whether PushNext has room for a pair, after waiting up to `timeout` for
  // it. A graph that is held, as while the operator chooses the scoreboard's
  // corners, has none, and PushNext would wait for it without a bound.
  absl::StatusOr<bool> AwaitRoom(std::chrono::nanoseconds timeout);
  absl::Status End();
  void Interrupt();
  // The caller has exclusive control of the bus while replacing sources.
  // Coordinate branch interruption with the same flush sequence before
  // calling. On failure the pipeline is stopped and the driver is terminal.
  // Dispatch messages from retained elements once, in bus order, on this
  // thread. The callback borrows the message and must not change the graph.
  using MessageHandler = std::function<void(GstMessage*)>;
  absl::Status Seek(GstClockTime time, guint32 sequence, const MessageHandler& dispatch);

 private:
  VaStereoGraphSource(
      GstElement* pipeline,
      GstPad* sink,
      const VaStereoSourceConfig& config,
      gpu::VaStereoVideo& reader);
  absl::Status Replace(GstClockTime time, guint32 sequence, const MessageHandler& dispatch);
  enum class FlushResult { kInactive, kStarted, kRejected };
  FlushResult BeginFlush(VaStereoSourceBin& source, guint32 sequence);
  bool Detach(VaStereoSourceBin& source);
  GstElement* pipeline_;
  GstPad* sink_;
  const VaStereoSourceConfig config_;
  gpu::VaStereoVideo& reader_;
  absl::Status failed_;
  std::mutex mutex_;
  uint64_t interrupts_ = 0;
  std::unique_ptr<VaStereoSourceBin> source_;
};
} // namespace hm::program
