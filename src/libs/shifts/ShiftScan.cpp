#include "hstream/src/libs/shifts/ShiftScan.h"

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

#include "absl/strings/cord.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/recording/PublishedArchives.h"
#include "hstream/src/libs/recording/PublishedRecordings.h"
#include "hstream/src/libs/shifts/ShiftColour.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "yaml-cpp/yaml.h"

namespace hm::shifts {
namespace {
namespace fs = std::filesystem;

// An archive lacks at most this many of the run's last pictures: 0 to 5 were seen, and the way they are lost
// can lose more.
constexpr int64_t kMostMissingPictures = 8;
// A picture's time and its sample's lie this close: an archive's times are whole milliseconds.
constexpr int64_t kClockToleranceNs = 1'500'000;
// Work is committed every so many instants: what a scan that is killed loses at most. A scan that is stopped
// commits what it has.
constexpr int64_t kCommitEvery = 512;
// How far the decoders run ahead of the reader, and how many instants' bands go to the recogniser at once:
// enough bands to fill its batches, few enough that a stop is answered within a second or two.
constexpr int64_t kDecodeAhead = 24;
constexpr size_t kGroupInstants = 16, kGroupBands = 64;
constexpr auto kToldEvery = std::chrono::seconds(1);
constexpr auto kWaitForPicture = std::chrono::milliseconds(100);
constexpr float kNoColour = std::numeric_limits<float>::quiet_NaN();
// A receipt is a few kilobytes.
constexpr size_t kMaximumReceiptBytes = size_t{4} << 20;

// Says how far a stage is: at its first step, then at most once a second, and once when it is through.
class Teller {
 public:
  Teller(const ScanTold& told, const char* stage, int64_t total)
      : told_(told), stage_(stage), total_(total), last_(std::chrono::steady_clock::now() - kToldEvery) {}
  void operator()(int64_t done) {
    if (!told_ || through_)
      return;
    const auto now = std::chrono::steady_clock::now();
    if (done != total_ && now - last_ < kToldEvery)
      return;
    through_ = done == total_;
    last_ = now;
    told_({stage_, done, total_});
  }

 private:
  const ScanTold& told_;
  const char* stage_;
  int64_t total_;
  bool through_ = false;
  std::chrono::steady_clock::time_point last_;
};

std::string Join(const std::vector<std::string>& parts, const char* between) {
  std::string joined;
  for (const std::string& part : parts)
    joined += (joined.empty() ? "" : between) + part;
  return joined;
}

double Seconds(int64_t ns) {
  return static_cast<double>(ns) / 1e9;
}

std::string Rate(double value) {
  char text[32];
  std::snprintf(text, sizeof text, "%.2f", value);
  return text;
}

// A value the evidence keeps as a double. One that is no number stays none: the evidence's NaN.
double Kept(float value) {
  return static_cast<double>(value);
}

struct Stopwatch {
  std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
  double seconds() const {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
  }
};

// The sources over media::KeyframeReader.
class ArchiveSource : public PictureSource {
 public:
  explicit ArchiveSource(std::unique_ptr<media::KeyframeReader> reader) : reader_(std::move(reader)) {}
  absl::StatusOr<media::RgbPicture> Read(int64_t frame) override {
    return reader_->Read(frame);
  }

 private:
  std::unique_ptr<media::KeyframeReader> reader_;
};

// What a decoding thread made of one instant: each look's colour, and the bands that are to be read.
struct Decoded {
  absl::Status status;
  std::vector<std::array<float, kColourValues>> colours;
  struct Band {
    size_t look = 0, band = 0;
    PixelRect rectangle;
    RgbCrop crop;
  };
  std::vector<Band> bands;
  bool pictured = false;
  double seconds = 0;
};

Decoded Decode(const ScanPlan& plan, int64_t k, PictureSource& source) {
  const PlannedInstant& instant = plan.instants[static_cast<size_t>(k)];
  Decoded decoded;
  std::array<float, kColourValues> none;
  none.fill(kNoColour);
  decoded.colours.assign(instant.looks, none);
  // A picture is decoded only where a look has a place in it. The looks of an instant without a Program
  // camera have none.
  bool needed = false;
  for (size_t i = 0; i < instant.looks && !needed; ++i)
    needed = plan.looks[instant.first_look + i].inside_box > 0;
  if (!needed)
    return decoded;
  const Stopwatch watch;
  auto picture = source.Read(instant.frame);
  if (!picture.ok()) {
    decoded.status = absl::Status(
        picture.status().code(),
        "picture " + std::to_string(instant.frame) + " of the archive: " + std::string(picture.status().message()));
    return decoded;
  }
  if (picture->width != plan.picture_width || picture->height != plan.picture_height) {
    decoded.status = absl::DataLossError(
        "picture " + std::to_string(instant.frame) + " of the archive is " + std::to_string(picture->width) + " by " +
        std::to_string(picture->height) + ", not the size its index states");
    return decoded;
  }
  decoded.pictured = true;
  const RgbView view{picture->pixels.data(), picture->width, picture->height, picture->stride};
  for (size_t i = 0; i < instant.looks; ++i) {
    const PlannedLook& look = plan.looks[instant.first_look + i];
    if (!(look.inside_box > 0))
      continue;
    decoded.colours[i] = ColourDescriptor(view, look.box);
    if (!look.read)
      continue;
    for (size_t band = 0; band < plan.bands.size(); ++band) {
      // A band is read where it has a pixel in the picture: its rectangle, cut to the picture.
      const auto rectangle = BandRectangle(look.box, plan.bands[band].fractions);
      auto crop = rectangle ? CutRectangle(view, *rectangle) : std::nullopt;
      if (crop)
        decoded.bands.push_back({i, band, *rectangle, std::move(*crop)});
    }
  }
  decoded.seconds = watch.seconds();
  return decoded;
}

// The threads that decode ahead of the reader. They take the instants in order, each the next one, and stop
// while they are `kDecodeAhead` ahead of what the reader has taken.
class Decoders {
 public:
  Decoders(const ScanPlan& plan, int64_t first, std::vector<std::unique_ptr<PictureSource>> sources)
      : plan_(plan),
        next_(first),
        taken_(first),
        total_(static_cast<int64_t>(plan.instants.size())),
        sources_(std::move(sources)) {
    for (auto& source : sources_)
      threads_.emplace_back([this, &source] { Work(*source); });
  }
  // The threads end with the picture each is at.
  ~Decoders() {
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      stopped_ = true;
    }
    changed_.notify_all();
    for (std::thread& thread : threads_)
      thread.join();
  }
  // Instant `k`, which is the next the reader takes, where it is decoded within the wait.
  std::optional<Decoded> Take(int64_t k) {
    std::unique_lock<std::mutex> lock(mutex_);
    changed_.wait_for(lock, kWaitForPicture, [&] { return ready_.count(k) != 0; });
    const auto found = ready_.find(k);
    if (found == ready_.end())
      return std::nullopt;
    Decoded decoded = std::move(found->second);
    ready_.erase(found);
    taken_ = k + 1;
    lock.unlock();
    changed_.notify_all();
    return decoded;
  }

