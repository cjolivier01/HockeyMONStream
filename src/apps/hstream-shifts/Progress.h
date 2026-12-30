#pragma once

#include <poll.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

// What a command that copies for a long time says while it does: `cut`, and `video` for each player.
namespace hm::shifts_tool {

// One progress line a second, the tool's rule for every long command.
inline constexpr auto kProgressInterval = std::chrono::seconds(1);

// The progress lines of a cut, one a second whatever the cut is waiting for. The thread that works
// says the copy's last byte and that the commit has begun; a second thread says the line of the
// moment after every second of a step, because the longest waits are single calls: a write the file
// system makes wait, the synchronization inside a commit, the close of a temporary that is given up.
// That thread takes no signal, so a stop still interrupts the thread that works. And it writes a
// line only where the output takes it at once: a reader that has stopped reading is not waited for
// by a thread no signal reaches, so the command can still be stopped.
class Progress {
 public:
  enum class Stage { kCut, kPublish, kDiscard };

  // `copy` is what the copy's stage is called in its lines, and `fields` what every line says after its
  // stage: nothing for a cut, the player for a player's video.
  explicit Progress(uint64_t total, std::string copy = "cut", std::string fields = {})
      : total_(total),
        copy_(std::move(copy)),
        fields_(std::move(fields)),
        began_(Clock::now()),
        next_(began_ + kProgressInterval) {
    sigset_t all, before;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, &before);
    try {
      thread_ = std::thread([this] { Repeat(); });
    } catch (const std::system_error&) {
      // A process that may start no thread still cuts, with the lines the working thread says itself.
    }
    pthread_sigmask(SIG_SETMASK, &before, nullptr);
  }
  ~Progress() {
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      finished_ = true;
    }
    wake_.notify_one();
    if (thread_.joinable())
      thread_.join();
  }
  Progress(const Progress&) = delete;
  Progress& operator=(const Progress&) = delete;

  // The bytes written so far. The last one is said at once: the copy is complete.
  void Copied(uint64_t done) {
    done_.store(done, std::memory_order_relaxed);
    if (done >= total_)
      Tell();
  }
  // The copy is complete and the file is being synchronized and given its name: said at once, since
  // that step can be the longest and has nothing to count.
  void Publish() {
    Begin(Stage::kPublish);
    Tell();
  }
  // What was written is being given up. Nothing is said unless that takes a second.
  void Discard() {
    Begin(Stage::kDiscard);
  }

 private:
  using Clock = std::chrono::steady_clock;

  // The second thread is not woken: it wakes when the line before was due, and finds a later time.
  void Begin(Stage stage) {
    const std::lock_guard<std::mutex> lock(mutex_);
    stage_ = stage;
    began_ = Clock::now();
    next_ = began_ + kProgressInterval;
  }
  // The line of the moment. Under the lock.
  std::string Line() const {
    const std::string done = std::to_string(done_.load(std::memory_order_relaxed)), total = std::to_string(total_);
    if (stage_ == Stage::kCut)
      return "HSTREAM_SHIFTS stage=" + copy_ + fields_ + " done=" + done + " total=" + total + "\n";
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - began_).count();
    return std::string("HSTREAM_SHIFTS stage=") + (stage_ == Stage::kPublish ? "publish" : "discard") + fields_ +
        " done=" + done + " total=" + total + " seconds=" + std::to_string(seconds) + "\n";
  }
  // A line from the thread that works, which waits for its reader as every line of the tool does.
  void Tell() {
    const std::lock_guard<std::mutex> lock(mutex_);
    std::cout << Line() << std::flush;
  }
  // The second thread: the line of the moment after every second of a step.
  void Repeat() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!finished_) {
      const auto due = next_;
      if (wake_.wait_until(lock, due, [&] { return finished_ || next_ != due; }))
        continue;
      next_ = Clock::now() + kProgressInterval;
      // The copy's last byte has been said by the thread that works, or is being said: not twice.
      if (stage_ == Stage::kCut && done_.load(std::memory_order_relaxed) >= total_)
        continue;
      const std::string line = Line();
      // The output answers when it has room for a line, and when it is gone: a write to an output
      // that is gone fails at once, and the cut goes on.
      struct pollfd out {};
      out.fd = STDOUT_FILENO;
      out.events = POLLOUT;
      if (::poll(&out, 1, 0) == 1 && ::write(STDOUT_FILENO, line.data(), line.size()) < 0) {
      }
    }
  }

  const uint64_t total_;
  const std::string copy_, fields_;
  std::atomic<uint64_t> done_{0};
  std::mutex mutex_;
  std::condition_variable wake_;
  Stage stage_ = Stage::kCut;
  // When the step of the moment began, and when its next line is due.
  Clock::time_point began_, next_;
  bool finished_ = false;
  std::thread thread_;
};

} // namespace hm::shifts_tool
