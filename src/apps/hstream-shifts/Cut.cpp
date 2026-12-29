// hstream-shifts cut: copies time ranges of one MP4 into a new MP4 without decoding.
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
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
             media::SpliceClock((*ranges)[i].start_ns)});
  const auto plan = media::PlanMp4Splice(source, *index, *ranges, options);
  if (!plan.ok())
    return Fail(plan.status());

  const auto exists = [&] {
    return absl::AlreadyExistsError(destination + " exists, and cut does not replace a file");
  };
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

  auto reported = std::chrono::steady_clock::now();
  const auto progress = [&](uint64_t done) {
    const auto now = std::chrono::steady_clock::now();
    if (done < plan->bytes && now - reported < kProgressInterval)
      return;
    reported = now;
    std::cout << "HSTREAM_SHIFTS stage=cut done=" + std::to_string(done) + " total=" + std::to_string(plan->bytes) +
            "\n"
              << std::flush;
  };
  absl::Status written = media::SpliceMp4(source, *index, *plan, (*output)->fd(), StopRequested, progress);
  if (written.ok())
    written = (*output)->Commit(StopRequested);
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