 private:
  void Work(PictureSource& source) {
    while (true) {
      int64_t k = 0;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        changed_.wait(lock, [&] { return stopped_ || next_ >= total_ || next_ - taken_ < kDecodeAhead; });
        if (stopped_ || next_ >= total_)
          return;
        k = next_++;
      }
      Decoded decoded;
      try {
        decoded = Decode(plan_, k, source);
      } catch (const std::exception& failure) {
        decoded.status = absl::InternalError(
            "instant " + std::to_string(k) + " could not be prepared: " + std::string(failure.what()));
      }
      {
        const std::lock_guard<std::mutex> lock(mutex_);
        ready_.emplace(k, std::move(decoded));
      }
      changed_.notify_all();
    }
  }

  const ScanPlan& plan_;
  std::mutex mutex_;
  std::condition_variable changed_;
  std::map<int64_t, Decoded> ready_;
  int64_t next_, taken_, total_;
  bool stopped_ = false;
  std::vector<std::unique_ptr<PictureSource>> sources_;
  std::vector<std::thread> threads_;
};

// One instant as the evidence takes it, with what was read in its bands.
absl::Status Append(
    const ScanPlan& plan,
    int64_t k,
    const Decoded& decoded,
    const NumberRead* reads,
    EvidenceWriter& writer,
    ScanCounts* counts) {
  const PlannedInstant& planned = plan.instants[static_cast<size_t>(k)];
  EvidenceInstant instant;
  instant.k = k;
  instant.frame = planned.frame;
  instant.sample_id = planned.sample_id;
  instant.pts_ns = planned.pts_ns;
  instant.archive_pts_ns = planned.archive_pts_ns;
  if (planned.has_camera) {
    instant.camera_left = planned.camera.left;
    instant.camera_top = planned.camera.top;
    instant.camera_width = planned.camera.width;
    instant.camera_height = planned.camera.height;
  }
  instant.angle_deg = planned.angle_deg;
  instant.looks = static_cast<int64_t>(planned.looks);
  std::vector<EvidenceLook> looks(planned.looks);
  std::vector<EvidenceRead> rows;
  // Where each band of a look that is read stands among the rows, to fill in what was read.
  std::vector<size_t> first_row(planned.looks, 0);
  for (size_t i = 0; i < planned.looks; ++i) {
    const PlannedLook& from = plan.looks[planned.first_look + i];
    EvidenceLook& look = looks[i];
    look.k = k;
    look.ordinal = static_cast<int64_t>(i);
    look.track_id = from.look.track_id;
    look.class_id = from.look.class_id;
    look.left = from.look.box.left;
    look.top = from.look.box.top;
    look.width = from.look.box.width;
    look.height = from.look.box.height;
    look.score = static_cast<double>(from.look.score);
    look.source_height = static_cast<double>(from.source_height);
    look.in_source = from.in_torso >= 0.5F;
    look.inside_box = static_cast<double>(from.inside_box);
    look.velocity_x = Kept(from.look.velocity.x);
    look.velocity_y = Kept(from.look.velocity.y);
    look.velocity_dt = static_cast<double>(from.look.velocity.dt);
    look.speed_heights = Kept(from.look.velocity.speed_heights);
    look.colour = decoded.colours[i];
    if (!from.read)
      continue;
    // A look the gate keeps has a row a band, with what was read where the band had pixels in the picture.
    first_row[i] = rows.size();
    for (const ScanBand& band : plan.bands) {
      EvidenceRead row;
      row.k = k;
      row.ordinal = look.ordinal;
      row.reader = kScanReader;
      row.band = band.name;
      row.inside = static_cast<double>(
          static_cast<float>(InsideShare(from.box, plan.picture_width, plan.picture_height, band.fractions)));
      rows.push_back(std::move(row));
    }
  }
  for (size_t i = 0; i < decoded.bands.size(); ++i) {
    const Decoded::Band& band = decoded.bands[i];
    EvidenceRead& row = rows[first_row[band.look] + band.band];
    const NumberRead& read = reads[i];
    if (!read.finite) {
      // An answer that is no number is no read, and is counted: it is not a band without a number.
      ++counts->not_finite;
      continue;
    }
    row.text = read.text;
    row.confidence = static_cast<double>(read.confidence);
    row.logit1 = static_cast<double>(read.logits[0]);
    row.logit2 = static_cast<double>(read.logits[1]);
    for (const OverlayRectangle& overlay : plan.overlays)
      row.overlay = row.overlay || MeetsOverlay(overlay, band.rectangle, plan.picture_width, plan.picture_height);
    counts->flagged += row.overlay;
  }
  return writer.AppendInstant(instant, looks, rows);
}

