#include "hstream/src/libs/shifts/ShiftStills.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <new>
#include <system_error>
#include <utility>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "hstream/src/libs/recording/PublishedArchives.h"
#include "hstream/src/libs/shifts/ShiftReview.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"

namespace hm::shifts {
namespace {
namespace fs = std::filesystem;

constexpr int64_t kMillisecond = 1'000'000; // in nanoseconds
// The file a sheet is staged as under `work/`: one, since a sheet is written under the game's shift lock.
constexpr char kStagedSheet[] = "stills.png";
// How many versions are tried for a sheet whose names others take meanwhile.
constexpr int kMaximumAttempts = 1000;
// The suffixes of the files that another program's cleaning of a game directory takes for videos.
constexpr const char* kVideoSuffixes[] = {".mp4", ".mkv", ".m4v", ".mov", ".avi"};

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

std::string PlayerName(const PlayerKey& player) {
  return player.side + ":" + player.number;
}

std::string Lowered(std::string text) {
  for (char& letter : text)
    letter = static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
  return text;
}

// ---- Which look a shift has.

// A look the list holds, with whose it is.
struct Held {
  const Look* look = nullptr;
  const Player* of = nullptr;
};

// The looks the list holds of one player: his shifts', then his candidates'.
std::vector<Held> LooksOf(const Player& player) {
  std::vector<Held> looks;
  for (const Shift& shift : player.shifts)
    if (shift.best_look)
      looks.push_back({&*shift.best_look, &player});
  for (const Candidate& candidate : player.candidates)
    if (candidate.best_look)
      looks.push_back({&*candidate.best_look, &player});
  return looks;
}

// The surest of some looks: of two that are as sure, the earlier; of two at one time, the first.
const Held* Surest(const std::vector<Held>& looks) {
  const Held* best = nullptr;
  for (const Held& held : looks)
    if (!best || held.look->confidence > best->look->confidence ||
        (held.look->confidence == best->look->confidence && held.look->time_ms < best->look->time_ms))
      best = &held;
  return best;
}

// Whether a player's statements speak for a moment as time on the ice: of his statements that are applied and
// cover it, the last is an `on`.
bool SaidOn(const Corrections& corrections, const PlayerKey& player, int64_t time_ms) {
  bool on = false;
  for (const Statement& statement : corrections.statements)
    if (!statement.undone && statement.side == player.side && statement.number == player.number &&
        time_ms >= statement.start_ms && time_ms < statement.end_ms)
      on = statement.kind == StatementKind::kOn;
  return on;
}

bool Overlap(int64_t start_ms, int64_t end_ms, int64_t other_start_ms, int64_t other_end_ms) {
  return start_ms < other_end_ms && other_start_ms < end_ms;
}

// ---- Pictures.

std::string NoDecoder(const std::string& which, const std::string& why) {
  return "this build cannot decode " + which + " pictures: " + why +
      ". Stills are cut out of published files: make them on a desktop that holds the game. list, correct and "
      "video work here";
}

class ArchivePictures : public StillPictures {
 public:
  explicit ArchivePictures(std::unique_ptr<media::KeyframeReader> reader) : reader_(std::move(reader)) {}
  absl::StatusOr<media::RgbPicture> Read(int64_t sample) override {
    return reader_->Read(sample);
  }

