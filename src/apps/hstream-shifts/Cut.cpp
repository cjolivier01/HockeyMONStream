// hstream-shifts cut: copies time ranges of one MP4 into a new MP4 without decoding.
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/media/Mp4Splice.h"
#include "hstream/src/libs/program/ProgramFileOutput.h"
#include "src/apps/hstream-shifts/Commands.h"

namespace hm::shifts_tool {
namespace {
// A list of ranges is a few lines a player. This bounds what is read of a file that is something else.
constexpr size_t kMaximumRangeFileBytes = size_t{1} << 20;
// One progress line a second, the tool's rule for every long command.
constexpr auto kProgressInterval = std::chrono::seconds(1);
// How much of a cut is handed to the file system at a time while it is written (`Writeback`). Onto a
// network share, 2 GiB in strides of 16, 32 and 64 MiB took 14.3, 13.9 and 13.6 s and left a stopped
// cut 0.10, 0.24 and 0.43 s of sending; in strides of 4 MiB, the splice's own buffer, 15.6 s.
constexpr uint64_t kWritebackStride = uint64_t{16} << 20;
constexpr int64_t kMillisecond = 1000000;

// A time as `[[H:]MM:]SS[.mmm]`: seconds alone, minutes and seconds, or hours, minutes and seconds,
// with up to three digits of a second's fraction. The first field has six digits at most; after a
// colon a field has two digits and is under 60. -1 for anything else.
int64_t ParseTime(const std::string& text) {
  // Past its last character a string reads as a zero: no digit, no colon and no point.
  const auto is_digit = [&](size_t at) { return text[at] >= '0' && text[at] <= '9'; };
  int64_t seconds = 0;
  int fields = 0;
  size_t at = 0;
  while (true) {
    const size_t begin = at;
    int64_t value = 0;
    while (is_digit(at) && at - begin < 6)
      value = value * 10 + (text[at++] - '0');
    const size_t digits = at - begin;
    if (digits == 0 || fields == 3 || (fields > 0 && (digits != 2 || value > 59)))
      return -1;
    seconds = seconds * 60 + value;
    ++fields;
    if (text[at] != ':')
      break;
    ++at;
  }
  int64_t ns = seconds * 1000000000;
  if (text[at] == '.') {
    int64_t scale = 100000000;
    const size_t begin = ++at;
    for (; is_digit(at) && at - begin < 3; ++at, scale /= 10)
      ns += (text[at] - '0') * scale;
    if (at == begin)
      return -1;
  }
  return at == text.size() ? ns : -1;
}

// A length in seconds and milliseconds, cut off after them: 0.370.
std::string Seconds(int64_t ns) {
  const int64_t ms = ns / 1000000;
  return std::to_string(ms / 1000) + "." + std::to_string(1000 + ms % 1000).substr(1);
}

void Say(const std::string& text) {
  std::cerr << "hstream-shifts cut: " + text + "\n";
}
int Fail(const absl::Status& status) {
  Say(absl::IsCancelled(status) ? "stopped; no file was written" : std::string(status.message()));
  return ExitStatusOf(status);
}
absl::Status Stopped() {
  return absl::Status(absl::StatusCode::kCancelled, "");
}

struct Closing {
  int fd;
  ~Closing() {
    ::close(fd);
  }
};

// What is wrong with an output's name before anything is made: it names no file, or its directory
// cannot be opened. The output class finds both as well, and says them in words of its own.
absl::Status CheckOutputName(const std::string& destination) {
  if (destination.empty())
    return absl::UnavailableError("cannot create the output: its name is empty");
  const std::filesystem::path named(destination);
  if (named.filename().empty() || named.filename() == "." || named.filename() == "..")
    return absl::UnavailableError("cannot create " + destination + ": it names a directory, not a file");
  const std::filesystem::path directory = named.has_parent_path() ? named.parent_path() : ".";
  const int fd = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0)
    return absl::UnavailableError(
        "cannot create " + destination + ": cannot open its directory " + directory.string() + ": " +
        std::strerror(errno));
  ::close(fd);
  return absl::OkStatus();
}

// Hands a cut to the file system as it is written, a stride at a time: the stretch just written is
// started on its way and the one before it is waited for. Without this the whole cut stays in memory
// until its commit synchronizes it, or until a stopped cut's temporary is closed, and on a network
// share either is one call that lasts as long as sending everything: 39 to 94 s for 4.9 GB, with
// nothing to report meanwhile and no way to stop. (Cutting the temporary to nothing first does not
// spare a stopped cut that: the share's client sends what is unwritten before it truncates.) So the
// progress a cut reports is of bytes the file system has, to within two strides and the splice's
// largest write, under 40 MiB, and a stop gives up that much at most. Only the pace is another: the
// bytes written are the same, and the commit still synchronizes the file.
class Writeback {
 public:
  explicit Writeback(int fd) : fd_(fd) {}