// The file names a completed receipt of a managed run names as what it published.
std::vector<std::set<std::string>> CompletedReceipts(const fs::path& game) {
  std::vector<std::set<std::string>> receipts;
  const fs::path state = game_storage::StateDirectory(game);
  std::vector<std::string> names;
  if (DIR* listing = ::opendir(state.c_str())) {
    while (const dirent* entry = ::readdir(listing)) {
      const std::string name = entry->d_name;
      if (name.rfind("hstream-job-", 0) == 0 && name.size() > 5 && name.substr(name.size() - 5) == ".yaml")
        names.push_back(name);
    }
    ::closedir(listing);
  }
  std::sort(names.begin(), names.end());
  for (const std::string& name : names) {
    const auto text = json::ReadFile(state / name, kMaximumReceiptBytes, "a receipt");
    if (!text.ok())
      continue;
    try {
      const YAML::Node run = YAML::Load(*text);
      if (!run.IsMap() || !run["state"].IsScalar() || run["state"].Scalar() != "complete" ||
          !run["artifacts"].IsSequence())
        continue;
      std::set<std::string> published;
      for (const YAML::Node& artifact : run["artifacts"])
        if (artifact.IsMap() && artifact["destination"].IsScalar())
          published.insert(fs::path(artifact["destination"].Scalar()).filename().string());
      receipts.push_back(std::move(published));
    } catch (const YAML::Exception&) {
      // A receipt that cannot be read says nothing.
    }
  }
  return receipts;
}

bool IsFile(const fs::path& path, uint64_t* size = nullptr) {
  struct stat status {};
  if (::stat(path.c_str(), &status) != 0 || !S_ISREG(status.st_mode))
    return false;
  if (size)
    *size = static_cast<uint64_t>(status.st_size);
  return true;
}

// A route's kind is a Program picture: the three kinds one mapping reads.
bool IsProgramKind(const std::string& kind) {
  return kind == "program_4k" || kind == "program" || kind == "program_mobile";
}

// A file a person named: as it is where it is there or has a directory, else in the game.
fs::path Named(const fs::path& game, const fs::path& file) {
  if (file.has_parent_path() || IsFile(file))
    return file;
  return game / file;
}

} // namespace

absl::StatusOr<ArchiveLooks> LookAtArchive(const fs::path& archive, const ScanSettings& settings) {
  auto index = media::ReadMp4Index(archive);
  if (!index.ok())
    return index.status();
  const std::string name = archive.filename().string();
  if (index->reorder_depth != 0)
    return absl::FailedPreconditionError(
        name +
        " may show its pictures in another order than its samples have: picture n is then not sample n + 1, and "
        "a scan does not take it");
  ArchiveLooks looks;
  const media::Mp4SampleTable& video = index->video;
  int64_t last = 0;
  const auto take = [&](size_t sample) {
    const int64_t at = video.presentation_ns(sample);
    if (!looks.frames.empty() && at - last < settings.minimum_look_interval_ns)
      return;
    looks.frames.push_back(static_cast<int64_t>(sample));
    last = at;
  };
  if (video.every_sample_syncs) {
    for (size_t sample = 0; sample < video.samples(); ++sample)
      take(sample);
  } else {
    for (const uint32_t sample : video.sync)
      take(sample);
  }
  if (looks.frames.size() >= 2) {
    const int64_t span = video.presentation_ns(static_cast<size_t>(looks.frames.back())) -
        video.presentation_ns(static_cast<size_t>(looks.frames.front()));
    looks.looks_per_second = span > 0 ? static_cast<double>(looks.frames.size() - 1) / Seconds(span) : 0.0;
  }
  if (looks.looks_per_second < settings.refuse_below_looks_per_second)
    return Refused(
        Refusal::kTooFewLooks,
        absl::FailedPreconditionError(
            name + " gives " + Rate(looks.looks_per_second) + " looks a second, from " +
            std::to_string(looks.frames.size()) + " key pictures: fewer than the " +
            Rate(settings.refuse_below_looks_per_second) +
            " a scan takes (shifts.scan.refuse_below_looks_per_second)"));
  looks.index = std::move(*index);
  return looks;
}

absl::Status CheckPair(const RunHeader& run, const ArchiveLooks& archive) {
  const media::Mp4SampleTable& video = archive.index.video;
  const int64_t pictures = static_cast<int64_t>(video.samples()), missing = run.samples() - pictures;
  if (missing < 0 || missing > kMostMissingPictures)
    return absl::FailedPreconditionError(
        "the archive has " + std::to_string(pictures) + " pictures and the run " + std::to_string(run.samples()) +
        " samples: an archive of the run lacks at most its last " + std::to_string(kMostMissingPictures) +
        " pictures, so this is another run's");
  // Picture n shows sample n + 1: their times, each from its first, agree.
  const int64_t first_picture = video.presentation_ns(0), first_sample = run.pts_ns[0];
  for (const int64_t frame : archive.frames) {
    const int64_t picture = video.presentation_ns(static_cast<size_t>(frame)) - first_picture;
    const int64_t sample = run.pts_ns[static_cast<size_t>(frame)] - first_sample;
    if (std::llabs(picture - sample) > kClockToleranceNs)
      return absl::FailedPreconditionError(
          "picture " + std::to_string(frame) + " of the archive lies " + Rate(Seconds(picture) * 1000) +
          " ms after its first and sample " + std::to_string(frame + 1) + " of the run " +
          Rate(Seconds(sample) * 1000) +
          " ms after the run's first: the archive is another run's, or of another frame rate");
  }
  return absl::OkStatus();
}

