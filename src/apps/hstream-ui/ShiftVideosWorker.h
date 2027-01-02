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

// The Shift videos dialog's one worker. Every read of the game runs on its thread, one at a time, so that
// nothing of a game on a network share is read on the interface thread.
//
// Each request has a generation, one more than the request before it. What a read delivers reaches
// `delivered`, on the interface thread, only while its request is still the newest: the result of a selection
// a person has left is dropped, whether or not its read noticed that it was asked to stop. A request that
// arrives while a read runs asks that read to stop and starts when it has ended; of several such requests the
// last is read.
//
// Destroying the worker asks the read in hand to stop and waits for its thread. A read looks for that
// between two documents, so the wait is one document's read at most, and nothing is delivered after it.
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
