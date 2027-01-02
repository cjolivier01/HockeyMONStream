#pragma once

#include <QtCore/QObject>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

#include "src/apps/hstream-ui/ShiftVideosModel.h"

class QThread;

namespace hm::ui {

// What reads a game: `shift_videos::ReadGame`, or a test's stand-in.
using ShiftVideosReader = std::function<void(
    const std::filesystem::path& game,
    const shift_videos::Choice& choice,
    const shift_videos::Deliver& deliver,
    const std::function<bool()>& cancelled)>;

// The Shift videos dialog's one worker. Every read of the game runs on a thread the worker makes for it, a
// thread a read and one read at a time, so that nothing of a game on a network share is read on the interface
// thread.
//
// Each request has a generation, one more than the request before it. What a read delivers reaches
// `delivered`, on the interface thread, only while its request is still the newest: the result of a selection
// a person has left is dropped, whether or not its read noticed that it was asked to stop. A request that
// arrives while a read runs asks that read to stop and starts when it has ended; of several such requests the
// last is read.
//
// Destroying the worker asks the read in hand to stop and waits for its thread, on the thread that destroys
// it: the interface thread, when the dialog goes. Nothing is delivered after that. The wait lasts until the
// read's next look for a stop. `ReadGame` looks five times while it reads the documents, before each of its
// two deliveries, and before each video of the second. Before its first look, and then between two looks, it
// reads at most one of these: the baseline's settings and the game's id; the game's archives and every
// recording of it, with a telemetry database opened for each; the names of the lists; the evidence and its
// meta rows; the roster and the list with the game's corrections; every video's sidecar and size; one video's
// check, which opens the video's archive where no video before it was cut from that one.
class ShiftVideosWorker : public QObject {
 public:
  using Delivered = std::function<void(std::shared_ptr<const shift_videos::Snapshot>)>;
  ShiftVideosWorker(std::filesystem::path game, ShiftVideosReader reader, Delivered delivered);
  ~ShiftVideosWorker() override;

  // Asks for a read and answers its generation.
  uint64_t request(const shift_videos::Choice& choice);
  // Drops what is asked for and what is on its way: nothing is delivered until the next request.
  void cancel();
  // Whether a read runs or waits to.
  bool busy() const {
    return thread_ != nullptr;
  }
  // The generation of the newest request or cancel; 0 before the first.
  uint64_t generation() const {
    return generation_;
  }
  // Called on the interface thread when the last read that was asked for has ended.
  void setIdle(std::function<void()> idle) {
    idle_ = std::move(idle);
  }

 private:
  struct Job;
  void start();

  const std::filesystem::path game_;
  const ShiftVideosReader reader_;
  const Delivered delivered_;
  std::function<void()> idle_;
  // Of the interface thread alone.
  uint64_t generation_ = 0;
  std::optional<shift_videos::Choice> pending_;
  std::shared_ptr<Job> job_;
  QThread* thread_ = nullptr;
};

} // namespace hm::ui