namespace {
// What a scan checks of a run and its archive before it reads the run's tracks.
struct Checked {
  RunLaunch launch;
  PlayModel play;
  GateModel gate;
};
absl::StatusOr<Checked> CheckSources(
    const ScanSources& sources,
    const RunHeader& header,
    const ArchiveLooks& archive,
    const ScanSettings& settings,
    const PlaySettings& play) {
  if (const absl::Status pair = CheckPair(header, archive); !pair.ok())
    return pair;
  auto launch = ReadRunLaunch(header.launch);
  if (!launch.ok())
    return launch.status();
  if (launch->no_crop)
    return absl::FailedPreconditionError(
        "the run was launched without the Program crop (no-crop): its Program picture is the whole canvas, turned, "
        "and no picture has been read through that mapping yet");
  if (!launch->drew.empty() && !sources.allow_drawn_picture)
    return absl::FailedPreconditionError(
        "the run drew into its own picture: " + Join(launch->drew, "; ") +
        ". Digits drawn there would be read as sweater numbers; --allow-drawn-picture scans the run all the same");
  auto play_model = LoadPlayModel(play.model);
  if (!play_model.ok())
    return play_model.status();
  auto gate = LoadGateModel(settings.gate_model);
  if (!gate.ok())
    return gate.status();
  return Checked{std::move(*launch), std::move(*play_model), std::move(*gate)};
}

EvidenceMeta BindingOf(
    const ScanSources& sources,
    const RunHeader& header,
    const ArchiveLooks& archive,
    const ScanSettings& settings,
    const PlaySettings& play,
    const std::string& reader_sha256,
    const Checked& checked) {
  const RunLaunch& launch = checked.launch;
  uint64_t database_bytes = 0, archive_bytes = 0;
  IsFile(sources.database, &database_bytes);
  IsFile(sources.archive, &archive_bytes);
  EvidenceMeta binding;
  binding[evidence_key::kRunId] = header.run_id;
  binding[evidence_key::kGameId] = header.game_id;
  binding[evidence_key::kDatabaseName] = sources.database.filename().string();
  binding[evidence_key::kDatabaseSize] = std::to_string(database_bytes);
  binding[evidence_key::kRunSamples] = std::to_string(header.samples());
  binding[evidence_key::kRunFramePeriodNs] = std::to_string(header.frame_period_ns);
  binding[evidence_key::kCanvasWidth] = std::to_string(header.canvas_width);
  binding[evidence_key::kCanvasHeight] = std::to_string(header.canvas_height);
  binding[evidence_key::kArchiveName] = sources.archive.filename().string();
  binding[evidence_key::kArchiveSize] = std::to_string(archive_bytes);
  binding[evidence_key::kArchiveFrames] = std::to_string(archive.index.video.samples());
  binding[evidence_key::kArchiveRoute] = sources.archive_route;
  binding[evidence_key::kArchiveWidth] = std::to_string(archive.index.width);
  binding[evidence_key::kArchiveHeight] = std::to_string(archive.index.height);
  binding[evidence_key::kArchivePairing] = sources.pairing;
  binding[evidence_key::kOriginNs] = std::to_string(sources.origin.ns);
  binding[evidence_key::kOriginSource] = sources.origin.source;
  if (launch.offset_left_ns)
    binding[evidence_key::kOffsetLeftNs] = std::to_string(*launch.offset_left_ns);
  if (launch.offset_right_ns)
    binding[evidence_key::kOffsetRightNs] = std::to_string(*launch.offset_right_ns);
  const EvidenceLimits limits;
  for (const auto& [chapter, start] : launch.source_starts) {
    const std::string key = evidence_key::kSourceStartPrefix + chapter;
    if (key.size() <= limits.meta_key_bytes && start.size() <= limits.meta_value_bytes)
      binding[key] = start;
  }
  if (!launch.first_chapter_left.empty())
    binding[evidence_key::kFirstChapterLeft] = launch.first_chapter_left;
  if (!launch.first_chapter_right.empty())
    binding[evidence_key::kFirstChapterRight] = launch.first_chapter_right;
  binding[std::string(evidence_key::kReaderPrefix) + kScanReader] = reader_sha256;
  for (const ScanBand& band : settings.bands)
    binding[evidence_key::kBandPrefix + band.name] = BandText(band.fractions);
  binding[evidence_key::kSettingsSha256] = ScanSettingsHash(settings, play);
  binding[evidence_key::kScannerVersion] = kScannerVersion;
  for (const OverlayRectangle& overlay : LaunchRectangles(launch, archive.index.width, archive.index.height))
    binding[evidence_key::kOverlayPrefix + overlay.name] = NumberText(overlay.left) + " " + NumberText(overlay.top) +
        " " + NumberText(overlay.right) + " " + NumberText(overlay.bottom) + "; " + launch.overlay_keys;
  binding[evidence_key::kPlayModel] = checked.play.id;
  binding[evidence_key::kGateModel] = checked.gate.id;
  binding[evidence_key::kGateShare] = NumberText(settings.gate_share);
  binding[evidence_key::kColourColumns] =
      Join(std::vector<std::string>(ColourNames().begin(), ColourNames().end()), " ");
  if (!launch.detector_labels.empty())
    binding[evidence_key::kDetectorLabels] = launch.detector_labels;
  if (launch.detector_classes > 0)
    binding[evidence_key::kDetectorClasses] = std::to_string(launch.detector_classes);
  return binding;
}
} // namespace

absl::StatusOr<EvidenceMeta> ScanBinding(
    const ScanSources& sources,
    const RunHeader& run,
    const ArchiveLooks& archive,
    const ScanSettings& settings,
    const PlaySettings& play,
    const std::string& reader_sha256) {
  const auto checked = CheckSources(sources, run, archive, settings, play);
  if (!checked.ok())
    return checked.status();
  return BindingOf(sources, run, archive, settings, play, reader_sha256, *checked);
}