  // The bytes written so far, after every write.
  void Written(uint64_t done) {
    if (!paced_ || done - started_ < kWritebackStride)
      return;
    bool taken = ::sync_file_range(fd_, Offset(started_), Offset(done - started_), SYNC_FILE_RANGE_WRITE) == 0;
    // A length of nothing would mean all of the file: the first stride has no stretch before it.
    if (taken && started_ > waited_)
      taken = ::sync_file_range(
                  fd_,
                  Offset(waited_),
                  Offset(started_ - waited_),
                  SYNC_FILE_RANGE_WAIT_BEFORE | SYNC_FILE_RANGE_WRITE | SYNC_FILE_RANGE_WAIT_AFTER) == 0;
    if (taken) {
      waited_ = started_;
      started_ = done;
      return;
    }
    // An output that is no file, or a system without the call, is written as it was before: all of it
    // at the commit. Any other answer is a write that failed, and the kernel says it once: the
    // commit's own synchronization would not hear of it again.
    paced_ = false;
    if (errno != ESPIPE && errno != EINVAL && errno != ENOSYS)
      failure_ = errno;
  }
  // The error of a write the file system did not take, or 0.
  int failure() const {
    return failure_;
  }

 private:
  static off64_t Offset(uint64_t bytes) {
    return static_cast<off64_t>(bytes);
  }
  const int fd_;
  // Everything before `started_` is on its way to the file system; everything before `waited_` has arrived.
  uint64_t started_ = 0, waited_ = 0;
  bool paced_ = true;
  int failure_ = 0;
};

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

  explicit Progress(uint64_t total) : total_(total), began_(Clock::now()), next_(began_ + kProgressInterval) {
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
      return "HSTREAM_SHIFTS stage=cut done=" + done + " total=" + total + "\n";
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - began_).count();
    return std::string("HSTREAM_SHIFTS stage=") + (stage_ == Stage::kPublish ? "publish" : "discard") +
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
  std::atomic<uint64_t> done_{0};
  std::mutex mutex_;
  std::condition_variable wake_;
  Stage stage_ = Stage::kCut;
  // When the step of the moment began, and when its next line is due.
  Clock::time_point began_, next_;
  bool finished_ = false;
  std::thread thread_;
};

// The ranges of a file: one `START END` a line. A line of blanks is passed over, and so is a line
// whose first character that is no blank is `#`. Anything else that is not two times, the second
// after the first, is refused by its line's number and never by its text.
absl::StatusOr<std::vector<media::SpliceRange>> ReadRanges(const std::string& path) {
  // A list that comes through a pipe can wait. The two signals that stop the tool end the wait, and
  // no other signal interrupts it.
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    const int code = errno;
    if (code == EINTR)
      return Stopped();
    return code == ENOENT || code == ENOTDIR
        ? absl::NotFoundError(path + " is not there")
        : absl::UnavailableError("cannot open " + path + ": " + std::strerror(code));
  }
  const Closing closing{fd};
  std::string text;
  while (text.size() <= kMaximumRangeFileBytes) {
    char buffer[65536];
    const auto count = ::read(fd, buffer, sizeof(buffer));
    if (count < 0) {
      const int code = errno;
      return code == EINTR ? Stopped() : absl::UnavailableError("cannot read " + path + ": " + std::strerror(code));
    }
    if (count == 0)
      break;
    text.append(buffer, static_cast<size_t>(count));
  }
  if (text.size() > kMaximumRangeFileBytes)
    return absl::InvalidArgumentError(path + " is larger than a list of ranges (1 MiB at most)");
  std::vector<media::SpliceRange> ranges;
  size_t line = 0;
  for (size_t at = 0; at < text.size();) {
    const size_t end = std::min(text.find('\n', at), text.size());
    const std::string row = text.substr(at, end - at);
    at = end + 1;
    ++line;
    const auto is_blank = [](char character) { return character == ' ' || character == '\t' || character == '\r'; };
    std::vector<std::string> fields;
    for (size_t i = 0; i < row.size();) {
      // Past its last character the row reads as a zero, which is no blank.
      while (is_blank(row[i]))
        ++i;
      const size_t begin = i;
      while (i < row.size() && !is_blank(row[i]))
        ++i;
      if (i > begin)
        fields.push_back(row.substr(begin, i - begin));
    }
    if (fields.empty() || fields[0][0] == '#')
      continue;
    const std::string where = path + " line " + std::to_string(line);
    const int64_t start = ParseTime(fields[0]), stop = ParseTime(fields.back());
    if (fields.size() != 2 || start < 0 || stop < 0)
      return absl::InvalidArgumentError(
          where + " is not `START END`: two times written as [[H:]MM:]SS[.mmm], such as 00:12:10 00:12:55");
    if (stop <= start)
      return absl::InvalidArgumentError(where + " ends at or before its start");
    ranges.push_back({start, stop});
  }
  if (ranges.empty())
    return absl::InvalidArgumentError(path + " holds no range");
  return ranges;
}
} // namespace