 private:
  std::unique_ptr<media::KeyframeReader> reader_;
};

// Whether a picture is what its members say: a size, and the bytes of every row.
bool Whole(const media::RgbPicture& picture) {
  return picture.width > 0 && picture.height > 0 && picture.stride >= 3 * picture.width &&
      picture.pixels.size() >= static_cast<size_t>(picture.stride) * static_cast<size_t>(picture.height - 1) +
          3 * static_cast<size_t>(picture.width);
}

// A picture as OpenCV reads it where it lies: three bytes a pixel, in the picture's own order.
cv::Mat View(const media::RgbPicture& picture) {
  return cv::Mat(
      picture.height,
      picture.width,
      CV_8UC3,
      const_cast<uint8_t*>(picture.pixels.data()),
      static_cast<size_t>(picture.stride));
}

cv::Scalar Colour(const std::array<uint8_t, 3>& colour) {
  return cv::Scalar(colour[0], colour[1], colour[2]);
}

media::RgbPicture Packed(const cv::Mat& image) {
  media::RgbPicture picture;
  picture.width = image.cols;
  picture.height = image.rows;
  picture.stride = 3 * image.cols;
  picture.pixels.reserve(static_cast<size_t>(picture.stride) * static_cast<size_t>(image.rows));
  for (int row = 0; row < image.rows; ++row)
    picture.pixels.insert(picture.pixels.end(), image.ptr<uint8_t>(row), image.ptr<uint8_t>(row) + picture.stride);
  return picture;
}

// Where a region of `size` pixels that begins at `left` lies once it is moved inside a picture of `picture`
// pixels; one that is as large as the picture or larger is centred on it.
int Inside(int64_t left, int64_t size, int64_t picture) {
  if (size >= picture)
    return static_cast<int>(-((size - picture) / 2));
  return static_cast<int>(std::clamp<int64_t>(left, 0, picture - size));
}

// One cell's crop out of its look's picture.
StillCrop CropOf(const media::RgbPicture& picture, const StillCell& cell, const StillSettings& settings) {
  const std::array<int64_t, 4>& box = cell.look.archive_box;
  const StillRegion region = StillCropRegion(box, picture.width, picture.height, settings);
  const double scale_x = static_cast<double>(settings.cell_width) / region.width;
  const double scale_y = static_cast<double>(settings.cell_height) / region.height;
  cv::Mat shown(settings.cell_height, settings.cell_width, CV_8UC3, Colour(kStillGround));
  // The part of the region that the picture has, and where it lands in the cell.
  const int left = std::max(region.left, 0), top = std::max(region.top, 0);
  const int right = std::min(region.left + region.width, picture.width);
  const int bottom = std::min(region.top + region.height, picture.height);
  if (right > left && bottom > top) {
    const auto lands = [](int at, int from, double scale, int most) {
      return static_cast<int>(std::clamp<int64_t>(std::llround((at - from) * scale), 0, most));
    };
    const int to_left = lands(left, region.left, scale_x, settings.cell_width);
    const int to_right = lands(right, region.left, scale_x, settings.cell_width);
    const int to_top = lands(top, region.top, scale_y, settings.cell_height);
    const int to_bottom = lands(bottom, region.top, scale_y, settings.cell_height);
    if (to_right > to_left && to_bottom > to_top) {
      cv::Mat target = shown(cv::Rect(to_left, to_top, to_right - to_left, to_bottom - to_top));
      const cv::Mat source = View(picture)(cv::Rect(left, top, right - left, bottom - top));
      // A crop that is made smaller takes each of its pixels from all the pixels it stands for.
      cv::resize(source, target, target.size(), 0, 0, scale_x < 1 || scale_y < 1 ? cv::INTER_AREA : cv::INTER_LINEAR);
    }
  }
  StillCrop crop;
  crop.cell = cell;
  crop.picture = Packed(shown);
  crop.box = {
      static_cast<int>(std::llround(static_cast<double>(box[0] - region.left) * scale_x)),
      static_cast<int>(std::llround(static_cast<double>(box[1] - region.top) * scale_y)),
      static_cast<int>(std::max<int64_t>(1, std::llround(static_cast<double>(box[2]) * scale_x))),
      static_cast<int>(std::max<int64_t>(1, std::llround(static_cast<double>(box[3]) * scale_y)))};
  return crop;
}

// ---- The sheet.

// Fills what a rectangle and an image share.
void Fill(cv::Mat* image, const cv::Rect& place, const cv::Scalar& colour) {
  const cv::Rect shared = place & cv::Rect(0, 0, image->cols, image->rows);
  if (shared.area() > 0)
    (*image)(shared).setTo(colour);
}

// A ring of `thick` pixels whose outer edge is `outer`, as far as the image reaches.
void Ring(cv::Mat* image, const cv::Rect& outer, int thick, const cv::Scalar& colour) {
  Fill(image, cv::Rect(outer.x, outer.y, outer.width, thick), colour);
  Fill(image, cv::Rect(outer.x, outer.y + outer.height - thick, outer.width, thick), colour);
  Fill(image, cv::Rect(outer.x, outer.y, thick, outer.height), colour);
  Fill(image, cv::Rect(outer.x + outer.width - thick, outer.y, thick, outer.height), colour);
}

// A position in an archive as a caption says it: MM:SS, with the hours before it where there are some.
std::string Position(int64_t ms) {
  const int64_t seconds = std::max<int64_t>(0, ms) / 1000;
  char text[32];
  if (seconds >= 3600)
    std::snprintf(
        text,
        sizeof text,
        "%lld:%02lld:%02lld",
        static_cast<long long>(seconds / 3600),
        static_cast<long long>(seconds / 60 % 60),
        static_cast<long long>(seconds % 60));
  else
    std::snprintf(
        text, sizeof text, "%02lld:%02lld", static_cast<long long>(seconds / 60), static_cast<long long>(seconds % 60));
  return text;
}

// A confidence to two decimals, without the zero before its point: .99, 1.00.
std::string Sureness(double confidence) {
  char text[16];
  std::snprintf(text, sizeof text, "%.2f", std::clamp(confidence, 0.0, 1.0));
  return text[0] == '0' ? std::string(text + 1) : std::string(text);
}

// The scale at which a strip of a sheet is written: its letters a little over half the strip high.
double TextScale(const StillSettings& settings) {
  // OpenCV's plain font is 22 pixels from its baseline to the top of a capital letter at a scale of 1.
  return 0.55 * settings.caption_height / 22.0;
}

// The font a sheet is written in, and the space between a strip's left edge and its first letter.
constexpr int kFont = cv::FONT_HERSHEY_SIMPLEX;
constexpr int kTextPad = 3;

// Writes a line into a rectangle of a sheet, from its left edge, centred between its top and its bottom. A
// line that is wider than the rectangle is written smaller, and cut off where it still does not fit: nothing
// is written outside the rectangle.
void Write(cv::Mat* sheet, const cv::Rect& place, const std::string& text, double scale) {
  const cv::Rect inside = place & cv::Rect(0, 0, sheet->cols, sheet->rows);
  if (text.empty() || inside.width <= 2 * kTextPad || inside.height < 4)
    return;
  int baseline = 0;
  cv::Size size = cv::getTextSize(text, kFont, scale, 1, &baseline);
  if (size.width > inside.width - 2 * kTextPad) {
    scale = std::max(0.3, scale * (inside.width - 2 * kTextPad) / size.width);
    size = cv::getTextSize(text, kFont, scale, 1, &baseline);
  }
  cv::Mat strip = (*sheet)(inside);
  cv::putText(
      strip,
      text,
      cv::Point(kTextPad, (inside.height + size.height) / 2),
      kFont,
      scale,
      Colour(kStillText),
      1,
      cv::LINE_AA);
}

// Writes words into the middle of a rectangle, on as many lines as they need.
void WriteWords(cv::Mat* sheet, const cv::Rect& place, const std::string& words, double scale) {
  int baseline = 0;
  std::vector<std::string> lines;
  std::string line;
  for (size_t at = 0; at <= words.size();) {
    const size_t end = std::min(words.find(' ', at), words.size());
    const std::string word = words.substr(at, end - at);
    const std::string longer = line.empty() ? word : line + " " + word;
    if (!line.empty() && cv::getTextSize(longer, kFont, scale, 1, &baseline).width > place.width - 2 * kTextPad) {
      lines.push_back(line);
      line = word;
    } else {
      line = longer;
    }
    at = end + 1;
  }
  if (!line.empty())
    lines.push_back(line);
  const int height = cv::getTextSize("Ag", kFont, scale, 1, &baseline).height + baseline + 2;
  int top = place.y + (place.height - height * static_cast<int>(lines.size())) / 2;
  for (const std::string& written : lines) {
    const int width = cv::getTextSize(written, kFont, scale, 1, &baseline).width;
    const int indent = std::max(0, (place.width - width) / 2 - kTextPad);
    Write(sheet, cv::Rect(place.x + indent, top, place.width - indent, height) & place, written, scale);
    top += height;
  }
}

// ---- A game's layout.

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

absl::Status WriteAll(int fd, std::string_view bytes) {
  while (!bytes.empty()) {
    const ssize_t count = ::write(fd, bytes.data(), bytes.size());
    if (count >= 0)
      bytes.remove_prefix(static_cast<size_t>(count));
    else if (errno != EINTR)
      return Failure("cannot write the staged sheet");
  }
  return absl::OkStatus();
}

} // namespace

const char* StillReasonWords(StillReason reason) {
  switch (reason) {
    case StillReason::kImported:
      return "imported: no look";
    case StillReason::kAdded:
      return "added by hand";
    case StillReason::kNoRead:
      return "no read of the number";
    case StillReason::kNotInPicture:
      return "read outside the picture";
    case StillReason::kTakenOut:
      return "its look was cut away";
    case StillReason::kNone:
      break;
  }
  return "";
}

std::string StillCellName(const StillCell& cell) {
  return (cell.candidate ? "c" : "") + std::to_string(cell.number);
}

std::string StillCaption(const StillCell& cell, int64_t archive_start_ms) {
  std::string text = StillCellName(cell);
  if (!cell.candidate && cell.state != ShiftState::kDetected && cell.state != ShiftState::kImported)
    text += std::string(" ") + ShiftStateName(cell.state);
  if (cell.kind == StillKind::kNone)
    return text;
  text += "  " + Position(cell.look.time_ms - archive_start_ms);
  if (cell.kind == StillKind::kRead)
    text += "  " + cell.look.text + " " + Sureness(cell.look.confidence);
  else
    text += "  place, read " + PlayerName(cell.read_as);
  return text;
}

absl::StatusOr<std::vector<StillCell>> PlanStills(
    const ShiftList& list,
    const Corrections& corrections,
    const EffectiveList& effective,
    const PlayerKey& key) {
  const EffectivePlayer* player = FindPlayer(effective, key);
  if (!player)
    return absl::NotFoundError("the list holds no player " + PlayerName(key));
  const Player* listed = ListedPlayer(list, *player);
  // A look is a sample and a box of the archive a detection scanned: an import's list has none.
  const bool detected = list.source.kind == "detected";
  const std::vector<Held> own = listed && detected ? LooksOf(*listed) : std::vector<Held>();
  // The looks of everybody else, for a shift that a person gave this player.
  std::vector<Held> others;
  if (detected)
    for (const Player& other : list.players)
      if (&other != listed) {
        const std::vector<Held> looks = LooksOf(other);
        others.insert(others.end(), looks.begin(), looks.end());
      }

  std::vector<StillCell> cells;
  for (const EffectiveShift& shift : player->shifts) {
    StillCell cell;
    cell.number = shift.number;
    cell.start_ms = shift.start_ms;
    cell.end_ms = shift.end_ms;
    cell.state = shift.state;
    const auto inside = [&](const Held& held) {
      return held.look->time_ms >= shift.start_ms && held.look->time_ms < shift.end_ms;
    };
    std::vector<Held> reads;
    std::copy_if(own.begin(), own.end(), std::back_inserter(reads), inside);
    if (const Held* read = Surest(reads)) {
      cell.kind = StillKind::kRead;
      cell.look = *read->look;
      cells.push_back(cell);
      continue;
    }
    // A place: somebody else's look at a time a person's word gives to this player and takes from the other.
    if (shift.state != ShiftState::kDropped) {
      std::vector<Held> places;
      for (const Held& held : others) {
        if (!inside(held) || !SaidOn(corrections, key, held.look->time_ms))
          continue;
        const EffectivePlayer* other = FindPlayer(effective, {held.of->side, held.of->number});
        if (other && CoveredOf(other->off_time, held.look->time_ms, held.look->time_ms + 1) > 0)
          places.push_back(held);
      }
      if (const Held* place = Surest(places)) {
        cell.kind = StillKind::kPlace;
        cell.look = *place->look;
        cell.read_as = {place->of->side, place->of->number};
        cells.push_back(cell);
        continue;
      }
    }
    // No look: why. The list's shifts of his that this one overlaps say it: none, for a shift a person
    // added; a look, which then lies in time a statement took out of the shift; no read at all; or reads of
    // which the list kept no look.
    bool any = false, unread = true, looked = false;
    if (listed)
      for (const Shift& found : listed->shifts)
        if (Overlap(shift.start_ms, shift.end_ms, found.start_ms, found.end_ms)) {
          any = true;
          unread = unread && (found.inferred || found.reads.value_or(1) == 0);
          looked = looked || found.best_look.has_value();
        }
    cell.reason = !any ? StillReason::kAdded
        : !detected    ? StillReason::kImported
        : looked       ? StillReason::kTakenOut
        : unread       ? StillReason::kNoRead
                       : StillReason::kNotInPicture;
    cells.push_back(cell);
  }
  if (listed)
    for (const NumberedCandidate& open : OpenCandidates(*listed, *player)) {
      StillCell cell;
      cell.candidate = true;
      cell.number = open.number;
      cell.start_ms = open.candidate->start_ms;
      cell.end_ms = open.candidate->end_ms;
      if (detected && open.candidate->best_look) {
        cell.kind = StillKind::kRead;
        cell.look = *open.candidate->best_look;
      } else {
        cell.reason = !detected                      ? StillReason::kImported
            : open.candidate->reads.value_or(1) == 0 ? StillReason::kNoRead
                                                     : StillReason::kNotInPicture;
      }
      cells.push_back(cell);
    }
  return cells;
}

absl::Status CheckStillArchive(const ShiftList& list, const std::string& archive_name, const media::Mp4Index& index) {
  if (list.source.kind != "detected" || !list.source.archive || list.source.archive->name.empty())
    return absl::FailedPreconditionError(
        "the list names no archive that was scanned: only a detection's list holds looks, and each is a sample "
        "and a box of the archive it was scanned from");
  const ArchiveRecord& own = *list.source.archive;
  if (archive_name != own.name)
    return absl::FailedPreconditionError(
        archive_name + " is not the archive the list's looks are of, which is " + own.name +
        ": a look names a sample of the archive that was scanned and its box is in that archive's pixels, so "
        "no other archive of the run can show it");
  const auto another = [&](const std::string& has, const std::string& had) {
    return absl::FailedPreconditionError(
        archive_name + " has " + has + " and had " + had + " when the list was made: it is another file");
  };
  if (own.size && *own.size != static_cast<int64_t>(index.file_size))
    return another(std::to_string(index.file_size) + " bytes", std::to_string(*own.size));
  if (own.frames && *own.frames != static_cast<int64_t>(index.video.samples()))
    return another(std::to_string(index.video.samples()) + " pictures", std::to_string(*own.frames));
  if (own.width && own.height && (*own.width != index.width || *own.height != index.height))
    return another(
        "pictures of " + std::to_string(index.width) + "x" + std::to_string(index.height),
        std::to_string(*own.width) + "x" + std::to_string(*own.height));
  return absl::OkStatus();
}

absl::Status CheckStillDecoder() {
  std::string h264, hevc;
  if (media::KeyframeReader::DecodesInSoftware(media::Mp4Index::Codec::kH264, &h264) ||
      media::KeyframeReader::DecodesInSoftware(media::Mp4Index::Codec::kHevc, &hevc))
    return absl::OkStatus();
  const std::string others = h264 + (h264.empty() || hevc.empty() ? "" : ", ") + hevc;
  return absl::UnimplementedError(NoDecoder(
      "an archive's",
      "libavcodec here has no software decoder for H.264 or for HEVC (" +
          (others.empty() ? std::string("it has no decoder for either at all")
                          : "it has " + others + ", which decode on hardware") +
          ")"));
}

absl::StatusOr<std::unique_ptr<StillPictures>> OpenStillPictures(
    const std::filesystem::path& archive,
    const media::Mp4Index& index) {
  auto reader = media::KeyframeReader::Open(archive, index);
  if (absl::IsUnimplemented(reader.status()))
    return absl::UnimplementedError(NoDecoder("the archive's", std::string(reader.status().message())));
  if (!reader.ok())
    return reader.status();
  return std::unique_ptr<StillPictures>(new ArchivePictures(std::move(*reader)));
}

StillRegion StillCropRegion(
    const std::array<int64_t, 4>& box,
    int picture_width,
    int picture_height,
    const StillSettings& settings) {
  const double box_width = static_cast<double>(std::max<int64_t>(1, box[2]));
  const double box_height = static_cast<double>(std::max<int64_t>(1, box[3]));
  const double margin = settings.margin * std::max(box_width, box_height);
  double width = box_width + 2 * margin, height = box_height + 2 * margin;
  // A cell's shape, by the side that lacks: nothing is stretched, and nothing of the box is lost.
  const double shape = static_cast<double>(settings.cell_width) / settings.cell_height;
  if (width < height * shape)
    width = height * shape;
  else
    height = width / shape;
  StillRegion region;
  region.width = static_cast<int>(std::max<int64_t>(1, std::llround(width)));
  region.height = static_cast<int>(std::max<int64_t>(1, std::llround(height)));
  const double centre_x = static_cast<double>(box[0]) + box_width / 2;
  const double centre_y = static_cast<double>(box[1]) + box_height / 2;
  region.left = Inside(std::llround(centre_x - width / 2), region.width, picture_width);
  region.top = Inside(std::llround(centre_y - height / 2), region.height, picture_height);
  return region;
}

absl::StatusOr<std::vector<StillCrop>> ReadStillCrops(
    const std::vector<StillCell>& cells,
    StillPictures& pictures,
    const StillSettings& settings,
    const std::function<bool()>& cancelled,
    const StillTold& told) {
  std::vector<StillCrop> crops(cells.size());
  // The cells that have a look, by their samples: a picture two of them share is read once.
  std::vector<size_t> order;
  for (size_t i = 0; i < cells.size(); ++i) {
    crops[i].cell = cells[i];
    if (cells[i].kind != StillKind::kNone)
      order.push_back(i);
  }
  std::stable_sort(order.begin(), order.end(), [&](size_t left, size_t right) {
    return cells[left].look.sample_id < cells[right].look.sample_id;
  });
  size_t total = 0;
  for (size_t i = 0; i < order.size(); ++i)
    total += i == 0 || cells[order[i]].look.sample_id != cells[order[i - 1]].look.sample_id;
  size_t done = 0;
  if (told)
    told(done, total);
  media::RgbPicture picture;
  int64_t held = -1;
  try {
    for (const size_t i : order) {
      const StillCell& cell = cells[i];
      // Picture n of the archive shows the run's sample n + 1.
      const int64_t sample = cell.look.sample_id - 1;
      if (sample != held || held < 0) {
        if (cancelled && cancelled())
          return absl::CancelledError("stopped before every picture was read");
        // One picture at a time: the one before goes before the next is read.
        picture = media::RgbPicture();
        held = -1;
        auto read = pictures.Read(sample);
        const std::string whose =
            std::string("the look of ") + (cell.candidate ? "candidate " : "shift ") + StillCellName(cell);
        if (!read.ok())
          return absl::Status(read.status().code(), whose + ": " + std::string(read.status().message()));
        if (!Whole(*read))
          return absl::InternalError(whose + ": the picture that was read is no picture");
        picture = std::move(*read);
        held = sample;
        ++done;
        if (told)
          told(done, total);
      }
      crops[i] = CropOf(picture, cell, settings);
    }
  } catch (const cv::Exception& error) {
    return absl::InternalError(std::string("a crop could not be made: ") + error.what());
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("a crop does not fit in memory");
  }
  return crops;
}

std::vector<KeyPicture> KeyPicturesAround(
    const media::Mp4Index& index,
    int64_t archive_start_ms,
    const StillCell& cell,
    const StillSettings& settings) {
  const media::Mp4SampleTable& video = index.video;
  const int64_t from_ms = cell.start_ms - settings.around_ms, to_ms = cell.end_ms + settings.around_ms;
  const int64_t looked = cell.kind == StillKind::kNone ? -1 : cell.look.sample_id - 1;
  std::vector<KeyPicture> around;
  const auto take = [&](size_t sample) {
    const int64_t time_ms = archive_start_ms + video.presentation_ns(sample) / kMillisecond;
    if (time_ms >= from_ms && time_ms < to_ms)
      around.push_back({static_cast<int64_t>(sample), time_ms, static_cast<int64_t>(sample) == looked});
  };
  if (video.every_sample_syncs) {
    for (size_t sample = 0; sample < video.samples(); ++sample)
      take(sample);
  } else {
    for (const uint32_t sample : video.sync)
      if (sample < video.samples())
        take(sample);
  }
  return around;
}

absl::StatusOr<KeyPictureShown> ReadKeyPicture(
    const KeyPicture& picture,
    const StillCell& cell,
    StillPictures& pictures,
    int longest_side) try {
  if (longest_side < 0)
    return absl::InvalidArgumentError("the longest side of a key picture is a number of pixels, or 0 for all of it");
  auto read = pictures.Read(picture.sample);
  if (!read.ok())
    return read.status();
  if (!Whole(*read))
    return absl::InternalError("the picture that was read is no picture");
  KeyPictureShown shown;
  double scale = 1;
  const int longest = std::max(read->width, read->height);
  if (longest_side > 0 && longest > longest_side) {
    scale = static_cast<double>(longest_side) / longest;
    cv::Mat smaller;
    cv::resize(
        View(*read),
        smaller,
        cv::Size(
            std::max(1, static_cast<int>(std::lround(read->width * scale))),
            std::max(1, static_cast<int>(std::lround(read->height * scale)))),
        0,
        0,
        cv::INTER_AREA);
    shown.picture = Packed(smaller);
  } else if (read->stride == 3 * read->width) {
    shown.picture = std::move(*read);
  } else {
    shown.picture = Packed(View(*read));
  }
  if (picture.look && cell.kind != StillKind::kNone) {
    const std::array<int64_t, 4>& box = cell.look.archive_box;
    shown.box = std::array<int, 4>{
        static_cast<int>(std::llround(static_cast<double>(box[0]) * scale)),
        static_cast<int>(std::llround(static_cast<double>(box[1]) * scale)),
        static_cast<int>(std::max<int64_t>(1, std::llround(static_cast<double>(box[2]) * scale))),
        static_cast<int>(std::max<int64_t>(1, std::llround(static_cast<double>(box[3]) * scale)))};
  }
  return shown;
} catch (const cv::Exception& error) {
  return absl::InternalError(std::string("a key picture could not be scaled: ") + error.what());
} catch (const std::bad_alloc&) {
  return absl::ResourceExhaustedError("a key picture does not fit in memory");
}

absl::StatusOr<StillSheetShape> StillSheetShapeOf(size_t cells, const StillSettings& settings) {
  if (cells == 0)
    return absl::InvalidArgumentError("a sheet of stills has a cell at least");
  StillSheetShape shape;
  const size_t columns = std::min<size_t>(cells, static_cast<size_t>(std::max(1, settings.columns)));
  const size_t rows = (cells + columns - 1) / columns;
  const int64_t width = settings.gap + static_cast<int64_t>(columns) * (settings.cell_width + settings.gap);
  const int64_t height = settings.gap + settings.caption_height + settings.gap +
      static_cast<int64_t>(rows) * (settings.cell_height + settings.caption_height + settings.gap);
  if (width * height > kMaximumSheetPixels)
    return absl::InvalidArgumentError(
        "a sheet of " + std::to_string(cells) + " cells of " + std::to_string(settings.cell_width) + "x" +
        std::to_string(settings.cell_height) + " pixels would be " + std::to_string(width) + "x" +
        std::to_string(height) + " pixels, and a sheet has " + std::to_string(kMaximumSheetPixels) +
        " at most: smaller cells make one (shifts.stills.cell_width, shifts.stills.cell_height)");
  shape.columns = static_cast<int>(columns);
  shape.rows = static_cast<int>(rows);
  shape.width = static_cast<int>(width);
  shape.height = static_cast<int>(height);
  return shape;
}

StillRegion StillCellPlace(size_t index, const StillSheetShape& shape, const StillSettings& settings) {
  const int column = static_cast<int>(index % static_cast<size_t>(std::max(1, shape.columns)));
  const int row = static_cast<int>(index / static_cast<size_t>(std::max(1, shape.columns)));
  StillRegion place;
  place.left = settings.gap + column * (settings.cell_width + settings.gap);
  place.top = settings.gap + settings.caption_height + settings.gap +
      row * (settings.cell_height + settings.caption_height + settings.gap);
  place.width = settings.cell_width;
  place.height = settings.cell_height;
  return place;
}

absl::StatusOr<media::RgbPicture> DrawStillSheet(
    const std::vector<StillCrop>& crops,
    const StillSheet& sheet,
    const StillSettings& settings) try {
  const auto shape = StillSheetShapeOf(crops.size(), settings);
  if (!shape.ok())
    return shape.status();
  cv::Mat drawn(shape->height, shape->width, CV_8UC3, Colour(kStillGround));
  const double scale = TextScale(settings);
  Write(
      &drawn,
      cv::Rect(settings.gap, settings.gap, shape->width - 2 * settings.gap, settings.caption_height),
      sheet.title,
      scale);
  for (size_t i = 0; i < crops.size(); ++i) {
    const StillCrop& crop = crops[i];
    const StillRegion place = StillCellPlace(i, *shape, settings);
    const cv::Rect where(place.left, place.top, place.width, place.height);
    cv::Mat cell = drawn(where);
    const std::array<uint8_t, 3>* frame =
        crop.cell.state == ShiftState::kDropped && !crop.cell.candidate ? &kStillDropped : nullptr;
    if (crop.cell.kind == StillKind::kNone) {
      cell.setTo(Colour(kStillEmptyCell));
      WriteWords(&drawn, where, StillReasonWords(crop.cell.reason), scale);
    } else {
      if (crop.picture.width != settings.cell_width || crop.picture.height != settings.cell_height ||
          !Whole(crop.picture))
        return absl::InvalidArgumentError(
            "the crop of " + StillCellName(crop.cell) + " is not a cell's picture: it is " +
            std::to_string(crop.picture.width) + "x" + std::to_string(crop.picture.height) + " and a cell is " +
            std::to_string(settings.cell_width) + "x" + std::to_string(settings.cell_height));
      View(crop.picture).copyTo(cell);
      // The look's box, outlined two pixels wide just outside what it bounds, as far as the cell reaches.
      const bool place_only = crop.cell.kind == StillKind::kPlace;
      Ring(
          &cell,
          cv::Rect(
              crop.box[0] - kStillOutline,
              crop.box[1] - kStillOutline,
              crop.box[2] + 2 * kStillOutline,
              crop.box[3] + 2 * kStillOutline),
          kStillOutline,
          Colour(place_only ? kStillPlaceBox : kStillReadBox));
      if (place_only && !frame)
        frame = &kStillPlaceBox;
    }
    if (frame)
      Ring(&cell, cv::Rect(0, 0, place.width, place.height), kStillFrame, Colour(*frame));
    Write(
        &drawn,
        cv::Rect(place.left, place.top + place.height, place.width, settings.caption_height),
        StillCaption(crop.cell, sheet.archive_start_ms),
        scale);
  }
  return Packed(drawn);
} catch (const cv::Exception& error) {
  return absl::InternalError(std::string("the sheet could not be drawn: ") + error.what());
} catch (const std::bad_alloc&) {
  return absl::ResourceExhaustedError("the sheet does not fit in memory");
}

absl::StatusOr<std::string> EncodeStillPng(const media::RgbPicture& picture) try {
  if (!Whole(picture))
    return absl::InvalidArgumentError("a picture without a size or without its rows has no PNG");
  cv::Mat ordered;
  cv::cvtColor(View(picture), ordered, cv::COLOR_RGB2BGR);
  std::vector<uint8_t> bytes;
  if (!cv::imencode(".png", ordered, bytes) || bytes.empty())
    return absl::InternalError("the picture could not be written as a PNG");
  return std::string(bytes.begin(), bytes.end());
} catch (const cv::Exception& error) {
  return absl::InternalError(std::string("the picture could not be written as a PNG: ") + error.what());
} catch (const std::bad_alloc&) {
  return absl::ResourceExhaustedError("the PNG does not fit in memory");
}

absl::StatusOr<GameStills> OpenGameStills(const GameStillsRequest& request) {
  GameStills stills;
  stills.game = request.game;
  const auto chosen = ChooseList(request.game, request.list, request.run);
  if (!chosen.ok())
    return chosen.status();
  stills.list_name = chosen->name;
  auto list = ReadShiftList(ListPath(request.game, chosen->name));
  if (!list.ok())
    return list.status();
  stills.list = std::move(*list);
  auto corrections = LoadCorrections(CorrectionsPath(request.game));
  if (!corrections.ok())
    return corrections.status();
  if (!corrections->sha256.empty()) {
    bool compared = false;
    if (const absl::Status clock = CheckSameClock(corrections->corrections.clock, stills.list.clock, &compared);
        !clock.ok())
      return clock;
    if (!compared)
      stills.notes.push_back(
          "the game's corrections and the list " + chosen->name +
          " state nothing of their clocks that can be compared: that they are on one clock is taken on trust");
  }
  stills.corrections = std::move(corrections->corrections);
  stills.effective = EffectiveShifts(stills.list, stills.corrections, request.correct);
  if (stills.list.source.archive && !stills.list.source.archive->name.empty()) {
    stills.archive_name = stills.list.source.archive->name;
    stills.archive_path = request.game / stills.archive_name;
    if (const auto parsed = AsArchive(request.game_id, stills.archive_name)) {
      stills.route = parsed->route;
      stills.generation = parsed->generation;
    } else {
      stills.route = "archive";
    }
  }
  if (stills.list.clock.origin_ns)
    stills.archive_start_ms = *stills.list.clock.origin_ns / kMillisecond;
  return stills;
}

absl::StatusOr<media::Mp4Index> ReadGameStillArchive(const GameStills& stills) {
  if (stills.list.source.kind != "detected" || stills.archive_name.empty())
    return absl::NotFoundError(
        "the list " + stills.list_name +
        " names no archive that was scanned: only a detection's list holds looks, and a still is cut out of the "
        "archive its list was scanned from");
  if (const absl::Status bound = CheckArchiveBinding(stills.list, stills.game); !bound.ok())
    return bound;
  auto index = media::ReadMp4Index(stills.archive_path);
  if (!index.ok())
    return index.status();
  if (const absl::Status own = CheckStillArchive(stills.list, stills.archive_name, *index); !own.ok())
    return own;
  return index;
}

std::string StillsPrefix(const std::filesystem::path& game, const GameStills& stills, const PlayerKey& player) {
  // The game directory's own name as it was given, cleaned, as a video has it. A path that ends in a slash or
  // a point has no last part, and is asked where it leads.
  std::string directory = game.lexically_normal().filename().string();
  if (directory.empty() || directory == "." || directory == "..") {
    std::error_code error;
    directory = fs::weakly_canonical(game, error).filename().string();
  }
  VideoName name;
  name.game = FileComponent(directory);
  if (name.game.empty())
    return "";
  name.side = player.side;
  name.number = player.number;
  name.route = stills.route.empty() ? "archive" : stills.route;
  name.generation = stills.generation;
  name.form = "stills";
  return VideoPrefix(name);
}

std::string StillsFileName(const std::string& prefix, int64_t version) {
  return prefix + "-v" + std::to_string(version) + ".png";
}

absl::StatusOr<std::filesystem::path> PublishGameStills(
    const std::filesystem::path& game,
    const std::string& prefix,
    std::string_view png,
    const StillsPublication& how) {
  const fs::path sheets = game / kVideoDirectory;
  const auto stopped = [&] { return how.waiting.cancelled && how.waiting.cancelled(); };
  if (const absl::Status free = CheckGameIsFree(game, how.patience, how.waiting.cancelled); !free.ok())
    return free;
  const auto lock = ShiftLock::Take(game, how.waiting);
  if (!lock.ok())
    return lock.status();
  // The wait for the lock can be as long as a player's export: who owns the game is asked again.
  if (const absl::Status free = CheckGameIsFree(game, how.patience, how.waiting.cancelled); !free.ok())
    return free;
  // What a dead command left under work/ goes: this one holds the lock, so it belongs to no live one.
  const auto opened = (*lock)->OpenWork();
  if (!opened.ok())
    return opened.status();
  const Closing work{*opened};

  // GAME/shifts, a directory of the game itself: the staged sheet is linked into it, which a link to another
  // disk could not take.
  const Closing root{::open(game.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
  if (root.fd < 0)
    return Failure("cannot open " + game.string());
  if (::mkdirat(root.fd, kVideoDirectory, 0777) != 0 && errno != EEXIST)
    return Failure("cannot make " + sheets.string());
  const Closing directory{::openat(root.fd, kVideoDirectory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
  if (directory.fd < 0)
    return absl::FailedPreconditionError(
        sheets.string() +
        " is a symbolic link or no directory: a sheet of stills is written into a directory of the game itself");
  struct stat staged_on {
  }, published_on{};
  if (::fstat(work.fd, &staged_on) != 0 || ::fstat(directory.fd, &published_on) != 0)
    return Failure("cannot look at " + sheets.string());
  if (staged_on.st_dev != published_on.st_dev)
    return absl::FailedPreconditionError(
        sheets.string() +
        " is on another filesystem than the game's private state: a sheet of stills is staged there and linked "
        "into place");

  absl::Status status;
  {
    // The sheet gets the mode any new file of this user gets, as a player's video has.
    Closing staged{::openat(work.fd, kStagedSheet, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666)};
    if (staged.fd < 0) {
      status = Failure("cannot create the staged sheet");
    } else {
      status = WriteAll(staged.fd, png);
      if (status.ok() && ::fsync(staged.fd) != 0)
        status = Failure("cannot synchronize the staged sheet");
      const int closed = ::close(staged.fd);
      staged.fd = -1;
      if (closed != 0 && status.ok())
        status = Failure("cannot close the staged sheet");
    }
  }
  if (status.ok() && stopped())
    status = absl::CancelledError("stopped before the sheet was written");
  if (!status.ok()) {
    ::unlinkat(work.fd, kStagedSheet, 0);
    return status;
  }

  // Published under the first version no entry of the directory has, without replacing a file: a name that
  // appears meanwhile is passed over.
  std::string name;
  int64_t version = HighestVersion(Entries(sheets), prefix);
  for (int attempt = 0; name.empty(); ++attempt) {
    const std::string candidate = StillsFileName(prefix, ++version);
    if (how.before_publish)
      how.before_publish(candidate);
    if (::linkat(work.fd, kStagedSheet, directory.fd, candidate.c_str(), 0) == 0) {
      name = candidate;
    } else if (errno != EEXIST || attempt >= kMaximumAttempts) {
      status = Failure("cannot write the sheet as " + (sheets / candidate).string());
      ::unlinkat(work.fd, kStagedSheet, 0);
      return status;
    }
  }
  ::unlinkat(work.fd, kStagedSheet, 0);
  const fs::path published = sheets / name;
  // The sheet has its name. The flush of its directory is what makes the name last through a power cut, and
  // it can still fail: a sheet that has its name is not taken back.
  if (::fsync(directory.fd) != 0) {
    status = Failure("cannot synchronize " + sheets.string());
    return absl::Status(
        status.code(),
        "the sheet is written as " + published.string() +
            ", but a step after that failed: " + std::string(status.message()) + ". The file is left as it is");
  }
  return published;
}

absl::Status CheckStillsOutput(const std::filesystem::path& game, const std::filesystem::path& file) {
  const std::string name = file.filename().string();
  if (name.empty() || Lowered(file.extension().string()) != ".png")
    return absl::InvalidArgumentError(file.string() + " does not end in .png: a sheet of stills is a PNG picture");
  std::error_code error;
  const fs::path named = file.has_parent_path() ? file.parent_path() : fs::path(".");
  if (!fs::is_directory(named, error))
    return absl::NotFoundError(file.string() + " cannot be written: " + named.string() + " is not a directory");
  // Under the game's private state every file is one the game keeps, and a picture of players is none.
  const fs::path directory = fs::weakly_canonical(named, error);
  const fs::path state = fs::weakly_canonical(game, error) / "_hockeymon";
  const fs::path relative = directory.lexically_relative(state);
  if (!relative.empty() && *relative.begin() != "..")
    return absl::InvalidArgumentError(
        file.string() +
        " lies in the game's private state, which holds what the game keeps: a sheet of stills "
        "goes under " +
        (game / kVideoDirectory).string() +
        ", which is where it is written without --out, or "
        "outside the game");
  // A picture that is named as a video beside it is removed with that video's frames by another program's
  // cleaning of a game directory.
  const std::string stem = file.stem().string();
  for (const std::string& entry : Entries(named)) {
    const fs::path beside = entry;
    if (beside.stem().string() != stem)
      continue;
    const std::string suffix = Lowered(beside.extension().string());
    if (std::find_if(std::begin(kVideoSuffixes), std::end(kVideoSuffixes), [&](const char* video) {
          return suffix == video;
        }) != std::end(kVideoSuffixes))
      return absl::InvalidArgumentError(
          file.string() + " has the name of the video " + entry +
          " beside it but for its ending, and a picture that is named as a video is removed when another "
          "program cleans the game directory of extracted frames: give the sheet another name");
  }
  return absl::OkStatus();
}

} // namespace hm::shifts