absl::StatusOr<ScanPlan> PlanScan(
    const ScanSources& sources,
    RunReader& run,
    const ArchiveLooks& archive,
    const ScanSettings& settings,
    const PlaySettings& play,
    const std::string& reader_sha256,
    const ScanTold& told,
    const std::function<bool()>& cancelled) {
  const RunHeader& header = run.header();
  const auto checked = CheckSources(sources, header, archive, settings, play);
  if (!checked.ok())
    return checked.status();
  const RunLaunch* launch = &checked->launch;
  const PlayModel* play_model = &checked->play;
  const GateModel* gate = &checked->gate;
  const auto grid = SelectPlayGrid(*play_model, header.pts_ns);
  if (!grid.ok())
    return grid.status();

  ScanPlan plan;
  plan.picture_width = archive.index.width;
  plan.picture_height = archive.index.height;
  plan.bands = settings.bands;
  plan.overlays = LaunchRectangles(*launch, plan.picture_width, plan.picture_height);

  std::vector<int64_t> instant_samples, grid_samples;
  for (const int64_t frame : archive.frames)
    instant_samples.push_back(frame + 1);
  for (const size_t sample : grid->samples)
    grid_samples.push_back(static_cast<int64_t>(sample) + 1);
  Teller tell(told, "telemetry", header.samples());
  auto tracks = run.ReadTracks(instant_samples, grid_samples, [&](int64_t sample) { tell(sample); }, cancelled);
  if (!tracks.ok())
    return tracks.status();
  tell(header.samples());

  // Each look's place in the picture, and its score at the gate.
  const media::Mp4SampleTable& video = archive.index.video;
  plan.instants.resize(tracks->instants.size());
  plan.looks.resize(tracks->looks.size());
  std::vector<double> scores(tracks->looks.size());
  int64_t before_camera = 0, skipped = 0, placed = 0;
  double largest_rotation = 0;
  for (size_t k = 0; k < tracks->instants.size(); ++k) {
    const RunInstant& from = tracks->instants[k];
    PlannedInstant& instant = plan.instants[k];
    instant.frame = archive.frames[k];
    instant.sample_id = from.sample_id;
    instant.pts_ns = header.pts_ns[static_cast<size_t>(from.sample_id - 1)];
    instant.archive_pts_ns = video.presentation_ns(static_cast<size_t>(instant.frame));
    instant.has_camera = from.has_camera;
    instant.camera = from.camera;
    instant.first_look = from.first_look;
    instant.looks = from.looks;
    // A look has a place in the picture where the sample has a camera with a size and a rotation. A sample
    // without a camera row has a camera of no size.
    instant.placed = from.has_rotation && from.camera.width > 0 && from.camera.height > 0;
    if (instant.placed) {
      ++placed;
      instant.angle_deg = ProgramAngleDeg(from.camera, header.canvas_width, from.edge_left, from.edge_right);
      largest_rotation = std::max(largest_rotation, std::fabs(instant.angle_deg));
    } else if (from.sample_id < tracks->first_camera_sample) {
      ++before_camera;
    } else {
      ++skipped;
    }
    std::vector<GateLook> at_gate(from.looks);
    for (size_t i = 0; i < from.looks; ++i) {
      PlannedLook& look = plan.looks[from.first_look + i];
      look.look = tracks->looks[from.first_look + i];
      if (instant.placed) {
        look.box = MapToPicture(
            look.look.box,
            from.camera,
            plan.picture_width,
            plan.picture_height,
            instant.angle_deg,
            header.canvas_width,
            header.canvas_height,
            from.edge_left,
            from.edge_right);
        look.source_height = static_cast<float>(look.box.height);
        look.inside_box = static_cast<float>(InsideShare(look.box, plan.picture_width, plan.picture_height, kWholeBox));
        look.in_torso = static_cast<float>(InsideShare(look.box, plan.picture_width, plan.picture_height, kTorso));
      }
      GateLook& gated = at_gate[i];
      gated.box = look.look.box;
      gated.velocity_x = look.look.velocity.x;
      gated.velocity_y = look.look.velocity.y;
      gated.speed_heights = look.look.velocity.speed_heights;
      gated.source_height = look.source_height;
      gated.score = look.look.score;
      gated.in_torso = look.in_torso;
    }
    std::vector<double> inputs(from.looks * kGateInputs);
    GateInputs(at_gate.data(), at_gate.size(), inputs.data());
    for (size_t i = 0; i < from.looks; ++i)
      scores[from.first_look + i] = GateScore(*gate, inputs.data() + i * kGateInputs);
  }
  if (placed == 0)
    return absl::FailedPreconditionError(
        "none of the run's " + std::to_string(plan.instants.size()) +
        " instants has a Program camera and a rotation: no tracked box has a place in a Program picture");
  // The share of the looks with the best scores is read: those at the whole game's quantile or above.
  plan.gate_threshold = GateThreshold(scores, settings.gate_share);
  for (size_t i = 0; i < plan.looks.size(); ++i) {
    plan.looks[i].read = !(scores[i] < plan.gate_threshold);
    plan.looks_read += plan.looks[i].read;
  }

  // Play and periods from the grid's boxes.
  PlayTracks play_tracks;
  play_tracks.canvas_width = header.canvas_width;
  for (const size_t sample : grid->samples)
    play_tracks.pts_ns.push_back(header.pts_ns[sample]);
  {
    size_t at = 0;
    for (const EvidenceTrack& track : tracks->grid) {
      while (static_cast<int64_t>(grid->samples[at]) + 1 < track.sample_id)
        ++at;
      play_tracks.boxes.push_back({at, track.track_id, track.left, track.top, track.width, track.height});
    }
  }
  const auto detected = DetectPlay(*play_model, play_tracks);
  if (!detected.ok())
    return absl::Status(
        detected.status().code(), "the run's play cannot be found: " + std::string(detected.status().message()));
  for (const PlayStretch& stretch : detected->play)
    plan.play.push_back({stretch.start_ns, stretch.end_ns});
  for (const PlayPeriod& period : detected->periods)
    plan.periods.push_back({period.number, period.start_ns, period.end_ns});
  plan.tracks = std::move(tracks->grid);

  plan.binding = BindingOf(sources, header, archive, settings, play, reader_sha256, *checked);

  // What the scan found, and what a person should read.
  EvidenceMeta& notes = plan.notes;
  notes[evidence_key::kInstantsBeforeCamera] = std::to_string(before_camera);
  notes[evidence_key::kInstantsSkipped] = std::to_string(skipped);
  notes[evidence_key::kLargestRotationDeg] = NumberText(largest_rotation);
  notes[evidence_key::kLooksPerSecond] = NumberText(archive.looks_per_second);
  notes[evidence_key::kGateThreshold] = NumberText(plan.gate_threshold);
  notes[evidence_key::kLooksRead] = std::to_string(plan.looks_read);
  if (skipped > 0)
    plan.warnings.push_back(
        std::to_string(skipped) +
        " instants after the run's first camera row have no Program camera or no rotation: "
        "their tracked boxes have no place in the picture and are not read");
  if (largest_rotation != 0)
    plan.warnings.push_back(
        "the Program picture is turned by up to " + Rate(largest_rotation) +
        " degrees at instants of this run: the boxes are mapped for it, and no reader was measured on a turned "
        "picture");
  if (launch->bf16_detector) {
    notes[evidence_key::kDetectorBf16] = "1";
    plan.warnings.push_back(
        "the run's detector was a BF16 engine: its boxes lie on a coarse lattice, and in the one such game that was "
        "scanned many bodies were boxed twice at one instant");
  }
  if (archive.looks_per_second < settings.warn_below_looks_per_second)
    plan.warnings.push_back(
        "the archive gives " + Rate(archive.looks_per_second) + " looks a second, fewer than " +
        Rate(settings.warn_below_looks_per_second) +
        " (shifts.scan.warn_below_looks_per_second): with half the looks of an archive that has a key picture twice "
        "a second, a solver's score was 3 to 4 points lower");
  if (!grid->exact || grid->step != play_model->fitted_step) {
    notes[evidence_key::kPlayRateUnfitted] = "1";
    plan.warnings.push_back(
        std::string("the run's frame rate is not the one the play model was fitted on") +
        (grid->exact ? ": its ten-a-second grid falls on whole samples, and nobody has scored play found at this rate"
                     : ": its ten-a-second grid falls between samples, the nearest are taken, and the play is an "
                       "estimate of unknown quality"));
  }
  if (!launch->drew.empty()) {
    notes[evidence_key::kAllowedDrawnPicture] = "1";
    plan.warnings.push_back(
        "the run drew into its own picture (" + Join(launch->drew, "; ") + ") and is scanned on a person's word");
  }
  for (const std::string& note : header.notes)
    plan.warnings.push_back(note);
  if (!launch->archived)
    plan.warnings.push_back(
        "nothing says what the run drew into its picture: the brand mark's place is marked and no other, so the "
        "digits of a scoreboard or of a drawing would be read as sweater numbers");

  plan.estimated_bytes = (uint64_t{1} << 20) + plan.instants.size() * 100 + plan.looks.size() * 400 +
      static_cast<uint64_t>(plan.looks_read) * plan.bands.size() * 60 + plan.tracks.size() * 80;
  return plan;
}

