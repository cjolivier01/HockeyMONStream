#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#include "hstream/src/libs/shifts/ShiftList.h"

// The progress lines of the shift commands: the one grammar every command says them in, a reader of one line,
// and the writer a command that copies for a long time says them with. The reader is for a program that
// starts a command and takes its standard output a line at a time: it asks `ParseProgressLine` of each. In
// the tree its test alone asks it so far: the tool, which starts the scan's program, hands that program its
// own standard output and reads no line of it. A program that cuts a video itself hands `ProgressWriter` a
// stream or a callback. docs/shift-videos.md lists the stages.
namespace hm::shifts {

// One progress line: `HSTREAM_SHIFTS stage=STAGE[ player=SIDE:NUMBER] done=N total=M[ seconds=S]`. `done` of
// `total` is what the stage counts: bytes for a copy, instants or samples for a scan, steps for a solve.
struct ProgressLine {
  // What is being done: a small letter, then up to 31 small letters, digits, `_` and `-`. The commands say
  // telemetry, scan, solve, video, cut, publish and discard.
  std::string stage;
  // Whose video, where the line is of one player's.
  std::optional<PlayerKey> player;
  uint64_t done = 0, total = 0;
  // How long the step has lasted, in whole seconds, where the line says so: a step that has nothing to count
  // while it waits, as the synchronization of a file is.
  std::optional<int64_t> seconds;
};
// Whether a word is one a line names its stage with.
bool IsProgressStage(std::string_view word);
// The line, without a line end. It is a line of the grammar, which `ParseProgressLine` reads back as what was
// written, where the stage is a stage's word, the player is one a command line names (`ParsePlayerKey`) and
// the seconds are not below zero. The writer checks none of the three, so a caller gives a stage's word: a
// stage that holds a blank and then a player's field (`cut player=home:4`, in a line without a player of its
// own) is written as a text that reads back as another line, the stage `cut` of home:4. `shift_progress_test`
// has that line, and eleven texts of a stage, a player or seconds that are none which read back as no line.
std::string FormatProgressLine(const ProgressLine& line);
// What a line says, where it is a progress line as `FormatProgressLine` writes one, with or without the line
// end after it: nullopt for every other text, a line with a field more or a blank more among that. So a
// reader asks this of every line a command prints and shows the others as they are.
std::optional<ProgressLine> ParseProgressLine(std::string_view text);

// One progress line a second, the tool's rule for every long command.
inline constexpr auto kProgressInterval = std::chrono::seconds(1);

// Where a writer's lines go. Each function is given one whole line with its line end, under the writer's
// lock, so two lines never mix.
struct ProgressOutput {
  // A line from the thread that works. It may wait for its reader, as every line of a command does.
  std::function<void(const std::string& line)> tell;
  // A line from the writer's own thread. That thread takes no signal, so this must not wait: a reader that
  // has stopped reading is passed over, and the command can still be stopped.
  std::function<void(const std::string& line)> repeat;
};
// A stream and the descriptor under it, as a program's standard output is: the thread that works writes to
// the stream and flushes it; the writer's own thread writes to the descriptor, and only where the descriptor
// takes a line at once.
ProgressOutput ProgressToStream(std::ostream& stream, int descriptor);
// One function for every line, from either thread. It must not wait for a reader.
ProgressOutput ProgressToCallback(std::function<void(const std::string& line)> said);

// The progress lines of a cut, one a second whatever the cut is waiting for. The thread that works
// says the copy's last byte and that the commit has begun; a second thread says the line of the
// moment after every second of a step, because the longest waits are single calls: a write the file
// system makes wait, the synchronization inside a commit, the close of a temporary that is given up.
// That thread takes no signal, so a stop still interrupts the thread that works. And it writes a
// line only where the output takes it at once: a reader that has stopped reading is not waited for
// by a thread no signal reaches, so the command can still be stopped.
class ProgressWriter {
 public:
  enum class Stage { kCut, kPublish, kDiscard };

  // `copy` is what the copy's stage is called in its lines, and `player` whom every line names after its
  // stage: nobody for a cut, the player for a player's video.
  ProgressWriter(uint64_t total, ProgressOutput output, std::string copy = "cut", std::optional<PlayerKey> player = {})
      : total_(total),
        output_(std::move(output)),
        copy_(std::move(copy)),
        player_(std::move(player)),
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
  ~ProgressWriter() {
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      finished_ = true;
    }
    wake_.notify_one();
    if (thread_.joinable())
      thread_.join();
  }
  ProgressWriter(const ProgressWriter&) = delete;
  ProgressWriter& operator=(const ProgressWriter&) = delete;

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
    ProgressLine line;
    line.player = player_;
    line.done = done_.load(std::memory_order_relaxed);
    line.total = total_;
    if (stage_ == Stage::kCut) {
      line.stage = copy_;
    } else {
      line.stage = stage_ == Stage::kPublish ? "publish" : "discard";
      line.seconds = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - began_).count();
    }
    return FormatProgressLine(line) + "\n";
  }
  // A line from the thread that works, which waits for its reader as every line of the tool does.
  void Tell() {
    const std::lock_guard<std::mutex> lock(mutex_);
    output_.tell(Line());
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
      output_.repeat(Line());
    }
  }

  const uint64_t total_;
  const ProgressOutput output_;
  const std::string copy_;
  const std::optional<PlayerKey> player_;
  std::atomic<uint64_t> done_{0};
  std::mutex mutex_;
  std::condition_variable wake_;
  Stage stage_ = Stage::kCut;
  // When the step of the moment began, and when its next line is due.
  Clock::time_point began_, next_;
  bool finished_ = false;
  std::thread thread_;
};

} // namespace hm::shifts
