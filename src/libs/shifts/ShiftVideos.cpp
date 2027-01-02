#include "hstream/src/libs/shifts/ShiftVideos.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <random>
#include <tuple>
#include <utility>

#include "hstream/src/libs/media/Writeback.h"
#include "hstream/src/libs/recording/PublishedArchives.h"
#include "hstream/src/libs/shifts/ShiftGrammar.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftRules.h"
#include "hstream/src/libs/shifts/ShiftTime.h"

namespace hm::shifts {
namespace {
namespace fs = std::filesystem;
using namespace grammar;
using json::Fields;
using json::Node;
using rules::At;
using rules::Rules;

constexpr int64_t kMillisecond = 1'000'000; // in nanoseconds
constexpr int64_t kMaximumCount = int64_t{1} << 40;
constexpr size_t kMaximumTextBytes = 1024;
constexpr char kWhat[] = "a shift video's sidecar";
// How many key pictures after a position are asked whether a cut can begin on them. An archive has one such
// picture every few seconds; one that has none in so many is cut where it can be.
constexpr size_t kMaximumStartProbes = 32;
// How many names are tried for a staging directory, and how many versions for a video that others take.
constexpr int kMaximumAttempts = 1000;
// The highest version a video's name carries: nine digits, which is as many as are read back (VersionOf).
constexpr int64_t kMaximumVersion = 999'999'999;

absl::Status Failure(const std::string& what) {
  return absl::UnknownError(what + ": " + std::strerror(errno));
}

struct Closing {
  int fd = -1;
  ~Closing() {
    if (fd >= 0)
      ::close(fd);
  }
};

// Nanoseconds to the nearest millisecond.
int64_t Rounded(int64_t ns) {
  return (ns + kMillisecond / 2) / kMillisecond;
}

std::string PlayerName(const PlayerKey& player) {
  return player.side + ":" + player.number;
}

// When the last picture of a video track ends, on the movie's timeline in nanoseconds.
int64_t EndNs(const media::Mp4SampleTable& video) {
  const size_t last = video.samples() - 1;
  const __int128 ticks = static_cast<__int128>(video.presentation(last)) + video.duration[last] - video.timeline_origin;
  return static_cast<int64_t>(ticks * 1'000'000'000 / video.timescale);
}

// The first sample that is presented at or after a time; the sample count where none is.
size_t SampleAtOrAfter(const media::Mp4SampleTable& video, int64_t ns) {
  size_t low = 0, high = video.samples();
  while (low < high) {
    const size_t middle = low + (high - low) / 2;
    if (video.presentation_ns(middle) < ns)
      low = middle + 1;
    else
      high = middle;
  }
  return low;
}

// What an archive's name says of it. A name without the game's id, as an older pipeline named its archives,
// is read as if it had it.
std::optional<recording::PublishedArchiveName> AsArchive(const std::string& game_id, const std::string& name) {
  if (auto parsed = recording::ParsePublishedArchiveName(game_id, name))
    return parsed;
  return recording::ParsePublishedArchiveName("g", "g-" + name);
}

// The names in a directory, as far as they can be read. None for what is no directory.
std::vector<std::string> Entries(const fs::path& directory) {
  std::vector<std::string> names;
  std::error_code error;
  for (fs::directory_iterator entry(directory, error), end; !error && entry != end; entry.increment(error))
    names.push_back(entry->path().filename().string());
  return names;
}

// The version of a name that begins PREFIX-vK, K at most nine digits, with what follows them in `rest`; 0
// for a name that begins otherwise or has no digit there. A caller holds `rest` to what a name may go on
// with, which a tenth digit never is.
int64_t VersionOf(const std::string& name, const std::string& prefix, std::string_view* rest) {
  if (name.compare(0, prefix.size(), prefix) != 0 || name.compare(prefix.size(), 2, "-v") != 0)
    return 0;
  // A name's element at its size is a zero character, which is no digit.
  size_t at = prefix.size() + 2;
  int64_t version = 0;
  for (; Digit(name[at]) && at - prefix.size() - 2 < 9; ++at)
    version = version * 10 + (name[at] - '0');
  *rest = std::string_view(name).substr(at);
  return version;
}

// The newest video of a prefix in the game's video directory, where its sidecar holds a plan's hash: its
// file's name. A video is a regular file with the name an export gives one, PREFIX-vK.mp4 with K written as
// `VideoFileName` writes it, so the name that is answered is a file that is there. Empty where the directory
// holds no video of the prefix, and where the newest is of another plan or has no sidecar that reads.
std::string CurrentVideo(const fs::path& game, const std::string& prefix, const std::string& sha256) {
  const fs::path directory = game / kVideoDirectory;
  std::optional<int64_t> newest;
  for (const std::string& name : Entries(directory)) {
    std::string_view rest;
    const int64_t version = VersionOf(name, prefix, &rest);
    struct stat status {};
    if (name == VideoFileName(prefix, version) && (!newest || version > *newest) &&
        ::lstat((directory / name).c_str(), &status) == 0 && S_ISREG(status.st_mode))
      newest = version;
  }
  if (!newest)
    return {};
  const std::string name = VideoFileName(prefix, *newest);
  const auto sidecar = ReadVideoSidecar(directory / (name + kVideoSidecarSuffix));
  return sidecar.ok() && sidecar->plan_sha256 == sha256 ? name : std::string();
}

// What is said where a player has nothing to cut: how many shifts he has and why each is left out.
std::string NothingToCut(const PlayerKey& player, const ClipPlan& plan, size_t unstartable, Inclusion inclusion) {
  std::string why;
  const auto add = [&](size_t count, const std::string& what) {
    if (count > 0)
      why += (why.empty() ? "" : ", ") + std::to_string(count) + " " + what;
  };
  add(plan.not_taken,
      inclusion == Inclusion::kUncertain ? "not for review, which a review file leaves out"
                                         : "left out as uncertain, which --include-uncertain takes");
  add(plan.dropped, "dropped");
  add(plan.outside, "outside the archive");
  add(unstartable, "with no picture in the archive that a cut can begin on");
  if (plan.shifts == 0)
    return PlayerName(player) + " has no shift";
  return PlayerName(player) + " has no shift to cut: of " + std::to_string(plan.shifts) +
      (plan.shifts == 1 ? " shift, " : " shifts, ") + why;
}

// The time at which the picture is presented that a cut asked for from a position begins on: the cut's own
// answer, so that this and the cut cannot come to two. nullopt where it can begin on none there.
absl::StatusOr<std::optional<int64_t>> StartPicture(const VideoSource& source, int64_t ask_ns) {
  const auto probe = media::PlanMp4Splice(source.archive_path, source.index, {{ask_ns, ask_ns + 1}}, {});
  if (probe.ok())
    return std::optional<int64_t>(probe->ranges[0].start_ns);
  if (absl::IsFailedPrecondition(probe.status()))
    return std::optional<int64_t>();
  return probe.status();
}

// The first position from a time on, in whole milliseconds of the archive, from which a cut begins on the
// picture that is then on the screen, and when that picture is presented: so the cut shows nothing from
// before the time. nullopt where the archive has no such picture before `before_ms`.
struct Start {
  int64_t ask_ms = 0, picture_ns = 0;
};
absl::StatusOr<std::optional<Start>> FirstStartFrom(const VideoSource& source, int64_t from_ns, int64_t before_ms) {
  const media::Mp4SampleTable& video = source.index.video;
  size_t probes = 0;
  for (size_t sample = SampleAtOrAfter(video, from_ns); sample < video.samples(); ++sample) {
    if (!video.syncs(sample))
      continue;
    // A millisecond into the picture: its own time in nanoseconds is rounded down.
    const int64_t at = video.presentation_ns(sample), ask_ms = at / kMillisecond + 1;
    if (ask_ms >= before_ms || ++probes > kMaximumStartProbes)
      break;
    const auto picture = StartPicture(source, ask_ms * kMillisecond);
    if (!picture.ok())
      return picture.status();
    if (*picture && **picture == at)
      return std::optional<Start>(Start{ask_ms, at});
  }
  return std::optional<Start>();
}

// Fits the planned ranges to the pictures a cut can begin on. A cut begins on the IDR picture at or before a
// range's start, seconds early where those are far apart. Where that picture lies before the end of the
// player's off-time, the range begins on the first such picture after it instead, or is left out where it
// holds none: no video shows time a person removed. Where it lies in the range before, the two are one
// range: nothing is shown twice. And a stream that is cut in whole groups of pictures ends a range with the
// group before the player's off-time, not in it.
//
// A clip is then what the fitted ranges hold of its pieces. A stay that a long stoppage or off-time cut in
// pieces can lose one piece and keep another: the clip begins with the first piece of which something is
// left, in that piece's range. A shift of which nothing is left is counted in `unstartable` and has no clip,
// and a range that is left with nothing of a shift is not cut.
//
// A review file's candidates are clips as its shifts are, and all of this holds for them. Its clips stand by
// where each begins, and a clip that begins with a later piece than it was planned to can begin after one
// that stood behind it: a review file's clips are put by where each begins again.
absl::Status Fit(const VideoSource& source, Inclusion inclusion, ClipPlan* plan, size_t* unstartable) {
  const media::Mp4SampleTable& video = source.index.video;
  const int64_t origin = source.times.start_ms;
  std::vector<ClipRange> fitted;
  std::vector<int> place(plan->ranges.size(), -1);
  int64_t fitted_end_ns = 0;
  for (size_t i = 0; i < plan->ranges.size(); ++i) {
    ClipRange range = plan->ranges[i];
    int64_t ask_ms = range.start_ms - origin, end_ms = range.end_ms - origin;
    const auto picture = StartPicture(source, ask_ms * kMillisecond);
    if (!picture.ok())
      return picture.status();
    int64_t picture_ns = picture->value_or(0);
    const int64_t floor_ns = range.not_before_ms ? (*range.not_before_ms - origin) * kMillisecond : INT64_MIN;
    if (!*picture || picture_ns < floor_ns) {
      const auto later = FirstStartFrom(source, ask_ms * kMillisecond, end_ms);
      if (!later.ok())
        return later.status();
      if (!*later)
        continue;
      ask_ms = (*later)->ask_ms;
      picture_ns = (*later)->picture_ns;
      range.start_ms = ask_ms + origin;
    }
    if (source.index.reorder_depth > 0 && range.not_after_ms) {
      // The cut runs on to the key picture after the range's last picture. Where that one lies past the
      // off-time's start, the group of pictures the range ends in would show off-time: the range ends where
      // that group begins.
      const int64_t ceiling_ns = (*range.not_after_ms - origin) * kMillisecond;
      size_t key = SampleAtOrAfter(video, end_ms * kMillisecond);
      while (key < video.samples() && !video.syncs(key))
        ++key;
      if ((key < video.samples() ? video.presentation_ns(key) : EndNs(video)) > ceiling_ns) {
        while (key > 0 && !video.syncs(key - 1))
          --key;
        end_ms = key > 0 ? video.presentation_ns(key - 1) / kMillisecond : 0;
        if (end_ms <= ask_ms)
          continue;
        range.end_ms = end_ms + origin;
      }
    }
    // A range whose cut would begin in the range before it is one range with it. No off-time lies between
    // the two, or the cut would begin after it: the off-time after the one is the off-time after the other.
    if (!fitted.empty() && picture_ns <= fitted_end_ns)
      fitted.back().end_ms = std::max(fitted.back().end_ms, range.end_ms);
    else
      fitted.push_back(range);
    place[i] = static_cast<int>(fitted.size()) - 1;
    fitted_end_ns = (fitted.back().end_ms - origin) * kMillisecond;
  }
  std::vector<Clip> clips;
  std::vector<bool> holds(fitted.size(), false);
  for (const Clip& planned : plan->clips) {
    Clip clip = planned;
    clip.pieces.clear();
    clip.length_ms = 0;
    // The planned range a piece lies in: a clip's pieces ascend, and so do the ranges.
    size_t in = 0;
    for (const Span& piece : planned.pieces) {
      while (in + 1 < plan->ranges.size() && plan->ranges[in].end_ms <= piece.start_ms)
        ++in;
      // A piece goes with a range that is left out. It also goes where its range now begins after it, or
      // ends before it: the range holds it with another piece, and none of its own pictures.
      if (place[in] < 0)
        continue;
      const size_t to = static_cast<size_t>(place[in]);
      const Span left{std::max(piece.start_ms, fitted[to].start_ms), std::min(piece.end_ms, fitted[to].end_ms)};
      if (left.start_ms >= left.end_ms)
        continue;
      // The clip begins with the first piece that is left, where the range holds it: with the range, where
      // the range was moved past the piece's start, and the piece is shorter by that.
      if (clip.pieces.empty()) {
        clip.start_ms = left.start_ms;
        clip.range = to;
      }
      clip.pieces.push_back(left);
      clip.length_ms += left.end_ms - left.start_ms;
      holds[to] = true;
    }
    if (clip.pieces.empty()) {
      ++*unstartable;
      continue;
    }
    // A review file's title says where its clip begins.
    clip.title = ClipTitle(clip, plan->shifts, inclusion, source.times);
    clips.push_back(std::move(clip));
  }
  // The order `PlanClips` gave a review file's clips, by where each begins, with the starts they have now. Two
  // that begin together keep the order they had. A player's video keeps its clips as his shifts stand.
  if (inclusion == Inclusion::kUncertain)
    std::stable_sort(
        clips.begin(), clips.end(), [](const Clip& left, const Clip& right) { return left.start_ms < right.start_ms; });
  // A range that is left with nothing of a shift is not cut: what it would show is time that joins two
  // shifts, and no picture of either. The clips name their ranges by the numbers the others then have.
  std::vector<ClipRange> kept;
  std::vector<size_t> number(fitted.size(), 0);
  for (size_t i = 0; i < fitted.size(); ++i) {
    number[i] = kept.size();
    if (holds[i])
      kept.push_back(fitted[i]);
  }
  for (Clip& clip : clips)
    clip.range = number[clip.range];
  plan->ranges = std::move(kept);
  plan->clips = std::move(clips);
  return absl::OkStatus();
}

Node Whole(int64_t number) {
  return Node::Whole(number);
}

// Writes bytes to a descriptor, all of them.
absl::Status WriteAll(int fd, std::string_view bytes, const std::string& what) {
  for (size_t at = 0; at < bytes.size();) {
    const ssize_t count = ::write(fd, bytes.data() + at, bytes.size() - at);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return Failure("cannot write " + what);
    at += static_cast<size_t>(count);
  }
  return absl::OkStatus();
}

absl::StatusOr<uint64_t> FreeBytesOf(int directory) {
  struct statvfs status {};
  if (::fstatvfs(directory, &status) != 0)
    return Failure("cannot ask the game's filesystem for its free space");
  return static_cast<uint64_t>(status.f_bavail) * static_cast<uint64_t>(status.f_frsize);
}

// Six characters no two exports at once are likely to draw alike.
std::string RandomSuffix() {
  static const char kAlphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
  std::random_device device;
  std::string suffix;
  for (int i = 0; i < 6; ++i)
    suffix.push_back(kAlphabet[device() % (sizeof(kAlphabet) - 1)]);
  return suffix;
}

// The two lists of a sidecar that say what stands where in the video: a shift a row of `clips`, and in a
// review file a candidate a row of `candidates`. The rows are alike but for three names.
struct ClipRows {
  std::vector<VideoClip> VideoSidecar::*rows;
  const char* name; // the member that holds the rows
  const char* what; // the member that holds a row's number, and what its id begins with
  const char* span; // the member that holds what the row is of, from when to when
  const char* spans; // and what that is called
};
constexpr ClipRows kShiftRows{&VideoSidecar::clips, "clips", "shift", "stay_ms", "stay"};
constexpr ClipRows kCandidateRows{&VideoSidecar::candidates, "candidates", "candidate", "span_ms", "span"};

// What an export refuses of the place a video goes to and of its size, in one wording for the export and for
// the look that a dry run takes (CheckPlayerVideoExport).
absl::Status NoDirectoryOfTheGame(const fs::path& videos) {
  return absl::FailedPreconditionError(
      videos.string() +
      " is a symbolic link or no directory: players' videos are written into a directory of "
      "the game itself");
}
absl::Status OnAnotherFilesystem(const fs::path& videos) {
  return absl::FailedPreconditionError(
      videos.string() +
      " is on another filesystem than the game's private state: a video is staged there and "
      "linked into place");
}
absl::Status LargerThanFree(const PlayerKey& player, uint64_t needed, const fs::path& game, uint64_t free_bytes) {
  return absl::FailedPreconditionError(
      "the video of " + PlayerName(player) + " is " + std::to_string(needed) + " bytes and " + game.string() + " has " +
      std::to_string(free_bytes) + " free: nothing is cut");
}
// A version is read back as far as nine digits (VersionOf): a video under a tenth would be no version to the
// next plan, which would cut it again at every run. So the last version is the last.
absl::Status NoVersionLeft(const fs::path& videos, const std::string& prefix) {
  return absl::FailedPreconditionError(
      videos.string() + " holds version " + std::to_string(kMaximumVersion) + " of " + prefix +
      ", the highest a video's name carries: no later version can be named");
}

// A file's bytes and their hash as the game holds them now; an empty hash where the file is not there.
absl::StatusOr<std::string> HashNow(const fs::path& file, size_t maximum, const std::string& what) {
  const auto bytes = json::ReadFile(file, maximum, what);
  if (absl::IsNotFound(bytes.status()))
    return std::string();
  if (!bytes.ok())
    return bytes.status();
  return json::Sha256Hex(*bytes);
}
} // namespace

std::string FileComponent(std::string_view text) {
  std::string cleaned;
  bool in_run = false;
  for (const char character : text) {
    const bool kept = Digit(character) || Small(character) || (character >= 'A' && character <= 'Z') ||
        character == '_' || character == '-';
    if (kept)
      cleaned.push_back(character);
    else if (!in_run)
      cleaned.push_back('_');
    in_run = !kept;
  }
  const size_t first = cleaned.find_first_not_of('_');
  if (first == std::string::npos)
    return {};
  return cleaned.substr(first, cleaned.find_last_not_of('_') - first + 1).substr(0, 64);
}

std::string VideoPrefix(const VideoName& name) {
  return name.game + "-shifts-" + name.side + "-" + name.number + "-" + name.route +
      (name.generation > 0 ? "-" + std::to_string(name.generation) : "") + (name.form.empty() ? "" : "-" + name.form);
}

std::string VideoFileName(const std::string& prefix, int64_t version) {
  return prefix + "-v" + std::to_string(version) + ".mp4";
}

int64_t HighestVersion(const std::vector<std::string>& entries, const std::string& prefix) {
  int64_t highest = 0;
  for (const std::string& name : entries) {
    std::string_view rest;
    const int64_t version = VersionOf(name, prefix, &rest);
    // The name ends with the version, or goes on with a point: a video, its sidecar, a picture of its stem.
    if (rest.empty() || rest[0] == '.')
      highest = std::max(highest, version);
  }
  return highest;
}

absl::Status ValidateVideoSidecar(const VideoSidecar& sidecar) {
  Rules rules;
  rules.Side("side", sidecar.side);
  rules.Number("number", sidecar.number);
  rules.Require(IsWord(sidecar.form, 16), "form", "must name what the video is: copy or review");
  rules.Stamp("created_utc", sidecar.created_utc);
  rules.Range("duration_ms", sidecar.duration_ms, 1, kMaximumTimeMs);
  rules.Hash("plan_sha256", sidecar.plan_sha256);
  rules.File("archive.name", sidecar.archive_name);
  rules.Range("archive.size", sidecar.archive_size, 0, int64_t{1} << 53);
  rules.Range("archive.frames", sidecar.archive_frames, 0, kMaximumCount);
  rules.Range("archive.start_time_ms", sidecar.archive_start_time_ms, 0, kMaximumTimeMs);
  rules.File("list.name", sidecar.list_name);
  rules.Hash("list.sha256", sidecar.list_sha256);
  rules.Range("corrections_revision", sidecar.corrections_revision, 0, kMaximumCount);

  rules.Require(
      !sidecar.ranges.empty() && sidecar.ranges.size() <= kMaximumVideoRanges,
      "ranges",
      "must hold from 1 to " + std::to_string(kMaximumVideoRanges) + " entries");
  // The ranges tile the video: each begins where the one before ends, the first at 0, and the last ends with
  // the video. So every position of the video lies in one range.
  int64_t at = 0;
  for (size_t i = 0; i < sidecar.ranges.size(); ++i) {
    const VideoRange& range = sidecar.ranges[i];
    const std::string row = At("ranges", i);
    rules.SpanOf(row, range.start_ms, range.end_ms);
    rules.Require(
        range.at_ms == at,
        row + ".at_ms",
        i == 0 ? "must be 0: the first range begins the video" : "must be where the range before it ends in the video");
    at += range.end_ms - range.start_ms;
  }
  rules.Require(at == sidecar.duration_ms, "duration_ms", "must be the length of the ranges together");

  for (const ClipRows& kind : {kShiftRows, kCandidateRows}) {
    const std::vector<VideoClip>& clips = sidecar.*kind.rows;
    rules.Limit(kind.name, clips.size(), kMaximumVideoClips);
    const std::string id = std::string(kind.what) + ":" + sidecar.side + ":" + sidecar.number + ":";
    const std::string span = std::string(".") + kind.span;
    for (size_t i = 0; i < clips.size(); ++i) {
      const VideoClip& clip = clips[i];
      const std::string row = At(kind.name, i);
      rules.Range(row + "." + kind.what, clip.shift, 1, kMaximumCount);
      rules.Range(row + ".period", clip.period, 0, 99);
      rules.Range(row + span + "[0]", clip.stay_start_ms, 0, kMaximumTimeMs);
      rules.Range(row + span + "[1]", clip.stay_end_ms, 0, kMaximumTimeMs);
      rules.Require(clip.stay_start_ms < clip.stay_end_ms, row + span + "[1]", "must be after " + row + span + "[0]");
      rules.Require(
          clip.id == id + std::to_string(clip.stay_start_ms / 1000),
          row + ".id",
          std::string("must be ") + kind.what + ":SIDE:NUMBER:SECOND of the video's player and the second its " +
              kind.spans + " begins in");
      rules.Range(row + ".range", clip.range, 0, static_cast<int64_t>(sidecar.ranges.size()) - 1);
      if (rules.status().ok()) {
        const VideoRange& range = sidecar.ranges[static_cast<size_t>(clip.range)];
        rules.Require(
            clip.at_ms >= range.at_ms && clip.at_ms < range.at_ms + (range.end_ms - range.start_ms),
            row + ".at_ms",
            "must lie in the clip's range");
      }
      rules.Require(
          !clip.title.empty() && clip.title.size() <= media::kMaximumSpliceChapterTitleBytes && IsLine(clip.title, 255),
          row + ".title",
          "must be a line of at most 255 bytes");
    }
  }
  return rules.status();
}

absl::StatusOr<std::string> PrintVideoSidecar(const VideoSidecar& sidecar) {
  if (const absl::Status rules = ValidateVideoSidecar(sidecar); !rules.ok())
    return rules;
  Node root = Node::Object();
  root.Set("schema", Node::Text(kVideoSidecarSchema));
  root.Set("side", Node::Text(sidecar.side));
  root.Set("number", Node::Text(sidecar.number));
  root.Set("form", Node::Text(sidecar.form));
  root.Set("created_utc", Node::Text(sidecar.created_utc));
  root.Set("duration_ms", Whole(sidecar.duration_ms));
  root.Set("plan_sha256", Node::Text(sidecar.plan_sha256));
  Node archive = Node::Object();
  archive.Set("name", Node::Text(sidecar.archive_name));
  archive.Set("size", Whole(sidecar.archive_size));
  archive.Set("frames", Whole(sidecar.archive_frames));
  archive.Set("start_time_ms", Whole(sidecar.archive_start_time_ms));
  root.Set("archive", archive);
  Node list = Node::Object();
  list.Set("name", Node::Text(sidecar.list_name));
  list.Set("sha256", Node::Text(sidecar.list_sha256));
  root.Set("list", list);
  root.Set("corrections_revision", Whole(sidecar.corrections_revision));
  Node ranges = Node::Array();
  for (const VideoRange& range : sidecar.ranges) {
    Node row = Node::Object();
    row.Set("start_ms", Whole(range.start_ms));
    row.Set("end_ms", Whole(range.end_ms));
    row.Set("at_ms", Whole(range.at_ms));
    ranges.Add(row);
  }
  root.Set("ranges", ranges);
  for (const ClipRows& kind : {kShiftRows, kCandidateRows}) {
    // A video without candidates has no such member: a player's video, and a review file of shifts alone.
    if (kind.rows == &VideoSidecar::candidates && sidecar.candidates.empty())
      continue;
    Node clips = Node::Array();
    for (const VideoClip& clip : sidecar.*kind.rows) {
      Node row = Node::Object();
      row.Set(kind.what, Whole(clip.shift));
      row.Set("id", Node::Text(clip.id));
      if (clip.period > 0)
        row.Set("period", Whole(clip.period));
      Node stay = Node::Array();
      stay.Add(Whole(clip.stay_start_ms));
      stay.Add(Whole(clip.stay_end_ms));
      row.Set(kind.span, stay);
      row.Set("range", Whole(clip.range));
      row.Set("at_ms", Whole(clip.at_ms));
      row.Set("title", Node::Text(clip.title));
      clips.Add(row);
    }
    root.Set(kind.name, clips);
  }
  std::string text = json::Print(root);
  if (text.size() > kMaximumVideoSidecarBytes)
    return absl::InvalidArgumentError(
        std::string("the sidecar is larger than ") + kWhat + " may be (" + std::to_string(kMaximumVideoSidecarBytes) +
        " bytes at most)");
  return text;
}

absl::StatusOr<VideoSidecar> ParseVideoSidecar(std::string_view text) {
  if (text.size() > kMaximumVideoSidecarBytes)
    return absl::InvalidArgumentError(
        std::string("is larger than ") + kWhat + " (" + std::to_string(kMaximumVideoSidecarBytes) + " bytes at most)");
  const auto document = json::Parse(text);
  if (!document.ok())
    return absl::DataLossError("is not JSON: " + std::string(document.status().message()));
  if (const absl::Status schema = rules::CheckSchema(*document, kWhat, kVideoSidecarSchema); !schema.ok())
    return schema;
  absl::Status fault;
  Fields top(*document, "", &fault);
  VideoSidecar sidecar;
  sidecar.side = top.Text("side", kMaximumTextBytes);
  sidecar.number = top.Text("number", kMaximumTextBytes);
  sidecar.form = top.Text("form", kMaximumTextBytes);
  sidecar.created_utc = top.Text("created_utc", kMaximumTextBytes);
  sidecar.duration_ms = top.Whole("duration_ms", INT64_MIN, INT64_MAX);
  sidecar.plan_sha256 = top.Text("plan_sha256", kMaximumTextBytes);
  {
    Fields archive(top.Object("archive"), "archive", &fault);
    sidecar.archive_name = archive.Text("name", kMaximumTextBytes);
    sidecar.archive_size = archive.Whole("size", INT64_MIN, INT64_MAX);
    sidecar.archive_frames = archive.Whole("frames", INT64_MIN, INT64_MAX);
    sidecar.archive_start_time_ms = archive.Whole("start_time_ms", INT64_MIN, INT64_MAX);
  }
  {
    Fields list(top.Object("list"), "list", &fault);
    sidecar.list_name = list.Text("name", kMaximumTextBytes);
    sidecar.list_sha256 = list.Text("sha256", kMaximumTextBytes);
  }
  sidecar.corrections_revision = top.Whole("corrections_revision", INT64_MIN, INT64_MAX);
  const Node ranges = top.Array("ranges", kMaximumVideoRanges);
  for (size_t i = 0; i < ranges.Size() && fault.ok(); ++i) {
    Fields row(ranges.Element(i), At("ranges", i), &fault);
    VideoRange range;
    range.start_ms = row.Whole("start_ms", INT64_MIN, INT64_MAX);
    range.end_ms = row.Whole("end_ms", INT64_MIN, INT64_MAX);
    range.at_ms = row.Whole("at_ms", INT64_MIN, INT64_MAX);
    sidecar.ranges.push_back(range);
  }
  for (const ClipRows& kind : {kShiftRows, kCandidateRows}) {
    // The clips have to be there; the candidates are a review file's, and a file without them has none.
    const Node clips = kind.rows == &VideoSidecar::clips ? top.Array(kind.name, kMaximumVideoClips)
                                                         : top.ArrayIf(kind.name, kMaximumVideoClips);
    const std::string span = std::string(".") + kind.span;
    for (size_t i = 0; i < clips.Size() && fault.ok(); ++i) {
      const std::string place = At(kind.name, i);
      Fields row(clips.Element(i), place, &fault);
      VideoClip clip;
      clip.shift = row.Whole(kind.what, INT64_MIN, INT64_MAX);
      clip.id = row.Text("id", kMaximumTextBytes);
      clip.period = row.WholeIf("period", INT64_MIN, INT64_MAX).value_or(0);
      const Node stay = row.Array(kind.span, 2);
      if (row.ok() && stay.Size() != 2)
        row.Fail(kind.span, std::string("must be the ") + kind.spans + "'s start and its end");
      clip.stay_start_ms = json::WholeElement(stay, 0, place + span + "[0]", INT64_MIN, INT64_MAX, &fault);
      clip.stay_end_ms = json::WholeElement(stay, 1, place + span + "[1]", INT64_MIN, INT64_MAX, &fault);
      clip.range = row.Whole("range", INT64_MIN, INT64_MAX);
      clip.at_ms = row.Whole("at_ms", INT64_MIN, INT64_MAX);
      clip.title = row.Text("title", kMaximumTextBytes);
      (sidecar.*kind.rows).push_back(std::move(clip));
    }
  }
  if (!fault.ok())
    return fault;
  if (const absl::Status rules = ValidateVideoSidecar(sidecar); !rules.ok())
    return rules;
  return sidecar;
}

absl::StatusOr<VideoSidecar> ReadVideoSidecar(const std::filesystem::path& file) {
  const auto text = json::ReadFile(file, kMaximumVideoSidecarBytes, kWhat);
  if (!text.ok())
    return text.status();
  auto sidecar = ParseVideoSidecar(*text);
  if (!sidecar.ok())
    return absl::Status(sidecar.status().code(), file.string() + ": " + std::string(sidecar.status().message()));
  return sidecar;
}

std::optional<int64_t> GameTimeAt(const VideoSidecar& sidecar, int64_t position_ms) {
  for (const VideoRange& range : sidecar.ranges)
    if (position_ms >= range.at_ms && position_ms < range.at_ms + (range.end_ms - range.start_ms))
      return range.start_ms + (position_ms - range.at_ms);
  return std::nullopt;
}

PublishedVideos ListVideos(const std::filesystem::path& game) {
  PublishedVideos found;
  const fs::path directory = game / kVideoDirectory;
  const std::string_view suffix = kVideoSidecarSuffix;
  std::vector<std::string> sidecars;
  for (const std::string& name : Entries(directory))
    if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0)
      sidecars.push_back(name);
  // In the order of their names, so that which are read of a directory that holds too many does not depend
  // on the order a file system lists them in.
  std::sort(sidecars.begin(), sidecars.end());
  for (const std::string& name : sidecars) {
    if (found.videos.size() + found.unread.size() >= kMaximumListedVideos) {
      found.more = true;
      break;
    }
    auto sidecar = ReadVideoSidecar(directory / name);
    if (!sidecar.ok()) {
      found.unread.push_back(name);
      continue;
    }
    PublishedVideo video;
    video.file_name = name.substr(0, name.size() - suffix.size());
    // The K of a name that ends -vK.mp4, K at most nine digits.
    const std::string& file = video.file_name;
    size_t at = file.size() >= 4 && file.compare(file.size() - 4, 4, ".mp4") == 0 ? file.size() - 4 : 0;
    int64_t place = 1;
    for (; at > 0 && Digit(file[at - 1]) && place <= 100'000'000; --at, place *= 10)
      video.version += (file[at - 1] - '0') * place;
    if (at < 2 || file.compare(at - 2, 2, "-v") != 0)
      video.version = 0;
    struct stat status {};
    video.present = ::lstat((directory / file).c_str(), &status) == 0 && S_ISREG(status.st_mode);
    video.sidecar = std::move(*sidecar);
    found.videos.push_back(std::move(video));
  }
  std::stable_sort(
      found.videos.begin(), found.videos.end(), [](const PublishedVideo& left, const PublishedVideo& right) {
        return std::tie(left.sidecar.created_utc, left.version, left.file_name) <
            std::tie(right.sidecar.created_utc, right.version, right.file_name);
      });
  return found;
}

absl::StatusOr<VideoSource> OpenVideoSource(const VideoSourceRequest& request) {
  VideoSource source;
  source.game = request.game;
  source.review = request.review;
  const auto chosen = ChooseList(request.game, request.list, request.run);
  if (!chosen.ok())
    return chosen.status();
  source.list_name = chosen->name;
  const fs::path list_file = ListPath(request.game, chosen->name);
  {
    const auto text = json::ReadFile(list_file, kMaximumShiftListBytes, "a shift list");
    if (!text.ok())
      return text.status();
    auto list = ParseShiftList(*text);
    if (!list.ok())
      return absl::Status(list.status().code(), list_file.string() + ": " + std::string(list.status().message()));
    source.list = std::move(*list);
    source.list_sha256 = json::Sha256Hex(*text);
  }
  const ShiftList& list = source.list;

  auto corrections = LoadCorrections(CorrectionsPath(request.game));
  if (!corrections.ok())
    return corrections.status();
  source.corrections_revision = corrections->corrections.revision;
  source.corrections_sha256 = corrections->sha256;
  if (!corrections->sha256.empty()) {
    bool compared = false;
    if (const absl::Status clock = CheckSameClock(corrections->corrections.clock, list.clock, &compared); !clock.ok())
      return clock;
    if (!compared)
      source.notes.push_back(
          "the game's corrections and the list " + chosen->name +
          " state nothing of their clocks that can be compared: that they are on one clock is taken on trust");
  }
  source.effective = EffectiveShifts(list, corrections->corrections, request.correct);

  // The list's own run, by its label and number: a detection's are its list's, an import's its archive's.
  const std::string own_archive = list.source.archive ? list.source.archive->name : std::string();
  bool run_known = !chosen->imported;
  std::string run_label = chosen->label;
  int64_t run_number = chosen->run;
  if (chosen->imported)
    if (const auto parsed = AsArchive(request.game_id, own_archive)) {
      run_known = true;
      run_label = parsed->label;
      run_number = parsed->generation;
    }
  const auto of_run = [&](const std::string& name) {
    const auto parsed = AsArchive(request.game_id, name);
    return name == own_archive ||
        (run_known && parsed && parsed->label == run_label && parsed->generation == run_number);
  };
  const auto is_file = [&](const std::string& name) {
    struct stat status {};
    return ::stat((request.game / name).c_str(), &status) == 0 && S_ISREG(status.st_mode);
  };

  if (!request.archive.empty()) {
    // An archive is named by its file name in the game directory; a path there is taken for its last part.
    const fs::path given = request.archive;
    std::error_code error;
    source.archive_name = given.filename().string();
    if (source.archive_name.empty() ||
        (given.has_parent_path() && !fs::equivalent(given.parent_path(), request.game, error)))
      return absl::InvalidArgumentError(
          request.archive + " is not a file of the game directory: an archive is named by its file name there");
    if (!is_file(source.archive_name))
      return absl::NotFoundError(source.archive_name + " is not in the game directory");
  } else {
    // The archives of the list's run that are in the game directory, by kind.
    std::vector<std::pair<std::string, std::string>> candidates; // kind, name
    if (run_known)
      for (const auto& archive : recording::DiscoverPublishedArchives(request.game, request.game_id))
        if (archive.label == run_label && archive.generation == run_number)
          candidates.emplace_back(archive.kind, archive.name);
    const bool own_listed = std::any_of(
        candidates.begin(), candidates.end(), [&](const auto& candidate) { return candidate.second == own_archive; });
    if (!own_listed && is_file(own_archive)) {
      const auto parsed = AsArchive(request.game_id, own_archive);
      candidates.emplace_back(parsed ? parsed->kind : std::string(), own_archive);
    }
    if (candidates.empty())
      return absl::NotFoundError(
          run_known || !own_archive.empty()
              ? "no archive of the run of the list " + chosen->name +
                  " is in the game directory: name the archive to cut from with --archive"
              : "the list " + chosen->name + " names no archive: name the one to cut from with --archive");
    for (const std::string& kind : request.route.empty() ? request.routes : std::vector<std::string>{request.route}) {
      std::vector<std::string> of_kind;
      for (const auto& [candidate_kind, name] : candidates)
        if (candidate_kind == kind)
          of_kind.push_back(name);
      if (of_kind.size() > 1) {
        std::string names;
        for (const std::string& name : of_kind)
          names += (names.empty() ? "" : ", ") + name;
        return absl::InvalidArgumentError(
            "the run of the list " + chosen->name + " has more than one " + kind + " archive: name one of " + names +
            " with --archive");
      }
      if (of_kind.size() == 1) {
        source.archive_name = of_kind[0];
        break;
      }
    }
    if (source.archive_name.empty() && !request.route.empty())
      return absl::NotFoundError(
          "the run of the list " + chosen->name + " has no " + request.route + " archive in the game directory");
    // The list's own archive is of none of the kinds: an older master, or a file that is named as none.
    if (source.archive_name.empty() && is_file(own_archive))
      source.archive_name = own_archive;
    if (source.archive_name.empty())
      return absl::NotFoundError(
          "the run of the list " + chosen->name +
          " has no archive of the kinds a video is cut from in the game directory: name one with --archive");
  }
  source.archive_path = request.game / source.archive_name;
  if (const auto parsed = AsArchive(request.game_id, source.archive_name)) {
    source.route = parsed->route;
    source.generation = parsed->generation;
  } else {
    source.route = "archive";
  }

  // The list's own archive has to be the file the list knew, wherever its start is read.
  if (source.archive_name == own_archive)
    if (const absl::Status bound = CheckArchiveBinding(list, request.game); !bound.ok())
      return bound;
  // Where the archive begins. An archive of the list's own run begins where the list's clock does, where the
  // list states that; the start of any other is read as an import reads one, and no start is assumed.
  const bool own_run = of_run(source.archive_name);
  if (own_run && list.clock.origin_ns) {
    source.times.start_ms = *list.clock.origin_ns / kMillisecond;
    source.start_source = list.clock.origin_source;
    // Highlights writes a start its operator typed into an archive's sidecar: the list's origin is what counts.
    const auto beside = recording::ReadArchiveSidecar(source.archive_path);
    if (beside.ok() && beside->start_time_ms != source.times.start_ms)
      source.notes.push_back(
          "the sidecar of " + source.archive_name + " states another start, " + FormatTime(beside->start_time_ms) +
          ", which is not used: the list's clock begins at " + FormatTime(source.times.start_ms));
  } else {
    ArchiveStartRequest start;
    start.game = request.game;
    start.game_id = request.game_id;
    start.archive_name = source.archive_name;
    const auto origin = FindArchiveStart(start);
    if (!origin.ok())
      return absl::Status(
          origin.status().code(),
          std::string(origin.status().message()) + ": a video is cut only from an archive whose start is known");
    source.times.start_ms = origin->ns / kMillisecond;
    source.start_source = origin->source;
    source.notes.insert(source.notes.end(), origin->notes.begin(), origin->notes.end());
    if (!own_run)
      source.notes.push_back(
          source.archive_name + " is not an archive of the list's own run: it is taken to be on the list's clock");
  }

  auto index = media::ReadMp4Index(source.archive_path);
  if (!index.ok())
    return index.status();
  source.index = std::move(*index);
  // An index has a picture: a video track without one is not read.
  const media::Mp4SampleTable& video = source.index.video;
  if (source.archive_name == own_archive && list.source.archive->frames &&
      *list.source.archive->frames != static_cast<int64_t>(video.samples()))
    return absl::FailedPreconditionError(
        source.archive_name + " has " + std::to_string(video.samples()) + " pictures and had " +
        std::to_string(*list.source.archive->frames) + " when the list was made: it is another file");
  // The game time its pictures run from and to, in whole milliseconds inside them.
  source.times.first_ms = source.times.start_ms + (video.presentation_ns(0) + kMillisecond - 1) / kMillisecond;
  source.times.end_ms = source.times.start_ms + EndNs(video) / kMillisecond;
  return source;
}

absl::StatusOr<PlayerVideoPlan> PlanPlayerVideo(
    const VideoSource& source,
    const PlayerKey& key,
    const VideoSettings& settings,
    Inclusion inclusion) {
  const EffectivePlayer* player = FindPlayer(source.effective, key);
  if (!player)
    return absl::NotFoundError("the list " + source.list_name + " holds no player " + PlayerName(key));
  PlayerVideoPlan plan;
  plan.player = key;
  plan.clips = PlanClips(*player, source.list, settings, inclusion, source.times, source.review);
  if (const absl::Status fitted = Fit(source, inclusion, &plan.clips, &plan.unstartable); !fitted.ok())
    return fitted;
  if (plan.clips.clips.empty()) {
    plan.nothing = NothingToCut(key, plan.clips, plan.unstartable, inclusion);
    return plan;
  }
  // A video holds so many clips and so many ranges, as its sidecar does. Neither bounds the other: a stay
  // that a long stoppage or off-time cuts in pieces lies in more than one range, and one range holds the
  // clips of several shifts.
  if (plan.clips.clips.size() > kMaximumVideoClips)
    return absl::FailedPreconditionError(
        PlayerName(key) + " has more shifts than one video holds (" + std::to_string(kMaximumVideoClips) + ")");
  if (plan.clips.ranges.size() > kMaximumVideoRanges)
    return absl::FailedPreconditionError(
        "the shifts of " + PlayerName(key) + " are cut in more ranges than one video holds (" +
        std::to_string(kMaximumVideoRanges) + ")");

  const int64_t origin = source.times.start_ms;
  std::vector<media::SpliceRange> wanted;
  for (const ClipRange& range : plan.clips.ranges) {
    plan.asked.push_back({range.start_ms, range.end_ms});
    wanted.push_back({(range.start_ms - origin) * kMillisecond, (range.end_ms - origin) * kMillisecond});
  }
  // A chapter a shift, where its picture lands. A chapter list holds 255: a video of more has none, and its
  // sidecar is the index all the same.
  media::SpliceOptions options;
  if (plan.clips.clips.size() <= media::kMaximumSpliceChapters) {
    for (const Clip& clip : plan.clips.clips)
      options.chapters.push_back({(clip.start_ms - origin) * kMillisecond, clip.title});
  } else {
    plan.notes.push_back(
        "more than " + std::to_string(media::kMaximumSpliceChapters) +
        " shifts, so the video has no chapter list: its sidecar says where each shift is");
  }
  auto splice = media::PlanMp4Splice(source.archive_path, source.index, wanted, options);
  if (!splice.ok())
    return splice.status();
  plan.splice = std::move(*splice);
  // What the cut copies has to keep to the off-time beside each range: the fit asked for that.
  if (!KeepsOffTime(plan.clips.ranges, plan.splice.ranges, plan.splice.whole_groups, origin))
    return absl::InternalError("the cut for " + PlayerName(key) + " would show time a person removed: nothing is cut");
  if (plan.splice.whole_groups)
    plan.notes.push_back(
        "the archive may show its pictures in another order than it stores them, so each range ends with a whole "
        "group of pictures");

  VideoSidecar& sidecar = plan.sidecar;
  sidecar.side = key.side;
  sidecar.number = key.number;
  sidecar.form = inclusion == Inclusion::kUncertain ? "review" : "copy";
  sidecar.duration_ms = Rounded(plan.splice.duration_ns);
  sidecar.archive_name = source.archive_name;
  sidecar.archive_size = static_cast<int64_t>(source.index.file_size);
  sidecar.archive_frames = static_cast<int64_t>(source.index.video.samples());
  sidecar.archive_start_time_ms = origin;
  sidecar.list_name = source.list_name + ".json";
  sidecar.list_sha256 = source.list_sha256;
  sidecar.corrections_revision = source.corrections_revision;
  // The ranges as they were copied, each from the picture the cut began it on. They tile the video to the
  // millisecond: a range's length is the distance to where the next begins.
  for (size_t i = 0; i < plan.splice.ranges.size(); ++i) {
    VideoRange range;
    range.at_ms = Rounded(plan.splice.range_at_ns[i]);
    const int64_t next =
        i + 1 < plan.splice.ranges.size() ? Rounded(plan.splice.range_at_ns[i + 1]) : sidecar.duration_ms;
    range.start_ms = origin + Rounded(plan.splice.ranges[i].start_ns);
    range.end_ms = range.start_ms + (next - range.at_ms);
    sidecar.ranges.push_back(range);
  }
  for (const Clip& clip : plan.clips.clips) {
    const ClipRows& kind = clip.candidate > 0 ? kCandidateRows : kShiftRows;
    VideoClip made;
    made.shift = clip.candidate > 0 ? clip.candidate : clip.shift;
    made.id =
        std::string(kind.what) + ":" + key.side + ":" + key.number + ":" + std::to_string(clip.stay_start_ms / 1000);
    made.period = clip.period;
    made.stay_start_ms = clip.stay_start_ms;
    made.stay_end_ms = clip.stay_end_ms;
    made.range = static_cast<int64_t>(clip.range);
    const int64_t into = (clip.start_ms - origin) * kMillisecond - plan.splice.ranges[clip.range].start_ns;
    made.at_ms = Rounded(plan.splice.range_at_ns[clip.range] + into);
    made.title = clip.title;
    (sidecar.*kind.rows).push_back(std::move(made));
  }
  plan.sha256 = PlanSha256(source.archive_name, sidecar.archive_size, origin, plan.asked, plan.clips.clips);
  sidecar.plan_sha256 = plan.sha256;

  // The video's name: the game directory's own as the command was given it, cleaned, then who and from which
  // archive. A path that ends in a slash or a point has no last part, and is asked where it leads.
  std::string directory = source.game.lexically_normal().filename().string();
  if (directory.empty() || directory == "." || directory == "..") {
    std::error_code error;
    directory = fs::weakly_canonical(source.game, error).filename().string();
  }
  VideoName name;
  name.game = FileComponent(directory);
  if (name.game.empty())
    return absl::InvalidArgumentError(
        "the name of the game directory gives a video no name: it holds no letter and no digit");
  name.side = key.side;
  name.number = key.number;
  name.route = source.route;
  name.generation = source.generation;
  name.form = inclusion == Inclusion::kUncertain ? "review" : "";
  plan.prefix = VideoPrefix(name);
  plan.current = CurrentVideo(source.game, plan.prefix, plan.sha256);
  plan.next_name = VideoFileName(plan.prefix, HighestVersion(Entries(source.game / kVideoDirectory), plan.prefix) + 1);
  return plan;
}

bool IsCurrentCut(const VideoSource& source, const VideoSidecar& sidecar, const VideoSettings& settings) {
  if (sidecar.plan_sha256.empty() || sidecar.archive_name != source.archive_name)
    return false;
  const bool review = sidecar.form == "review";
  for (const Inclusion inclusion : {Inclusion::kCertain, Inclusion::kAll, Inclusion::kUncertain}) {
    if ((inclusion == Inclusion::kUncertain) != review)
      continue;
    // As the settings cut it, and as `--no-trim` does where they trim.
    for (const bool trim : settings.trim_to_play ? std::vector<bool>{true, false} : std::vector<bool>{false}) {
      VideoSettings cut = settings;
      cut.trim_to_play = trim;
      const auto plan = PlanPlayerVideo(source, {sidecar.side, sidecar.number}, cut, inclusion);
      if (plan.ok() && plan->sha256 == sidecar.plan_sha256)
        return true;
    }
  }
  return false;
}

bool KeepsOffTime(
    const std::vector<ClipRange>& ranges,
    const std::vector<media::SpliceRange>& copied,
    bool whole_groups,
    int64_t archive_start_ms) {
  for (size_t i = 0; i < ranges.size(); ++i) {
    const ClipRange& range = ranges[i];
    if (range.not_before_ms && copied[i].start_ns < (*range.not_before_ms - archive_start_ms) * kMillisecond)
      return false;
    if (whole_groups && range.not_after_ms &&
        copied[i].end_ns > (*range.not_after_ms - archive_start_ms) * kMillisecond)
      return false;
  }
  return true;
}

absl::StatusOr<uint64_t> FreeBytes(const std::filesystem::path& game) {
  const Closing directory{::open(game.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
  if (directory.fd < 0)
    return Failure("cannot open " + game.string());
  return FreeBytesOf(directory.fd);
}

absl::Status CheckPlayerVideoExport(const VideoSource& source, const PlayerVideoPlan& plan, const VideoExport& how) {
  if (plan.clips.clips.empty())
    return absl::InvalidArgumentError("the plan of " + PlayerName(plan.player) + " holds nothing to cut");
  const fs::path& game = source.game;
  const fs::path videos = game / kVideoDirectory;
  VideoSidecar sidecar = plan.sidecar;
  sidecar.created_utc = how.created_utc;
  const auto sidecar_text = PrintVideoSidecar(sidecar);
  if (!sidecar_text.ok())
    return sidecar_text.status();

  const Closing root{::open(game.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
  if (root.fd < 0)
    return Failure("cannot open " + game.string());
  // GAME/shifts as it stands. Where it is not there the export makes it in the game's own directory, and that
  // directory is asked in its place.
  const Closing directory{::openat(root.fd, kVideoDirectory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
  if (directory.fd < 0 && errno != ENOENT)
    return NoDirectoryOfTheGame(videos);
  const int published = directory.fd >= 0 ? directory.fd : root.fd;
  // Where the export stages: `work/` of the shift directory, or the deepest directory above it that is there,
  // in which the export makes the rest. Each is opened from the one above it without following a link, as the
  // shift lock opens them: a link or a file in the place of one is the lock's to refuse, and a link is not
  // followed to where it leads, which is not where the export would stage.
  const fs::path shifts = ShiftDirectory(game);
  Closing staging;
  int staged = root.fd;
  for (const fs::path& name : {shifts.parent_path().filename(), shifts.filename(), fs::path("work")}) {
    const int below = ::openat(staged, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (below < 0)
      break;
    if (staging.fd >= 0)
      ::close(staging.fd);
    staged = staging.fd = below;
  }
  struct stat staged_on {
  }, published_on{};
  if (::fstat(staged, &staged_on) != 0)
    return Failure("cannot look at " + game.string());
  if (::fstat(published, &published_on) != 0)
    return Failure("cannot look at " + videos.string());
  if (staged_on.st_dev != published_on.st_dev)
    return OnAnotherFilesystem(videos);
  if (HighestVersion(Entries(videos), plan.prefix) >= kMaximumVersion)
    return NoVersionLeft(videos, plan.prefix);

  const auto free_bytes = how.free_bytes ? how.free_bytes(published) : FreeBytesOf(published);
  if (!free_bytes.ok())
    return free_bytes.status();
  const uint64_t needed = plan.splice.bytes + sidecar_text->size();
  if (needed > *free_bytes)
    return LargerThanFree(plan.player, needed, game, *free_bytes);
  return absl::OkStatus();
}

absl::StatusOr<ExportedVideo> ExportPlayerVideo(
    const VideoSource& source,
    const PlayerVideoPlan& plan,
    const VideoExport& how) {
  if (plan.clips.clips.empty())
    return absl::InvalidArgumentError("the plan of " + PlayerName(plan.player) + " holds nothing to cut");
  const fs::path& game = source.game;
  const fs::path videos = game / kVideoDirectory;
  const auto stopped = [&] { return how.waiting.cancelled && how.waiting.cancelled(); };
  if (const absl::Status free = CheckGameIsFree(game, how.patience, how.waiting.cancelled); !free.ok())
    return free;
  const auto lock = ShiftLock::Take(game, how.waiting);
  if (!lock.ok())
    return lock.status();
  // The wait for the lock can be as long as another player's export: who owns the game is asked again.
  if (const absl::Status free = CheckGameIsFree(game, how.patience, how.waiting.cancelled); !free.ok())
    return free;

  // Under the lock nobody changes the documents: are they still the ones the plan was made from?
  const auto list_now = HashNow(ListPath(game, source.list_name), kMaximumShiftListBytes, "a shift list");
  const auto corrections_now = HashNow(CorrectionsPath(game), kMaximumCorrectionsBytes, "a game's corrections");
  if (!list_now.ok())
    return list_now.status();
  if (!corrections_now.ok())
    return corrections_now.status();
  if (*list_now != source.list_sha256 || *corrections_now != source.corrections_sha256)
    return ExportedVideo{VideoOutcome::kStale, {}};
  // And another export may have written this very video while this one waited.
  if (const std::string current = CurrentVideo(game, plan.prefix, plan.sha256); !current.empty())
    return ExportedVideo{VideoOutcome::kCurrent, videos / current};

  VideoSidecar sidecar = plan.sidecar;
  sidecar.created_utc = how.created_utc;
  const auto sidecar_text = PrintVideoSidecar(sidecar);
  if (!sidecar_text.ok())
    return sidecar_text.status();

  // What a dead export left under work/ goes: this export holds the lock, so it belongs to no live one.
  const auto opened = (*lock)->OpenWork();
  if (!opened.ok())
    return opened.status();
  const Closing work{*opened};

  // GAME/shifts, a directory of the game itself: the staged file is linked into it, which a link to another
  // disk could not take.
  const Closing root{::open(game.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
  if (root.fd < 0)
    return Failure("cannot open " + game.string());
  if (::mkdirat(root.fd, kVideoDirectory, 0777) != 0 && errno != EEXIST)
    return Failure("cannot make " + videos.string());
  const Closing directory{::openat(root.fd, kVideoDirectory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
  if (directory.fd < 0)
    return NoDirectoryOfTheGame(videos);
  struct stat staged_on {
  }, published_on{};
  if (::fstat(work.fd, &staged_on) != 0 || ::fstat(directory.fd, &published_on) != 0)
    return Failure("cannot look at " + videos.string());
  if (staged_on.st_dev != published_on.st_dev)
    return OnAnotherFilesystem(videos);
  // No version is left for the video: said before it is cut. The names are looked at again when it is.
  if (HighestVersion(Entries(videos), plan.prefix) >= kMaximumVersion)
    return NoVersionLeft(videos, plan.prefix);

  const auto free_bytes = how.free_bytes ? how.free_bytes(directory.fd) : FreeBytesOf(directory.fd);
  if (!free_bytes.ok())
    return free_bytes.status();
  const uint64_t needed = plan.splice.bytes + sidecar_text->size();
  if (needed > *free_bytes)
    return LargerThanFree(plan.player, needed, game, *free_bytes);

  // The staging directory: export-XXXXXX under work/, on the game's filesystem.
  std::string staging;
  for (int attempt = 0; staging.empty(); ++attempt) {
    const std::string name = "export-" + RandomSuffix();
    if (::mkdirat(work.fd, name.c_str(), 0700) == 0)
      staging = name;
    else if (errno != EEXIST || attempt + 1 >= kMaximumAttempts)
      return Failure("cannot make a staging directory under " + ShiftDirectory(game).string() + "/work");
  }
  const Closing stage{::openat(work.fd, staging.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
  const std::string staged_video = "video.mp4", staged_sidecar = "sidecar.json";
  // Whatever happens, the staged names and their directory go; a published video stays.
  const auto clear = [&] {
    if (stage.fd >= 0) {
      ::unlinkat(stage.fd, staged_video.c_str(), 0);
      ::unlinkat(stage.fd, staged_sidecar.c_str(), 0);
    }
    ::unlinkat(work.fd, staging.c_str(), AT_REMOVEDIR);
  };
  if (stage.fd < 0) {
    const absl::Status failure = Failure("cannot open the staging directory");
    clear();
    return failure;
  }
  const auto tell = [&](VideoStage step) {
    if (how.stage)
      how.stage(step);
  };
  absl::Status status;
  {
    // The video gets the mode any new file of this user gets, as a published archive has.
    Closing video{::openat(stage.fd, staged_video.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666)};
    if (video.fd < 0) {
      status = Failure("cannot create the staged video");
    } else {
      tell(VideoStage::kCopy);
      // The staged file is handed to the file system while it is written, a stride at a time, as `cut`
      // hands its output over. Otherwise the whole video waits in memory for one synchronization, or for
      // the close of a video that is given up, and over a network share either lasts as long as sending
      // all of it.
      media::Writeback writeback(video.fd);
      status = media::SpliceMp4(
          source.archive_path,
          source.index,
          plan.splice,
          video.fd,
          // A write the file system did not take ends the copy as a stop does; what it was is said below.
          [&] { return writeback.failure() != 0 || stopped(); },
          [&](uint64_t done) {
            // The hand-over first: it can wait, and until it is through the count a caller has is the one
            // before this write. So where the last write completes a stride, the last byte is told when
            // that stride's hand-over is through, and not before a wait that tells nothing.
            writeback.Written(done);
            if (how.progress)
              how.progress(done, plan.splice.bytes);
          });
      if (writeback.failure() != 0)
        status =
            absl::UnknownError("cannot write the staged video: " + std::string(std::strerror(writeback.failure())));
      if (status.ok()) {
        tell(VideoStage::kPublish);
        if (::fsync(video.fd) != 0)
          status = Failure("cannot synchronize the staged video");
        else if (stopped())
          status = absl::CancelledError("stopped before the video was published");
      }
      // A staged file that is given up is closed and removed. Over a network share the close sends what
      // the share does not have yet, under 40 MiB, only for it to be removed; emptying the file first
      // would not spare that: the share's client writes before it truncates (measured for `cut`,
      // docs/shift-videos.md).
      if (!status.ok())
        tell(VideoStage::kDiscard);
      const int closed = ::close(video.fd);
      video.fd = -1;
      if (closed != 0 && status.ok())
        status = Failure("cannot close the staged video");
    }
  }
  if (!status.ok()) {
    clear();
    return status;
  }

  // Published under the version after the highest that any entry of the directory has, without replacing a
  // file: a name that appears meanwhile is passed over, and the version after it is tried, up to the last a
  // name carries.
  std::string name;
  int64_t version = HighestVersion(Entries(videos), plan.prefix);
  for (int attempt = 0; name.empty(); ++attempt) {
    if (version >= kMaximumVersion) {
      status = NoVersionLeft(videos, plan.prefix);
      clear();
      return status;
    }
    const std::string candidate = VideoFileName(plan.prefix, ++version);
    if (how.before_publish)
      how.before_publish(candidate);
    if (::linkat(stage.fd, staged_video.c_str(), directory.fd, candidate.c_str(), 0) == 0) {
      name = candidate;
    } else if (errno != EEXIST || attempt + 1 >= kMaximumAttempts) {
      status = Failure("cannot publish the video as " + (videos / candidate).string());
      clear();
      return status;
    }
  }
  const fs::path published = videos / name;
  {
    Closing beside{
        ::openat(stage.fd, staged_sidecar.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666)};
    if (beside.fd < 0)
      status = Failure("cannot create the staged sidecar");
    else
      status = WriteAll(beside.fd, *sidecar_text, "the staged sidecar");
    if (status.ok() && ::fsync(beside.fd) != 0)
      status = Failure("cannot synchronize the staged sidecar");
  }
  const std::string sidecar_name = name + kVideoSidecarSuffix;
  if (status.ok() && ::linkat(stage.fd, staged_sidecar.c_str(), directory.fd, sidecar_name.c_str(), 0) != 0)
    status = Failure("cannot publish the sidecar " + (videos / sidecar_name).string());
  // Both files have their names now. The flush of their directory is what makes the names themselves last
  // through a power cut, and it can still fail.
  const bool both = status.ok();
  if (status.ok() && ::fsync(directory.fd) != 0)
    status = Failure("cannot synchronize " + videos.string());
  clear();
  // A video that has its name is not this export's to take back: what is there is said, with what failed.
  if (!status.ok())
    return absl::Status(
        status.code(),
        both ? "the video is published as " + published.string() +
                ", and its sidecar beside it, but a step after that failed: " + std::string(status.message()) +
                ". The two files are left as they are"
             : "the video is published as " + published.string() +
                ", but its sidecar is not: " + std::string(status.message()));
  return ExportedVideo{VideoOutcome::kWritten, published};
}

} // namespace hm::shifts