namespace {
// What a scan answers in a build whose libavcodec does not decode on the CPU: of an archive's pictures, or of
// any archive's.
absl::Status NoDecoder(const std::string& whose, const std::string& why) {
  return Refused(
      Refusal::kNoDecoder,
      absl::UnimplementedError(
          "this build cannot decode " + whose + " pictures: " + why +
          ". A scan reads published files: run it on a desktop that holds the game. import, list and cut work here"));
}
} // namespace

absl::Status ScanDecoderAnswer(bool h264, const std::string& h264_others, bool hevc, const std::string& hevc_others) {
  if (h264 || hevc)
    return absl::OkStatus();
  const std::string others = h264_others + (h264_others.empty() || hevc_others.empty() ? "" : ", ") + hevc_others;
  return NoDecoder(
      "an archive's",
      "libavcodec here has no software decoder for H.264 or for HEVC (" +
          (others.empty() ? std::string("it has no decoder for either at all")
                          : "it has " + others + ", which decode on hardware") +
          "): the key-frame reader decodes on the CPU");
}

absl::Status CheckScanDecoder() {
  std::string h264_others, hevc_others;
  const bool h264 = media::KeyframeReader::DecodesInSoftware(media::Mp4Index::Codec::kH264, &h264_others);
  const bool hevc = media::KeyframeReader::DecodesInSoftware(media::Mp4Index::Codec::kHevc, &hevc_others);
  return ScanDecoderAnswer(h264, h264_others, hevc, hevc_others);
}

PictureSourceFactory ArchivePictures(const fs::path& archive, const media::Mp4Index& index) {
  return [archive, index]() -> absl::StatusOr<std::unique_ptr<PictureSource>> {
    auto reader = media::KeyframeReader::Open(archive, index);
    if (absl::IsUnimplemented(reader.status()))
      return NoDecoder("the archive's", std::string(reader.status().message()));
    if (!reader.ok())
      return reader.status();
    return std::unique_ptr<PictureSource>(new ArchiveSource(std::move(*reader)));
  };
}