int Cut(const std::vector<std::string>& arguments) {
  std::vector<std::string> files;
  media::SpliceOptions options;
  bool flags = true;
  for (const std::string& argument : arguments) {
    if (flags && argument == "--")
      flags = false;
    else if (flags && argument == "--any-key-picture")
      options.idr_only = false;
    else if (flags && argument.size() > 1 && argument[0] == '-')
      throw UsageError{"unknown option " + argument};
    else
      files.push_back(argument);
  }
  if (files.size() != 3)
    throw UsageError{"cut takes a source, an output and a list of ranges"};
  const std::string &source = files[0], &destination = files[1];

  const auto ranges = ReadRanges(files[2]);
  if (!ranges.ok())
    return Fail(ranges.status());
  const auto index = media::ReadMp4Index(source);
  if (!index.ok())
    return Fail(index.status());
  // A chapter where each range's wanted start lands, after the lead-in from the key frame before it;
  // for a range that begins before the source's pictures do, where the first picture lands.
  const bool chapters = ranges->size() <= media::kMaximumSpliceChapters;
  for (size_t i = 0; chapters && i < ranges->size(); ++i)
    options.chapters.push_back(
        {std::max((*ranges)[i].start_ns, index->video.presentation_ns(0)),
         "Range " + std::to_string(i + 1) + " of " + std::to_string(ranges->size()) + ", from " +
             media::SpliceClock((*ranges)[i].start_ns),
         // In its own range: where ranges overlap or repeat, or a lead-in reaches back over an earlier
         // range's time, the start lands in the cut more than once.
         i});
  const auto plan = media::PlanMp4Splice(source, *index, *ranges, options);
  if (!plan.ok())
    return Fail(plan.status());

  const auto exists = [&] {
    return absl::AlreadyExistsError(destination + " exists, and cut does not replace a file");
  };
  if (const absl::Status name = CheckOutputName(destination); !name.ok())
    return Fail(name);
  auto output = program::ProgramFileOutput::Create(destination);
  if (!output.ok())
    return Fail(
        absl::IsAlreadyExists(output.status())
            ? exists()
            : absl::UnavailableError("cannot create " + destination + ": " + std::string(output.status().message())));
  // The file gets the mode any new file of this user gets, as a published archive has; the temporary
  // is private. A filesystem that keeps no modes is no reason to fail a cut.
  const mode_t mask = ::umask(0);
  ::umask(mask);
  ::fchmod((*output)->fd(), 0666 & ~mask);

  if (index->other_tracks > 0)
    Say("the source's tracks that are neither its video nor its sound are not copied (" +
        std::to_string(index->other_tracks) + ")");
  if (!chapters)
    Say("more than " + std::to_string(media::kMaximumSpliceChapters) + " ranges, so the cut has no chapter list");
  if (plan->whole_groups)
    Say("the source may show its pictures in another order than it stores them, so each range ends with a whole "
        "group of pictures");
  std::string lines;
  for (size_t i = 0; i < ranges->size(); ++i) {
    // A range begins early by its lead-in. It begins late where the source's pictures begin after it.
    const int64_t early = (*ranges)[i].start_ns - plan->ranges[i].start_ns;
    // A range cut in whole groups also ends late: with its group's last picture, not where it was asked to.
    const int64_t late = plan->whole_groups ? plan->ranges[i].end_ns - (*ranges)[i].end_ns : 0;
    lines += "range " + std::to_string(i + 1) + ": " + media::SpliceClock((*ranges)[i].start_ns) + " to " +
        media::SpliceClock((*ranges)[i].end_ns) + " begins " + Seconds(std::llabs(early)) +
        (early < 0 ? " s late" : " s early") + (late >= kMillisecond ? " and ends " + Seconds(late) + " s late" : "") +
        ", at " + media::SpliceClock(plan->range_at_ns[i]) + " of the cut\n";
  }
  std::cout << lines << std::flush;

  absl::Status written;
  // Whether a commit that failed had given the cut's file its name by then.
  bool named = false;
  {
    Progress progress(plan->bytes);
    Writeback writeback((*output)->fd());
    written = media::SpliceMp4(
        source,
        *index,
        *plan,
        (*output)->fd(),
        // A write the file system did not take ends the copy as a stop does; what it was is said below.
        [&] { return writeback.failure() != 0 || StopRequested(); },
        [&](uint64_t done) {
          // The hand-over first: it can wait, and until it is through the line of the moment is the
          // count before this write, which the second thread repeats. So where the last write
          // completes a stride, the copy's last byte is said when that stride's hand-over is through,
          // and not before a wait that says nothing.
          writeback.Written(done);
          progress.Copied(done);
        });
    if (writeback.failure() != 0)
      written = absl::UnavailableError("cannot write " + destination + ": " + std::strerror(writeback.failure()));
    if (written.ok()) {
      progress.Publish();
      // Which file the cut is. A commit gives the file its name with one call and has steps after
      // it that can fail: the flush of the directory and, where the temporary had a name, its removal
      // and the reopening of the file. Whatever a commit that failed answers, the name tells whether
      // it got that far: the output's name is then a name of this file.
      struct stat file {};
      const bool known = ::fstat((*output)->fd(), &file) == 0;
      written = (*output)->Commit(StopRequested);
      struct stat entry {};
      named = !written.ok() && known && ::lstat(destination.c_str(), &entry) == 0 && S_ISREG(entry.st_mode) &&
          entry.st_dev == file.st_dev && entry.st_ino == file.st_ino;
    }
    if (!written.ok() && !named) {
      // The temporary is closed and removed here, where a line still comes every second, and not when
      // the command returns.
      progress.Discard();
      output->reset();
    }
  }
  if (named) {
    // Every byte was written and synchronized before the file got its name, so the cut is whole, and
    // a file that has its name is not this command's to take back. The command failed all the same:
    // a step after the name did not succeed, and the flush of the directory is what makes the name
    // itself last through a power cut.
    Say(destination + " holds the whole cut and has its name, but the commit failed after that: " +
        std::string(written.message()) + ". The file is left as it is");
    // A hidden temporary the commit could not remove is said as after a commit that ends well.
    if (!(*output)->uncleaned_temporary().empty())
      Say((*output)->uncleaned_temporary());
    return kFailed;
  }
  if (!written.ok())
    return Fail(absl::IsAlreadyExists(written) ? exists() : written);
  if (!(*output)->uncleaned_temporary().empty())
    Say((*output)->uncleaned_temporary());
  std::string summary = "cut " + std::to_string(ranges->size()) + (ranges->size() == 1 ? " range" : " ranges") +
      " into " + destination + ": " + media::SpliceClock(plan->duration_ns) + " of video, " +
      std::to_string(plan->bytes) + " bytes";
  if (index->audio) {
    const int64_t apart = plan->audio_duration_ns - plan->duration_ns;
    summary += "; the sound ends " + Seconds(std::llabs(apart)) + (apart < 0 ? " s before" : " s after") + " the video";
  }
  std::cout << summary + "\n" << std::flush;
  return kDone;
}
} // namespace hm::shifts_tool