absl::Status RunScan(
    const ScanPlan& plan,
    const ScanThreads& threads,
    NumberReader& reader,
    const PictureSourceFactory& pictures,
    EvidenceWriter& writer,
    const ScanTold& told,
    const std::function<bool()>& cancelled,
    ScanCounts* counts) {
  ScanCounts local;
  if (counts == nullptr)
    counts = &local;
  if (writer.complete())
    return absl::OkStatus();
  const int64_t total = static_cast<int64_t>(plan.instants.size());
  const int64_t first = writer.instants();
  if (first > total)
    return absl::FailedPreconditionError(
        "the work file holds " + std::to_string(first) + " instants and the scan has " + std::to_string(total) +
        ": it is another scan's");
  if (!writer.has_tracks()) {
    if (const absl::Status status = writer.WriteTracks(plan.tracks, plan.play, plan.periods); !status.ok())
      return status;
    if (const absl::Status status = writer.Commit(); !status.ok())
      return status;
  }
  std::vector<std::unique_ptr<PictureSource>> sources;
  for (int i = 0; i < std::max(1, threads.decoders) && first < total; ++i) {
    auto source = pictures();
    if (!source.ok())
      return source.status();
    sources.push_back(std::move(*source));
  }
  Decoders decoders(plan, first, std::move(sources));

  // The instants that wait for the recogniser, with their bands' places among its input.
  struct Waiting {
    int64_t k;
    Decoded decoded;
    size_t first_band;
  };
  std::vector<Waiting> group;
  std::vector<RgbCrop> crops;
  Teller tell(told, "scan", total);
  // Reads the group's bands and adds its instants.
  const auto flush = [&]() -> absl::Status {
    std::vector<NumberRead> reads;
    if (!crops.empty()) {
      const Stopwatch watch;
      // Without `cancelled`: a stop is asked for between two groups, which is within a second or two, and a
      // read that can be stopped half way costs up to ten milliseconds of waiting a batch.
      auto read = reader.Read(crops);
      counts->read_seconds += watch.seconds();
      if (!read.ok())
        return read.status();
      if (read->size() != crops.size())
        return absl::InternalError("the reader answered for another number of bands than it was given");
      reads = std::move(*read);
      counts->bands += static_cast<int64_t>(crops.size());
    }
    for (const Waiting& waiting : group) {
      if (const absl::Status status =
              Append(plan, waiting.k, waiting.decoded, reads.data() + waiting.first_band, writer, counts);
          !status.ok())
        return status;
      ++counts->instants;
    }
    group.clear();
    crops.clear();
    return absl::OkStatus();
  };

  absl::Status status;
  int64_t k = first;
  tell(k);
  while (k < total && status.ok()) {
    if (cancelled && cancelled()) {
      status = absl::CancelledError("the scan was stopped");
      break;
    }
    auto decoded = decoders.Take(k);
    if (!decoded)
      continue;
    if (!decoded->status.ok()) {
      status = decoded->status;
      break;
    }
    counts->pictures += decoded->pictured;
    counts->decode_seconds += decoded->seconds;
    Waiting waiting{k, std::move(*decoded), crops.size()};
    for (Decoded::Band& band : waiting.decoded.bands)
      crops.push_back(std::move(band.crop));
    group.push_back(std::move(waiting));
    ++k;
    const bool commit = k % kCommitEvery == 0 || k == total;
    if (commit || group.size() >= kGroupInstants || crops.size() >= kGroupBands) {
      status = flush();
      if (status.ok() && commit)
        status = writer.Commit();
    }
    tell(k - static_cast<int64_t>(group.size()));
  }
  if (!status.ok()) {
    // What was added is kept: a scan that is started again goes on after it.
    const absl::Status kept = writer.Commit();
    (void)kept;
    return status;
  }
  for (const auto& [key, value] : plan.notes)
    if (const absl::Status noted = writer.SetMeta(key, value); !noted.ok())
      return noted;
  return writer.Commit();
}

absl::StatusOr<GameScanSources> FindGameScanSources(const GameScanRequest& request, const ScanSettings& settings) {
  GameScanSources found;
  const fs::path& game = request.game;
  struct stat status {};
  if (::stat(game.c_str(), &status) != 0 || !S_ISDIR(status.st_mode))
    return absl::NotFoundError(game.string() + " is not a game directory");
  if (request.database.has_value() != request.archive.has_value())
    return absl::InvalidArgumentError("--database and --archive name a pair: give both or neither");
  if (request.database && request.run)
    return absl::InvalidArgumentError(
        "--run names the game's run by its number; --database and --archive name its files");

  if (request.database) {
    found.database = Named(game, *request.database);
    const fs::path archive = Named(game, *request.archive);
    if (!IsFile(found.database))
      return absl::NotFoundError(found.database.string() + " is not there");
    if (!IsFile(archive))
      return absl::NotFoundError(archive.string() + " is not there");
    const std::string database_name = found.database.filename().string(), archive_name = archive.filename().string();
    const auto parsed = recording::ParsePublishedArchiveName(request.game_id, archive_name);
    if (!parsed)
      return absl::FailedPreconditionError(
          archive_name + " is not named as an archive of the game " + request.game_id +
          ": its name does not say which of the run's pictures it holds");
    if (!IsProgramKind(parsed->kind))
      return absl::FailedPreconditionError(
          archive_name + " is the run's " + parsed->kind + " archive: a scan reads Program pictures, and the " +
          parsed->kind + " picture is mapped another way");
    if (IsFile(game_storage::StateDirectory(game) / (archive_name + ".hstream-pin")))
      return absl::FailedPreconditionError(
          archive_name + " is still being published: scan it when its run has finished");
    // By name the archive is the run's where the database's name can be the name of its run's database.
    const std::vector<std::string> names = recording::TelemetryDatabaseNamesFor(request.game_id, archive_name);
    std::string pairing;
    if (std::find(names.begin(), names.end(), database_name) != names.end()) {
      pairing = "name";
    } else {
      for (const std::set<std::string>& published : CompletedReceipts(game))
        if (published.count(database_name) != 0 && published.count(archive_name) != 0)
          pairing = "receipt";
      if (pairing.empty() && request.pairing_asserted)
        pairing = "asserted";
    }
    if (pairing.empty())
      return absl::FailedPreconditionError(
          archive_name + " carries another label or number than " + database_name +
          ", and no completed receipt of a managed run names both: nothing shows that it is that run's archive. "
          "Another "
          "run of the same recording has the same length and another camera. --pairing-asserted takes your word for "
          "it");
    found.archives.push_back({archive, parsed->kind, pairing});
  } else {
    const auto recordings = recording::DiscoverPublishedRecordings(game, request.game_id, request.run);
    std::set<std::string> databases;
    for (const auto& recording : recordings)
      databases.insert(recording.database_path);
    if (databases.empty())
      return absl::NotFoundError(
          request.run ? game.string() + " has no telemetry database of run " + std::to_string(*request.run)
                      : game.string() + " has no telemetry database of a completed run of the game " + request.game_id +
                  " (--game-id names the game where the directory's name is not its id)");
    if (databases.size() > 1) {
      std::vector<std::string> numbers;
      for (const auto& recording : recordings)
        numbers.push_back(std::to_string(recording.generation));
      std::sort(numbers.begin(), numbers.end());
      numbers.erase(std::unique(numbers.begin(), numbers.end()), numbers.end());
      return absl::FailedPreconditionError(
          game.string() + " has " + std::to_string(databases.size()) + " telemetry databases (runs " +
          Join(numbers, ", ") + "): name the run with --run N, or its files with --database and --archive");
    }
    found.database = *databases.begin();
    const auto run = ListNameForDatabase(found.database.filename().string());
    if (!run)
      return absl::FailedPreconditionError(
          found.database.filename().string() + " is not named as a run's telemetry database");
    // The archives of the database's label and number, in the order of the routes.
    const auto archives = recording::DiscoverPublishedArchives(game, request.game_id);
    for (const std::string& route : settings.routes)
      for (const auto& archive : archives)
        if (archive.kind == route && archive.label == run->label && archive.generation == run->run)
          found.archives.push_back({game / archive.name, archive.kind, "name"});
    if (found.archives.empty())
      return absl::NotFoundError(
          game.string() + " holds no archive of run " + std::to_string(run->run) +
          (run->label.empty() ? std::string() : " with the label " + run->label) + " that a scan reads (" +
          Join(settings.routes, ", ") + "): --database FILE --archive FILE names a pair that is not named alike");
  }
  const auto name = ListNameForDatabase(found.database.filename().string());
  if (!name)
    return absl::FailedPreconditionError(
        found.database.filename().string() +
        " is not named as a run's telemetry database, and a run's evidence is named for its database");
  found.evidence_name = name->name + ".evidence";

  RunOriginRequest origin;
  origin.game = game;
  origin.game_id = request.game_id;
  origin.database = found.database;
  origin.person_ns = request.game_start_ns;
  auto begun = FindRunOrigin(origin);
  if (absl::IsFailedPrecondition(begun.status()))
    return Reworded(
        begun.status(),
        std::string(begun.status().message()) + ". --game-start TIME says at which game time the run begins");
  if (!begun.ok())
    return begun.status();
  found.origin = std::move(*begun);
  return found;
}

// What marks the answer of a publication whose evidence is in the game and not in the game's inventory: see
// GameEvidenceIsPublished.
constexpr char kPublishedUnlisted[] = "hstream-shifts/published-unlisted";

absl::Status PublishGameEvidence(
    const fs::path& game,
    const fs::path& work_file,
    const std::string& evidence_name,
    std::chrono::milliseconds patience,
    const Waiting& waiting) {
  if (const absl::Status free = CheckGameIsFree(game, patience, waiting.cancelled); !free.ok())
    return free;
  absl::Status published;
  {
    auto lock = ShiftLock::Take(game, waiting);
    if (!lock.ok())
      return lock.status();
    if (waiting.cancelled && waiting.cancelled())
      return absl::CancelledError("stopped before the evidence was published");
    const fs::path directory = ShiftDirectory(game), work = directory / "work";
    if (::mkdir(work.c_str(), 0700) != 0 && errno != EEXIST)
      return absl::UnknownError("cannot make " + work.string() + ": " + std::strerror(errno));
    published = PublishEvidence(work_file, work / (evidence_name + ".tmp"), directory / evidence_name);
    // Evidence that has its name is published, whatever failed after that: the inventory is to list it.
    if (!published.ok() && !PublishedUnflushed(published))
      return published;
  }
  // Once, when the command has written, and outside the lock: a refresh rescans all of the game's state.
  if (const absl::Status refreshed = game_storage::RefreshManifest(game, "shifts"); !refreshed.ok()) {
    const std::string unlisted = "the game's inventory could not be refreshed: " + std::string(refreshed.message());
    if (published.ok()) {
      absl::Status listed_nowhere = absl::UnknownError(evidence_name + " is published, but " + unlisted);
      listed_nowhere.SetPayload(kPublishedUnlisted, absl::Cord("1"));
      return listed_nowhere;
    }
    // Both failed after the file had its name: the answer stays that of a published file, and says both.
    absl::Status both(published.code(), std::string(published.message()) + ". And " + unlisted);
    published.ForEachPayload(
        [&](absl::string_view name, const absl::Cord& payload) { both.SetPayload(name, payload); });
    return both;
  }
  return published;
}

bool GameEvidenceIsPublished(const absl::Status& status) {
  return PublishedUnflushed(status) || status.GetPayload(kPublishedUnlisted).has_value();
}

} // namespace hm::shifts
